// ccb_manifest implementation: subset XML parser + AAR manifest merger.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_manifest.h"

// ---------- cursor parser ----------

typedef struct {
  const char *s;
  size_t len;
  size_t pos;
  char *err; // owned; set on first failure
} cursor;

static int cursor_fail(cursor *c, const char *msg) {
  if (c->err == NULL) {
    c->err = ccb_xstrdup(msg);
  }
  return -1;
}

static int is_ws(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

static int is_name_start(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == ':';
}

static int is_name_char(char ch) {
  return is_name_start(ch) || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.';
}

static void skip_ws(cursor *c) {
  while (c->pos < c->len && is_ws(c->s[c->pos])) {
    c->pos++;
  }
}

static int starts_with(cursor *c, const char *word) {
  size_t n = strlen(word);
  return c->pos + n <= c->len && memcmp(c->s + c->pos, word, n) == 0;
}

// Advance past the literal bytes up to and including end. Returns 0
// or -1 when the terminator never appears.
static int skip_to(cursor *c, const char *end) {
  size_t n = strlen(end);
  while (c->pos + n <= c->len && !starts_with(c, end)) {
    c->pos++;
  }
  if (c->pos + n > c->len) {
    return -1;
  }
  c->pos += n;
  return 0;
}

// Skip a comment, processing instruction, or <!...> declaration starting
// at the cursor (which must be at '<'). A DOCTYPE with an internal
// subset is skipped through "]>".
static int skip_markup(cursor *c) {
  // Comments and processing instructions are the same shape — an
  // opener, literal bytes, a terminator — so they share one scan.
  static const struct {
    const char *open;
    const char *close;
    const char *err;
  } runs[] = {
    { "<!--", "-->", "unterminated comment" },
    { "<?", "?>", "unterminated processing instruction" },
  };
  for (size_t i = 0; i < CCB_ARRAY_LEN(runs); i++) {
    if (starts_with(c, runs[i].open)) {
      c->pos += strlen(runs[i].open);
      if (skip_to(c, runs[i].close) != 0) {
        return cursor_fail(c, runs[i].err);
      }
      return 0;
    }
  }
  if (starts_with(c, "<!")) {
    c->pos += 2;
    int bracket = 0;
    while (c->pos < c->len) {
      if (c->s[c->pos] == '[') {
        bracket = 1;
      } else if (bracket && starts_with(c, "]>")) {
        c->pos += 2;
        return 0;
      } else if (!bracket && c->s[c->pos] == '>') {
        c->pos++;
        return 0;
      }
      c->pos++;
    }
    return cursor_fail(c, "unterminated declaration");
  }
  return cursor_fail(c, "expected markup");
}

// Skip a CDATA section starting at the cursor (which must be at
// "<![CDATA[").
static int skip_cdata(cursor *c) {
  c->pos += 9;
  if (skip_to(c, "]]>") != 0) {
    return cursor_fail(c, "unterminated CDATA section");
  }
  return 0;
}

// Skip whitespace and inter-element markup (comments, PIs, declarations).
static int skip_misc(cursor *c) {
  for (;;) {
    skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == '<' && c->pos + 1 < c->len &&
        (c->s[c->pos + 1] == '!' || c->s[c->pos + 1] == '?')) {
      if (skip_markup(c) != 0) {
        return -1;
      }
      continue;
    }
    return 0;
  }
}

// Local name: the part after the last ':', or the whole name.
static const char *local_name(const char *name) {
  const char *colon = strrchr(name, ':');
  return colon != NULL ? colon + 1 : name;
}

typedef struct {
  char *name; // owned
  char *value; // owned
  size_t vstart; // absolute offset of the value text (inside quotes)
  size_t vend;
} attr;

typedef struct elem {
  char *name; // local name, owned
  attr *attrs;
  size_t nattrs;
  size_t capattrs;
  struct elem **kids;
  size_t nkids;
  size_t capkids;
  size_t start; // '<' offset
  size_t end; // offset just past the close tag (or '/>')
  size_t close_start; // offset of '</name>', SIZE_MAX when self-closing
  size_t inner_start;
  size_t inner_end;
} elem;

static void elem_free(elem *e) {
  if (e == NULL) {
    return;
  }
  free(e->name);
  for (size_t i = 0; i < e->nattrs; i++) {
    free(e->attrs[i].name);
    free(e->attrs[i].value);
  }
  free(e->attrs);
  for (size_t i = 0; i < e->nkids; i++) {
    elem_free(e->kids[i]);
  }
  free(e->kids);
  free(e);
}

static const attr *elem_attr(const elem *e, const char *name) {
  for (size_t i = 0; i < e->nattrs; i++) {
    if (strcmp(e->attrs[i].name, name) == 0) {
      return &e->attrs[i];
    }
  }
  return NULL;
}

// Free a half-parsed element and fail the cursor: the one failure
// path for every malformed-element error in parse_element.
static int fail_elem(elem *e, cursor *c, const char *msg) {
  elem_free(e);
  return cursor_fail(c, msg);
}

// Parse a close tag at the cursor ("</name>") and check it matches e.
// On a match the cursor sits just past '>' and the element's spans
// are filled in. Returns 0 or -1.
static int parse_close_tag(cursor *c, elem *e) {
  size_t cs = c->pos;
  c->pos += 2;
  size_t cstart = c->pos;
  while (c->pos < c->len && is_name_char(c->s[c->pos])) {
    c->pos++;
  }
  if (c->pos == cstart) {
    return cursor_fail(c, "expected close tag name");
  }
  char *cname = ccb_xstrndup(c->s + cstart, c->pos - cstart);
  int match = strcmp(local_name(cname), e->name) == 0;
  free(cname);
  if (!match) {
    return cursor_fail(c, "mismatched close tag");
  }
  skip_ws(c);
  if (c->pos >= c->len || c->s[c->pos] != '>') {
    return cursor_fail(c, "expected '>' after close tag");
  }
  c->pos++;
  e->close_start = cs;
  e->inner_end = cs;
  e->end = c->pos;
  return 0;
}

// Parse one element starting at '<'. Children are parsed recursively so
// the result is a small tree for exactly the levels the merger inspects;
// deeper content is validated but otherwise untouched.
static int parse_element(cursor *c, elem **out) {
  elem *e = ccb_xcalloc(1, sizeof(*e));
  e->close_start = SIZE_MAX;
  e->start = c->pos;
  c->pos++; // '<'
  size_t nstart = c->pos;
  while (c->pos < c->len && is_name_char(c->s[c->pos])) {
    c->pos++;
  }
  if (c->pos == nstart) {
    return fail_elem(e, c, "expected element name");
  }
  char *raw_name = ccb_xstrndup(c->s + nstart, c->pos - nstart);
  e->name = ccb_xstrdup(local_name(raw_name));
  free(raw_name);
  // Attributes.
  for (;;) {
    skip_ws(c);
    if (c->pos >= c->len) {
      return fail_elem(e, c, "unexpected end of input inside element");
    }
    if (starts_with(c, "/>")) {
      c->pos += 2;
      e->end = c->pos;
      e->inner_start = e->end;
      e->inner_end = e->end;
      *out = e;
      return 0;
    }
    if (c->s[c->pos] == '>') {
      c->pos++;
      break;
    }
    size_t astart = c->pos;
    while (c->pos < c->len && is_name_char(c->s[c->pos])) {
      c->pos++;
    }
    if (c->pos == astart) {
      return fail_elem(e, c, "expected attribute name");
    }
    char *aname = ccb_xstrndup(c->s + astart, c->pos - astart);
    if (elem_attr(e, aname) != NULL) {
      free(aname);
      return fail_elem(e, c, "duplicate attribute");
    }
    skip_ws(c);
    if (c->pos >= c->len || c->s[c->pos] != '=') {
      free(aname);
      return fail_elem(e, c, "expected '=' after attribute name");
    }
    c->pos++;
    skip_ws(c);
    if (c->pos >= c->len || (c->s[c->pos] != '"' && c->s[c->pos] != '\'')) {
      free(aname);
      return fail_elem(e, c, "expected quoted attribute value");
    }
    char quote = c->s[c->pos];
    c->pos++;
    size_t vstart = c->pos;
    while (c->pos < c->len && c->s[c->pos] != quote) {
      c->pos++;
    }
    if (c->pos >= c->len) {
      free(aname);
      return fail_elem(e, c, "unterminated attribute value");
    }
    size_t vend = c->pos;
    c->pos++; // closing quote
    if (e->nattrs == e->capattrs) {
      size_t ncap = e->capattrs == 0 ? 8 : e->capattrs * 2;
      e->attrs = ccb_xrealloc(e->attrs, ncap * sizeof(*e->attrs));
      e->capattrs = ncap;
    }
    e->attrs[e->nattrs].name = aname;
    e->attrs[e->nattrs].value = ccb_xstrndup(c->s + vstart, vend - vstart);
    e->attrs[e->nattrs].vstart = vstart;
    e->attrs[e->nattrs].vend = vend;
    e->nattrs++;
  }
  e->inner_start = c->pos;
  // Children and text until the matching close tag.
  for (;;) {
    if (c->pos >= c->len) {
      return fail_elem(e, c, "unclosed element");
    }
    if (starts_with(c, "</")) {
      if (parse_close_tag(c, e) != 0) {
        elem_free(e);
        return -1;
      }
      *out = e;
      return 0;
    }
    if (c->s[c->pos] == '<') {
      if (c->pos + 1 < c->len && (c->s[c->pos + 1] == '!' || c->s[c->pos + 1] == '?')) {
        if (starts_with(c, "<![CDATA[")) {
          if (skip_cdata(c) != 0) {
            elem_free(e);
            return -1;
          }
          continue;
        }
        if (skip_markup(c) != 0) {
          elem_free(e);
          return -1;
        }
        continue;
      }
      elem *kid = NULL;
      if (parse_element(c, &kid) != 0) {
        elem_free(e);
        return -1;
      }
      if (e->nkids == e->capkids) {
        size_t ncap = e->capkids == 0 ? 8 : e->capkids * 2;
        e->kids = ccb_xrealloc(e->kids, ncap * sizeof(*e->kids));
        e->capkids = ncap;
      }
      e->kids[e->nkids++] = kid;
      continue;
    }
    c->pos++; // text content: skipped, kept verbatim via spans
  }
}

// ---------- manifest model ----------

typedef struct {
  char *kind; // "activity", "uses-permission", ...
  char *raw; // raw android:name, or NULL for a nameless uses-feature
  char *resolved; // package-resolved name, or NULL like raw
  char *target; // resolved android:targetActivity (activity-alias only)
  char *text; // full element text from the source manifest
  char *norm; // normalized comparison key
  size_t vstart; // android:name value offset within text, SIZE_MAX if none
  size_t vend;
} entry;

// An accepted AAR entry plus the AAR it came from: first-wins
// tracking for AAR-vs-AAR conflicts.
typedef struct {
  const entry *e;
  const char *aar;
} seen_entry;

typedef struct {
  char *package; // owned or NULL
  char *app_class; // resolved <application android:name>, or NULL
  entry *entries;
  size_t nentries;
  size_t capentries;
  size_t uses_insert; // offset for uses-* entries, SIZE_MAX if none
  size_t comp_insert; // offset for component entries, SIZE_MAX if none
} manifest;

static void entry_free_contents(entry *e) {
  free(e->kind);
  free(e->raw);
  free(e->resolved);
  free(e->target);
  free(e->text);
  free(e->norm);
}

static void manifest_free(manifest *m) {
  if (m == NULL) {
    return;
  }
  free(m->package);
  free(m->app_class);
  for (size_t i = 0; i < m->nentries; i++) {
    entry_free_contents(&m->entries[i]);
  }
  free(m->entries);
  free(m);
}

// <application> children that merge from a library manifest.
static const char *component_kinds[] = {
  "activity", "service", "receiver", "provider", "activity-alias",
};

static int is_component_kind(const char *name) {
  for (size_t i = 0; i < CCB_ARRAY_LEN(component_kinds); i++) {
    if (strcmp(name, component_kinds[i]) == 0) {
      return 1;
    }
  }
  return 0;
}

// Resolve a component name against a package: ".Foo" -> pkg + ".Foo",
// "Foo" -> pkg + ".Foo", anything else unchanged. A NULL package leaves
// the name as written.
static char *resolve_name(const char *name, const char *pkg) {
  if (pkg == NULL || name[0] == '\0') {
    return ccb_xstrdup(name);
  }
  if (name[0] == '.') {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append(&s, pkg);
    ccb_str_append(&s, name);
    return ccb_str_steal(&s);
  }
  if (strchr(name, '.') == NULL) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append(&s, pkg);
    ccb_str_append_c(&s, '.');
    ccb_str_append(&s, name);
    return ccb_str_steal(&s);
  }
  return ccb_xstrdup(name);
}

// Normalized comparison key: kind + resolved name + attributes sorted by
// name + inner XML with whitespace runs collapsed. Two entries with the
// same key are the same declaration, formatting aside.
static char *norm_key(const char *kind, const char *resolved, const elem *e,
    const char *src) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, kind);
  ccb_str_append_c(&s, '\n');
  if (resolved != NULL) {
    ccb_str_append(&s, resolved);
  }
  ccb_str_append_c(&s, '\n');
  // Insertion sort of attribute indices by name (attribute counts are tiny).
  size_t *idx = NULL;
  if (e->nattrs > 0) {
    idx = ccb_xmalloc(e->nattrs * sizeof(*idx));
    for (size_t i = 0; i < e->nattrs; i++) {
      idx[i] = i;
    }
    for (size_t i = 1; i < e->nattrs; i++) {
      size_t j = i;
      while (j > 0 && strcmp(e->attrs[idx[j - 1]].name, e->attrs[idx[j]].name) > 0) {
        size_t tmp = idx[j - 1];
        idx[j - 1] = idx[j];
        idx[j] = tmp;
        j--;
      }
    }
    for (size_t i = 0; i < e->nattrs; i++) {
      const attr *a = &e->attrs[idx[i]];
      ccb_str_append(&s, a->name);
      ccb_str_append(&s, "=\"");
      // android:name compares by resolved form: ".Shared" in one AAR
      // and "com.example.lib.Shared" in another are the same entry.
      if (resolved != NULL && strcmp(a->name, "android:name") == 0) {
        ccb_str_append(&s, resolved);
      } else {
        ccb_str_append(&s, a->value);
      }
      ccb_str_append(&s, "\" ");
    }
    free(idx);
  }
  ccb_str_append_c(&s, '\n');
  int pending_space = 0;
  int seen = 0;
  for (size_t i = e->inner_start; i < e->inner_end; i++) {
    char ch = src[i];
    if (is_ws(ch)) {
      if (seen) {
        pending_space = 1;
      }
      continue;
    }
    if (pending_space) {
      ccb_str_append_c(&s, ' ');
      pending_space = 0;
    }
    ccb_str_append_c(&s, ch);
    seen = 1;
  }
  return ccb_str_steal(&s);
}

// Append an owned string to a growing string list.
static void strs_push(char ***arr, size_t *n, size_t *cap, char *s) {
  if (*n == *cap) {
    size_t ncap = *cap == 0 ? 8 : *cap * 2;
    *arr = ccb_xrealloc(*arr, ncap * sizeof(**arr));
    *cap = ncap;
  }
  (*arr)[(*n)++] = s;
}

// Append an owned entry to a growing entry list.
static void entries_push(entry ***list, size_t *n, size_t *cap, entry *e) {
  if (*n == *cap) {
    size_t ncap = *cap == 0 ? 8 : *cap * 2;
    *list = ccb_xrealloc(*list, ncap * sizeof(**list));
    *cap = ncap;
  }
  (*list)[(*n)++] = e;
}

static void manifest_push_entry(manifest *m, const elem *e, const char *src,
    const char *pkg, const char *kind, const char *raw, const char *target) {
  if (m->nentries == m->capentries) {
    size_t ncap = m->capentries == 0 ? 8 : m->capentries * 2;
    m->entries = ccb_xrealloc(m->entries, ncap * sizeof(*m->entries));
    m->capentries = ncap;
  }
  entry *en = &m->entries[m->nentries];
  memset(en, 0, sizeof(*en));
  en->kind = ccb_xstrdup(kind);
  en->raw = raw != NULL ? ccb_xstrdup(raw) : NULL;
  en->resolved = raw != NULL ? resolve_name(raw, pkg) : NULL;
  en->target = target != NULL ? resolve_name(target, pkg) : NULL;
  en->text = ccb_xstrndup(src + e->start, e->end - e->start);
  en->norm = norm_key(kind, en->resolved, e, src);
  const attr *name_attr = elem_attr(e, "android:name");
  if (name_attr != NULL) {
    en->vstart = name_attr->vstart - e->start;
    en->vend = name_attr->vend - e->start;
  } else {
    en->vstart = SIZE_MAX;
    en->vend = SIZE_MAX;
  }
  m->nentries++;
}

// Parse one manifest document. fallback_pkg resolves relative names when
// the manifest itself declares no package (the app package, for AARs).
// Returns NULL with *err set (owned) on failure.
static manifest *parse_manifest(const char *text, const char *fallback_pkg,
    char **err) {
  cursor c;
  memset(&c, 0, sizeof(c));
  c.s = text;
  c.len = strlen(text);
  c.pos = 0;
  c.err = NULL;
  // Skip a UTF-8 byte order mark.
  if (c.len >= 3 && (unsigned char)c.s[0] == 0xef && (unsigned char)c.s[1] == 0xbb &&
      (unsigned char)c.s[2] == 0xbf) {
    c.pos = 3;
  }
  manifest *m = ccb_xcalloc(1, sizeof(*m));
  m->uses_insert = SIZE_MAX;
  m->comp_insert = SIZE_MAX;
  elem *root = NULL;
  if (skip_misc(&c) != 0) {
    goto fail;
  }
  if (c.pos >= c.len || c.s[c.pos] != '<') {
    cursor_fail(&c, "no root element");
    goto fail;
  }
  if (parse_element(&c, &root) != 0) {
    goto fail;
  }
  if (strcmp(root->name, "manifest") != 0) {
    cursor_fail(&c, "root element is not <manifest>");
    goto fail;
  }
  const attr *pkg_attr = elem_attr(root, "package");
  if (pkg_attr != NULL) {
    m->package = ccb_xstrdup(pkg_attr->value);
  }
  const char *resolve_pkg = m->package != NULL ? m->package : fallback_pkg;
  elem *app = NULL;
  for (size_t i = 0; i < root->nkids; i++) {
    elem *kid = root->kids[i];
    if (strcmp(kid->name, "application") == 0) {
      if (app != NULL) {
        cursor_fail(&c, "multiple <application> elements");
        goto fail;
      }
      app = kid;
    }
  }
  if (app != NULL) {
    m->uses_insert = app->start;
    if (app->close_start != SIZE_MAX) {
      m->comp_insert = app->close_start;
    }
    const attr *app_name = elem_attr(app, "android:name");
    if (app_name != NULL) {
      m->app_class = resolve_name(app_name->value, resolve_pkg);
    }
    for (size_t i = 0; i < app->nkids; i++) {
      elem *kid = app->kids[i];
      if (!is_component_kind(kid->name)) {
        continue; // application attributes and meta-data are app-owned
      }
      const attr *name_attr = elem_attr(kid, "android:name");
      if (name_attr == NULL) {
        cursor_fail(&c, "component without android:name");
        goto fail;
      }
      // An activity-alias names its target activity, which nothing
      // else may reference: it is an entry point of its own.
      const attr *target_attr = elem_attr(kid, "android:targetActivity");
      const char *target = target_attr != NULL ? target_attr->value : NULL;
      manifest_push_entry(m, kid, text, resolve_pkg, kid->name,
        name_attr->value, target);
    }
  } else if (root->close_start != SIZE_MAX) {
    m->uses_insert = root->close_start;
  }
  for (size_t i = 0; i < root->nkids; i++) {
    elem *kid = root->kids[i];
    int is_perm = strcmp(kid->name, "uses-permission") == 0;
    int is_feat = strcmp(kid->name, "uses-feature") == 0;
    if (!is_perm && !is_feat) {
      continue; // uses-sdk, permission declarations, queries, ...: app-owned
    }
    const attr *name_attr = elem_attr(kid, "android:name");
    if (name_attr == NULL && is_perm) {
      cursor_fail(&c, "uses-permission without android:name");
      goto fail;
    }
    const char *raw = name_attr != NULL ? name_attr->value : NULL;
    manifest_push_entry(m, kid, text, resolve_pkg, kid->name, raw, NULL);
  }
  elem_free(root);
  root = NULL;
  if (skip_misc(&c) != 0) {
    goto fail;
  }
  if (c.pos != c.len) {
    cursor_fail(&c, "trailing content after </manifest>");
    goto fail;
  }
  return m;
fail:
  if (err != NULL && *err == NULL) {
    *err = c.err;
    c.err = NULL;
  }
  free(c.err);
  elem_free(root);
  manifest_free(m);
  return NULL;
}

static void warns_push(ccb_manifest_warnings *warns, const char *msg) {
  if (warns == NULL) {
    return;
  }
  strs_push(&warns->msgs, &warns->count, &warns->cap, ccb_xstrdup(msg));
}

void ccb_manifest_warnings_free(ccb_manifest_warnings *warns) {
  if (warns == NULL) {
    return;
  }
  for (size_t i = 0; i < warns->count; i++) {
    free(warns->msgs[i]);
  }
  free(warns->msgs);
  warns->msgs = NULL;
  warns->count = 0;
  warns->cap = 0;
}

// Identity match for conflict detection: same kind and, for named
// entries, the same resolved name. Nameless uses-features have no name
// to conflict on; they only deduplicate on the full normalized key.
static int entry_same_identity(const entry *a, const entry *b) {
  if (strcmp(a->kind, b->kind) != 0) {
    return 0;
  }
  if (a->resolved != NULL && b->resolved != NULL) {
    return strcmp(a->resolved, b->resolved) == 0;
  }
  return 0;
}

// Do a and b declare the same thing: same identity, or — for nameless
// uses-features — same kind and same normalized key. The one predicate
// behind both the app-wins scan and the AAR-vs-AAR scan.
static int entry_declares_same(const entry *a, const entry *b) {
  if (entry_same_identity(a, b)) {
    return 1;
  }
  return a->resolved == NULL && b->resolved == NULL &&
      strcmp(a->kind, b->kind) == 0 && strcmp(a->norm, b->norm) == 0;
}

// Emit an accepted entry's text, rewriting android:name to the resolved
// name when the raw form was relative.
static void emit_entry(ccb_str *out, const entry *e) {
  ccb_str_append(out, "    ");
  if (e->raw != NULL && e->resolved != NULL && strcmp(e->raw, e->resolved) != 0 &&
      e->vstart != SIZE_MAX) {
    ccb_str_append_n(out, e->text, e->vstart);
    ccb_str_append(out, e->resolved);
    ccb_str_append(out, e->text + e->vend);
  } else {
    ccb_str_append(out, e->text);
  }
  ccb_str_append_c(out, '\n');
}

// Does text use prefix: as an attribute name outside quotes? A
// match is `prefix:` preceded by whitespace or '<' and followed by
// a name character, outside any quoted value.
static int text_uses_prefix(const char *text, const char *prefix) {
  size_t plen = strlen(prefix);
  int in_quote = 0;
  char quote = 0;
  for (size_t i = 0; text[i] != '\0'; i++) {
    char ch = text[i];
    if (in_quote) {
      if (ch == quote) {
        in_quote = 0;
      }
      continue;
    }
    if (ch == '"' || ch == '\'') {
      in_quote = 1;
      quote = ch;
      continue;
    }
    if (strncmp(text + i, prefix, plen) == 0 && text[i + plen] == ':' &&
        is_name_char(text[i + plen + 1]) &&
        (i == 0 || is_ws(text[i - 1]) || text[i - 1] == '<')) {
      return 1;
    }
  }
  return 0;
}

// The prefix of the first namespaced attribute in text whose prefix
// is not android:, tools:, or xmlns:, or NULL when there is none.
// Attribute names are scanned outside quoted values; an attribute
// name is a name run followed by optional whitespace then '='.
static char *text_unknown_prefix(const char *text) {
  int in_quote = 0;
  char quote = 0;
  for (size_t i = 0; text[i] != '\0'; i++) {
    char ch = text[i];
    if (in_quote) {
      if (ch == quote) {
        in_quote = 0;
      }
      continue;
    }
    if (ch == '"' || ch == '\'') {
      in_quote = 1;
      quote = ch;
      continue;
    }
    if (!is_name_start(ch)) {
      continue;
    }
    size_t start = i;
    while (is_name_char(text[i])) {
      i++;
    }
    size_t j = i;
    while (is_ws(text[j])) {
      j++;
    }
    if (text[j] != '=') {
      continue;
    }
    const char *colon = memchr(text + start, ':', i - start);
    if (colon == NULL) {
      continue;
    }
    size_t plen = (size_t)(colon - (text + start));
    if (plen == 7 && memcmp(text + start, "android", 7) == 0) {
      continue;
    }
    if (plen == 5 && memcmp(text + start, "tools", 5) == 0) {
      continue;
    }
    if (plen == 5 && memcmp(text + start, "xmlns", 5) == 0) {
      continue;
    }
    return ccb_xstrndup(text + start, plen);
  }
  return NULL;
}

// Offset of the '>' closing the root <manifest ...> open tag, or
// SIZE_MAX when it cannot be found. The scan is quote-aware: a '>'
// inside an attribute value does not close the tag.
static size_t manifest_root_tag_end(const char *text) {
  const char *start = strstr(text, "<manifest");
  if (start == NULL) {
    return SIZE_MAX;
  }
  size_t i = (size_t)(start - text) + 9;
  int in_quote = 0;
  char quote = 0;
  while (text[i] != '\0') {
    char ch = text[i];
    if (in_quote) {
      if (ch == quote) {
        in_quote = 0;
      }
    } else if (ch == '"' || ch == '\'') {
      in_quote = 1;
      quote = ch;
    } else if (ch == '>') {
      return i;
    }
    i++;
  }
  return SIZE_MAX;
}

// True when needle occurs within text[0..len).
static int span_has(const char *text, size_t len, const char *needle) {
  size_t nlen = strlen(needle);
  if (nlen > len) {
    return 0;
  }
  for (size_t i = 0; i + nlen <= len; i++) {
    if (memcmp(text + i, needle, nlen) == 0) {
      return 1;
    }
  }
  return 0;
}

char *ccb_manifest_merge(const char *app_text,
    const char **aar_texts, const char **aar_names, size_t aar_count,
    ccb_manifest_warnings *warns, char **err_out) {
  if (err_out != NULL) {
    *err_out = NULL;
  }
  char *app_err = NULL;
  manifest *app = parse_manifest(app_text, NULL, &app_err);
  if (app == NULL) {
    if (err_out != NULL) {
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_appendf(&s, "app manifest: %s",
        app_err != NULL ? app_err : "parse error");
      *err_out = ccb_str_steal(&s);
    }
    free(app_err);
    return NULL;
  }
  // Accepted entries, in merge order, split by insertion point.
  entry **uses = NULL;
  size_t nuses = 0;
  size_t capuses = 0;
  entry **comps = NULL;
  size_t ncomps = 0;
  size_t capcomps = 0;
  // Whether any accepted entry uses the tools: prefix: the merged
  // manifest must then declare xmlns:tools on its root, or aapt2
  // rejects it with "unbound prefix".
  int needs_tools = 0;
  // First-wins tracking for AAR-vs-AAR conflicts: accepted entries only.
  seen_entry *seen = NULL;
  size_t nseen = 0;
  size_t capseen = 0;
  char *result = NULL;
  for (size_t ai = 0; ai < aar_count; ai++) {
    if (aar_texts[ai] == NULL) {
      continue; // manifest-less AAR: legal, merges nothing
    }
    char *aar_err = NULL;
    manifest *lib = parse_manifest(aar_texts[ai], app->package, &aar_err);
    if (lib == NULL) {
      if (err_out != NULL) {
        ccb_str s;
        ccb_str_init(&s);
        ccb_str_appendf(&s, "AAR %s: malformed AndroidManifest.xml: %s",
          aar_names[ai], aar_err != NULL ? aar_err : "parse error");
        *err_out = ccb_str_steal(&s);
      }
      free(aar_err);
      goto done;
    }
    for (size_t ei = 0; ei < lib->nentries; ei++) {
      entry *e = &lib->entries[ei];
      int is_comp = is_component_kind(e->kind);
      // App wins on name conflict; an identical nameless uses-feature
      // already in the app dedups silently.
      const entry *app_hit = NULL;
      for (size_t k = 0; k < app->nentries; k++) {
        if (entry_declares_same(e, &app->entries[k])) {
          app_hit = &app->entries[k];
          break;
        }
      }
      if (app_hit != NULL) {
        if (e->resolved != NULL) {
          ccb_str s;
          ccb_str_init(&s);
          ccb_str_appendf(&s, "AAR %s: %s %s already declared in the app manifest; keeping the app's version",
            aar_names[ai], e->kind, e->resolved);
          char *msg = ccb_str_steal(&s);
          warns_push(warns, msg);
          free(msg);
        }
        continue;
      }
      // AAR-vs-AAR: same identity, same content dedups silently;
      // same identity, different content keeps the first with a warning.
      const seen_entry *first = NULL;
      for (size_t k = 0; k < nseen; k++) {
        if (entry_declares_same(e, seen[k].e)) {
          first = &seen[k];
          break;
        }
      }
      if (first != NULL) {
        if (strcmp(e->norm, first->e->norm) != 0) {
          ccb_str s;
          ccb_str_init(&s);
          ccb_str_appendf(&s, "AAR %s: %s %s conflicts with the same entry from AAR %s; keeping the first",
            aar_names[ai], e->kind, e->resolved, first->aar);
          char *msg = ccb_str_steal(&s);
          warns_push(warns, msg);
          free(msg);
        }
        continue;
      }
      // Accept: move the entry out of the library manifest so it
      // survives manifest_free below.
      entry *kept = ccb_xmalloc(sizeof(*kept));
      *kept = *e;
      memset(e, 0, sizeof(*e));
      if (is_comp) {
        entries_push(&comps, &ncomps, &capcomps, kept);
      } else {
        entries_push(&uses, &nuses, &capuses, kept);
      }
      if (nseen == capseen) {
        size_t ncap = capseen == 0 ? 8 : capseen * 2;
        seen = ccb_xrealloc(seen, ncap * sizeof(*seen));
        capseen = ncap;
      }
      seen[nseen].e = kept;
      seen[nseen].aar = aar_names[ai];
      nseen++;
      // Namespaced attributes travel with the entry text, so the
      // merged manifest must declare the namespace. tools: is the
      // only other prefix real AAR manifests use; anything else has
      // no known URI and fails the merge with a clear error instead
      // of emitting an invalid manifest for aapt2 to reject.
      if (text_uses_prefix(kept->text, "tools")) {
        needs_tools = 1;
      }
      char *unknown = text_unknown_prefix(kept->text);
      if (unknown != NULL) {
        if (err_out != NULL) {
          ccb_str s;
          ccb_str_init(&s);
          ccb_str_appendf(&s, "AAR %s: manifest entry uses namespace prefix '%s' with no known URI",
            aar_names[ai], unknown);
          *err_out = ccb_str_steal(&s);
        }
        free(unknown);
        manifest_free(lib);
        goto done;
      }
    }
    manifest_free(lib);
  }
  if (ncomps > 0 && app->comp_insert == SIZE_MAX) {
    if (err_out != NULL) {
      *err_out = ccb_xstrdup(
          "cannot merge AAR components: app manifest has no <application> element");
    }
    goto done;
  }
  if (nuses > 0 && app->uses_insert == SIZE_MAX) {
    if (err_out != NULL) {
      *err_out = ccb_xstrdup(
          "cannot merge AAR entries: app manifest has no insertion point");
    }
    goto done;
  }
  {
    ccb_str out;
    ccb_str_init(&out);
    size_t pos = 0;
    if (needs_tools) {
      size_t root_end = manifest_root_tag_end(app_text);
      if (root_end != SIZE_MAX &&
          !span_has(app_text, root_end, "xmlns:tools=")) {
        ccb_str_append_n(&out, app_text, root_end);
        ccb_str_append(&out,
          " xmlns:tools=\"http://schemas.android.com/tools\"");
        pos = root_end;
      }
    }
    if (nuses > 0) {
      ccb_str_append_n(&out, app_text + pos, app->uses_insert - pos);
      for (size_t i = 0; i < nuses; i++) {
        emit_entry(&out, uses[i]);
      }
      pos = app->uses_insert;
    }
    if (ncomps > 0) {
      ccb_str_append_n(&out, app_text + pos, app->comp_insert - pos);
      for (size_t i = 0; i < ncomps; i++) {
        emit_entry(&out, comps[i]);
      }
      pos = app->comp_insert;
    }
    ccb_str_append(&out, app_text + pos);
    result = ccb_str_steal(&out);
  }
done:
  for (size_t i = 0; i < nuses; i++) {
    entry_free_contents(uses[i]);
    free(uses[i]);
  }
  free(uses);
  for (size_t i = 0; i < ncomps; i++) {
    entry_free_contents(comps[i]);
    free(comps[i]);
  }
  free(comps);
  free(seen);
  manifest_free(app);
  return result;
}

char *ccb_manifest_package(const char *manifest_text) {
  const char *m = strstr(manifest_text, "package=\"");
  if (m == NULL) {
    return NULL;
  }
  m += 9;
  const char *end = strchr(m, '"');
  if (end == NULL) {
    return NULL;
  }
  return ccb_xstrndup(m, (size_t)(end - m));
}

int ccb_manifest_entry_points(const char *text, const char *fallback_pkg,
    char ***out, size_t *n, char **err_out) {
  *out = NULL;
  *n = 0;
  if (err_out != NULL) {
    *err_out = NULL;
  }
  char *err = NULL;
  manifest *m = parse_manifest(text, fallback_pkg, &err);
  if (m == NULL) {
    if (err_out != NULL) {
      *err_out = err;
    } else {
      free(err);
    }
    return -1;
  }
  char **names = NULL;
  size_t count = 0;
  size_t cap = 0;
  if (m->app_class != NULL) {
    strs_push(&names, &count, &cap, ccb_xstrdup(m->app_class));
  }
  for (size_t i = 0; i < m->nentries; i++) {
    entry *e = &m->entries[i];
    if (!is_component_kind(e->kind)) {
      continue;
    }
    if (e->resolved != NULL) {
      strs_push(&names, &count, &cap, ccb_xstrdup(e->resolved));
    }
    if (e->target != NULL) {
      strs_push(&names, &count, &cap, ccb_xstrdup(e->target));
    }
  }
  manifest_free(m);
  *out = names;
  *n = count;
  return 0;
}
