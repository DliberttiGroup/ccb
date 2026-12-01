// ccb_deps: `ccb deps` — resolved dependency tree inspector.
//
// The tree is rebuilt from the cache: the public resolve result is a
// flat list, so each resolved artifact's POM is re-read for its
// <dependencies>. Property substitution, parent merging,
// dependencyManagement defaults, and active profiles mirror the
// resolver's inputs, so the tree agrees with the resolved set. The
// resolved set stays the source of truth: a POM this module cannot
// parse, a parent it cannot locate (range/snapshot), or a version it
// cannot substitute degrades to a missing edge or annotation, never
// to an invented version.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_config.h"
#include "ccb_deps.h"
#include "ccb_diag.h"
#include "ccb_fs.h"
#include "ccb_maven.h"
#include "ccb_str.h"
#include <stdarg.h>

#define DEPS_STACK_MAX 12
#define DEPS_NAME_MAX 48
#define DEPS_PATH_MAX 640
#define DEPS_PARENT_MAX 10
#define DEPS_DEPTH_MAX 256

// Grow an arena array: doubles the capacity, returns the new base.
#define DEPS_GROW(a, arr, count, cap, type) do { \
    if ((count) == (cap)) { \
      size_t deps_ncap = (cap) == 0 ? 4 : (cap) * 2; \
      type *deps_narr = ccb_arena_alloc((a), deps_ncap * sizeof(type)); \
      if ((count) > 0) { \
        memcpy(deps_narr, (arr), (count) * sizeof(type)); \
      } \
      (arr) = deps_narr; \
      (cap) = deps_ncap; \
    } \
  } while (0)

static int deps_is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// vsnprintf into arena memory: the single way to build short derived
// strings (coordinates, notes) without a ccb_str dance.
static char *deps_format(ccb_arena *a, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  va_list aq;
  va_copy(aq, ap);
  int n = vsnprintf(NULL, 0, fmt, aq);
  va_end(aq);
  if (n < 0) {
    va_end(ap);
    return ccb_arena_strdup(a, "");
  }
  char *out = ccb_arena_alloc(a, (size_t)n + 1);
  vsnprintf(out, (size_t)n + 1, fmt, ap);
  va_end(ap);
  return out;
}

// ---------- POM model ----------

typedef struct {
  char *group;
  char *artifact;
} deps_excl;

typedef struct {
  char *group;
  char *artifact;
  char *version; // NULL: unset (dependencyManagement fills it)
  char *scope; // NULL: unset (compile)
  char *optional; // NULL: unset (false)
  deps_excl *excls;
  size_t excl_count;
  size_t excl_cap;
} deps_dep;

typedef struct {
  char *key;
  char *val;
} deps_prop;

typedef struct {
  char *id;
  int active_default;
  deps_prop *props;
  size_t props_count;
  size_t props_cap;
  deps_dep *deps;
  size_t deps_count;
  size_t deps_cap;
  deps_dep *mgmt;
  size_t mgmt_count;
  size_t mgmt_cap;
} deps_profile;

typedef struct {
  char *group;
  char *artifact;
  char *version; // NULL: inherited from the parent
  char *parent_group;
  char *parent_artifact;
  char *parent_version;
  deps_prop *props;
  size_t props_count;
  size_t props_cap;
  deps_dep *deps;
  size_t deps_count;
  size_t deps_cap;
  deps_dep *mgmt;
  size_t mgmt_count;
  size_t mgmt_cap;
  deps_profile *profiles;
  size_t profiles_count;
  size_t profiles_cap;
} deps_pom;

// ---------- POM parser ----------

// Which <dependencies> list a <dependency> belongs to.
#define DEPS_LIST_PLAIN 0
#define DEPS_LIST_MGMT 1
#define DEPS_LIST_PROF_DEP 2
#define DEPS_LIST_PROF_MGMT 3

typedef struct {
  const char *prefix;
  int list;
} deps_list_prefix;

static const deps_list_prefix DEPS_LISTS[] = {
  { "project/dependencies/dependency", DEPS_LIST_PLAIN },
  { "project/dependencyManagement/dependencies/dependency", DEPS_LIST_MGMT },
  { "project/profiles/profile/dependencies/dependency", DEPS_LIST_PROF_DEP },
  { "project/profiles/profile/dependencyManagement/dependencies/dependency",
    DEPS_LIST_PROF_MGMT },
};

typedef struct {
  ccb_arena *a;
  const char *p;
  const char *end;
  char stack[DEPS_STACK_MAX][DEPS_NAME_MAX];
  const char *tstart[DEPS_STACK_MAX];
  size_t plen[DEPS_STACK_MAX];
  char path[DEPS_PATH_MAX];
  int depth;
  int skip; // open-tag depth beyond the stack (opaque subtree)
  deps_pom *pom;
  int failed;
} deps_parser;

// Resolve a dep-list id to its array/count/cap in pom. Profile lists
// use the last profile; 0 when there is none.
static int deps_list(deps_pom *pom, int list, deps_dep ***arr, size_t **count,
    size_t **cap) {
  deps_profile *prof = NULL;
  if (list == DEPS_LIST_PROF_DEP || list == DEPS_LIST_PROF_MGMT) {
    if (pom->profiles_count == 0) {
      return 0;
    }
    prof = &pom->profiles[pom->profiles_count - 1];
  }
  switch (list) {
    case DEPS_LIST_PLAIN:
      *arr = &pom->deps;
      *count = &pom->deps_count;
      *cap = &pom->deps_cap;
      return 1;
    case DEPS_LIST_MGMT:
      *arr = &pom->mgmt;
      *count = &pom->mgmt_count;
      *cap = &pom->mgmt_cap;
      return 1;
    case DEPS_LIST_PROF_DEP:
      *arr = &prof->deps;
      *count = &prof->deps_count;
      *cap = &prof->deps_cap;
      return 1;
    default:
      *arr = &prof->mgmt;
      *count = &prof->mgmt_count;
      *cap = &prof->mgmt_cap;
      return 1;
  }
}

static deps_dep *deps_last_dep(deps_pom *pom, int list) {
  deps_dep **arr = NULL;
  size_t *count = NULL;
  size_t *cap = NULL;
  if (!deps_list(pom, list, &arr, &count, &cap)) {
    return NULL;
  }
  if (*count == 0) {
    return NULL;
  }
  return &(*arr)[*count - 1];
}

// First occurrence wins, matching the resolver's property rule.
static void deps_prop_put(ccb_arena *a, deps_pom *pom, char *key, char *val) {
  for (size_t i = 0; i < pom->props_count; i++) {
    if (strcmp(pom->props[i].key, key) == 0) {
      return;
    }
  }
  DEPS_GROW(a, pom->props, pom->props_count, pom->props_cap, deps_prop);
  pom->props[pom->props_count].key = key;
  pom->props[pom->props_count].val = val;
  pom->props_count++;
}

static const char *deps_prop_get(const deps_pom *pom, const char *key) {
  for (size_t i = 0; i < pom->props_count; i++) {
    if (strcmp(pom->props[i].key, key) == 0) {
      return pom->props[i].val;
    }
  }
  return NULL;
}

// Field ids for the exact-path close table.
enum {
  F_GROUP,
  F_ARTIFACT,
  F_VERSION,
  F_PARENT_GROUP,
  F_PARENT_ARTIFACT,
  F_PARENT_VERSION,
  F_PROFILE_ID,
  F_PROFILE_ACTIVE,
};

typedef struct {
  const char *path;
  int field;
} deps_close_field;

static const deps_close_field DEPS_CLOSE_FIELDS[] = {
  { "project/groupId", F_GROUP },
  { "project/artifactId", F_ARTIFACT },
  { "project/version", F_VERSION },
  { "project/parent/groupId", F_PARENT_GROUP },
  { "project/parent/artifactId", F_PARENT_ARTIFACT },
  { "project/parent/version", F_PARENT_VERSION },
  { "project/profiles/profile/id", F_PROFILE_ID },
  { "project/profiles/profile/activation/activeByDefault", F_PROFILE_ACTIVE },
};

static void deps_set_field(deps_parser *ps, int field, const char *text) {
  deps_pom *pom = ps->pom;
  deps_profile *prof = NULL;
  char **slot = NULL;
  if (field == F_PROFILE_ID || field == F_PROFILE_ACTIVE) {
    if (pom->profiles_count == 0) {
      return;
    }
    prof = &pom->profiles[pom->profiles_count - 1];
    if (field == F_PROFILE_ID) {
      if (prof->id == NULL) {
        prof->id = ccb_arena_strdup(ps->a, text);
      }
    } else {
      prof->active_default = strcmp(text, "true") == 0;
    }
    return;
  }
  switch (field) {
    case F_GROUP:
      slot = &pom->group;
      break;
    case F_ARTIFACT:
      slot = &pom->artifact;
      break;
    case F_VERSION:
      slot = &pom->version;
      break;
    case F_PARENT_GROUP:
      slot = &pom->parent_group;
      break;
    case F_PARENT_ARTIFACT:
      slot = &pom->parent_artifact;
      break;
    default:
      slot = &pom->parent_version;
      break;
  }
  if (*slot == NULL) {
    *slot = ccb_arena_strdup(ps->a, text);
  }
}

// Set one dep field (groupId/artifactId/version/scope/optional) on
// dep when rest is "/<field>"; 1 when rest named a dep field.
static int deps_set_dep_field(deps_dep *dep, const char *rest,
    const char *text, ccb_arena *a) {
  char **slot = NULL;
  if (strcmp(rest, "/groupId") == 0) {
    slot = &dep->group;
  } else if (strcmp(rest, "/artifactId") == 0) {
    slot = &dep->artifact;
  } else if (strcmp(rest, "/version") == 0) {
    slot = &dep->version;
  } else if (strcmp(rest, "/scope") == 0) {
    slot = &dep->scope;
  } else if (strcmp(rest, "/optional") == 0) {
    slot = &dep->optional;
  } else {
    return 0;
  }
  if (*slot == NULL) {
    *slot = ccb_arena_strdup(a, text);
  }
  return 1;
}

// Set one exclusion field on dep's last exclusion when rest is
// "/exclusions/exclusion/<field>"; 1 when rest named an exclusion.
static int deps_set_excl_field(deps_dep *dep, const char *rest,
    const char *text, ccb_arena *a) {
  const char *prefix = "/exclusions/exclusion/";
  size_t n = strlen(prefix);
  deps_excl *excl = NULL;
  char **slot = NULL;
  if (strncmp(rest, prefix, n) != 0) {
    return 0;
  }
  if (dep->excl_count == 0) {
    return 1;
  }
  excl = &dep->excls[dep->excl_count - 1];
  if (strcmp(rest + n, "groupId") == 0) {
    slot = &excl->group;
  } else if (strcmp(rest + n, "artifactId") == 0) {
    slot = &excl->artifact;
  } else {
    return 1;
  }
  if (*slot == NULL) {
    *slot = ccb_arena_strdup(a, text);
  }
  return 1;
}

// Path after a list prefix: "prefix/rest" -> "/rest", else NULL.
static const char *deps_path_rest(const char *path, const char *prefix) {
  size_t n = strlen(prefix);
  if (strncmp(path, prefix, n) != 0 || path[n] != '/') {
    return NULL;
  }
  return path + n;
}

static void deps_close_path(deps_parser *ps, const char *text) {
  const char *path = ps->path;
  deps_pom *pom = ps->pom;
  if (text[0] == '\0') {
    return;
  }
  if (strncmp(path, "project/properties/", 19) == 0) {
    const char *key = path + 19;
    if (strchr(key, '/') == NULL) {
      deps_prop_put(ps->a, pom, ccb_arena_strdup(ps->a, key),
        ccb_arena_strdup(ps->a, text));
    }
    return;
  }
  if (strncmp(path, "project/profiles/profile/properties/", 38) == 0) {
    const char *key = path + 38;
    if (pom->profiles_count == 0 || strchr(key, '/') != NULL) {
      return;
    }
    deps_profile *prof = &pom->profiles[pom->profiles_count - 1];
    for (size_t i = 0; i < prof->props_count; i++) {
      if (strcmp(prof->props[i].key, key) == 0) {
        return;
      }
    }
    DEPS_GROW(ps->a, prof->props, prof->props_count, prof->props_cap,
      deps_prop);
    prof->props[prof->props_count].key = ccb_arena_strdup(ps->a, key);
    prof->props[prof->props_count].val = ccb_arena_strdup(ps->a, text);
    prof->props_count++;
    return;
  }
  for (size_t i = 0; i < CCB_ARRAY_LEN(DEPS_CLOSE_FIELDS); i++) {
    if (strcmp(path, DEPS_CLOSE_FIELDS[i].path) == 0) {
      deps_set_field(ps, DEPS_CLOSE_FIELDS[i].field, text);
      return;
    }
  }
  for (size_t i = 0; i < CCB_ARRAY_LEN(DEPS_LISTS); i++) {
    const char *rest = deps_path_rest(path, DEPS_LISTS[i].prefix);
    deps_dep *dep = NULL;
    if (rest == NULL) {
      continue;
    }
    dep = deps_last_dep(pom, DEPS_LISTS[i].list);
    if (dep == NULL) {
      return;
    }
    if (deps_set_dep_field(dep, rest, text, ps->a)) {
      return;
    }
    if (deps_set_excl_field(dep, rest, text, ps->a)) {
      return;
    }
  }
}

// Path is exactly prefix + suffix.
static int deps_path_is(const char *path, const char *prefix,
    const char *suffix) {
  size_t n = strlen(prefix);
  if (strncmp(path, prefix, n) != 0) {
    return 0;
  }
  return strcmp(path + n, suffix) == 0;
}

static void deps_open_path(deps_parser *ps) {
  ccb_arena *a = ps->a;
  deps_pom *pom = ps->pom;
  const char *path = ps->path;
  if (strcmp(path, "project/profiles/profile") == 0) {
    DEPS_GROW(a, pom->profiles, pom->profiles_count, pom->profiles_cap,
      deps_profile);
    memset(&pom->profiles[pom->profiles_count], 0, sizeof(deps_profile));
    pom->profiles_count++;
    return;
  }
  for (size_t i = 0; i < CCB_ARRAY_LEN(DEPS_LISTS); i++) {
    deps_dep **arr = NULL;
    size_t *count = NULL;
    size_t *cap = NULL;
    if (strcmp(path, DEPS_LISTS[i].prefix) == 0) {
      if (!deps_list(pom, DEPS_LISTS[i].list, &arr, &count, &cap)) {
        return;
      }
      DEPS_GROW(a, *arr, *count, *cap, deps_dep);
      memset(&(*arr)[*count], 0, sizeof(deps_dep));
      (*count)++;
      return;
    }
    if (deps_path_is(path, DEPS_LISTS[i].prefix, "/exclusions/exclusion")) {
      deps_dep *dep = deps_last_dep(pom, DEPS_LISTS[i].list);
      if (dep == NULL) {
        return;
      }
      DEPS_GROW(a, dep->excls, dep->excl_count, dep->excl_cap, deps_excl);
      memset(&dep->excls[dep->excl_count], 0, sizeof(deps_excl));
      dep->excl_count++;
      return;
    }
  }
}

static char *deps_trimmed(ccb_arena *a, const char *s, size_t n) {
  while (n > 0 && deps_is_space(*s)) {
    s++;
    n--;
  }
  while (n > 0 && deps_is_space(s[n - 1])) {
    n--;
  }
  return ccb_arena_strndup(a, s, n);
}

static void deps_push(deps_parser *ps, const char *name, size_t nlen) {
  size_t plen = strlen(ps->path);
  size_t copy = nlen < DEPS_NAME_MAX - 1 ? nlen : DEPS_NAME_MAX - 1;
  ps->plen[ps->depth] = plen;
  if (ps->depth > 0) {
    ps->path[plen++] = '/';
  }
  memcpy(ps->path + plen, name, copy);
  ps->path[plen + copy] = '\0';
  memcpy(ps->stack[ps->depth], name, copy);
  ps->stack[ps->depth][copy] = '\0';
  ps->depth++;
}

static void deps_pop(deps_parser *ps) {
  ps->depth--;
  ps->path[ps->plen[ps->depth]] = '\0';
}

static void deps_skip_to(deps_parser *ps, const char *marker) {
  const char *hit = strstr(ps->p, marker);
  if (hit == NULL) {
    ps->failed = 1;
    return;
  }
  ps->p = hit + strlen(marker);
}

// Open tag at ps->p ('<'). Handles self-closing tags by running the
// close logic with empty text right after the open logic.
static void deps_open_tag(deps_parser *ps) {
  const char *p = ps->p + 1;
  const char *name = p;
  const char *q = NULL;
  const char *after = NULL;
  char quote = '\0';
  int self_close = 0;
  size_t nlen = 0;
  while (p < ps->end && *p != ' ' && *p != '\t' && *p != '\n' &&
      *p != '\r' && *p != '/' && *p != '>') {
    p++;
  }
  nlen = (size_t)(p - name);
  if (nlen == 0) {
    ps->failed = 1;
    return;
  }
  q = p;
  while (q < ps->end) {
    if (quote != '\0') {
      if (*q == quote) {
        quote = '\0';
      }
    } else if (*q == '\'' || *q == '"') {
      quote = *q;
    } else if (*q == '>') {
      break;
    }
    q++;
  }
  if (q >= ps->end) {
    ps->failed = 1;
    return;
  }
  if (q > ps->p + 1 && q[-1] == '/') {
    self_close = 1;
  }
  after = q + 1;
  if (ps->skip > 0) {
    if (!self_close) {
      ps->skip++;
    }
    ps->p = after;
    return;
  }
  if (ps->depth >= DEPS_STACK_MAX) {
    if (!self_close) {
      ps->skip = 1;
    }
    ps->p = after;
    return;
  }
  deps_push(ps, name, nlen);
  ps->tstart[ps->depth - 1] = after;
  deps_open_path(ps);
  ps->p = after;
  if (self_close) {
    deps_close_path(ps, "");
    deps_pop(ps);
  }
}

static void deps_close_tag(deps_parser *ps) {
  const char *p = ps->p + 2;
  const char *name = p;
  const char *gt = NULL;
  const char *after = NULL;
  const char *text_start = NULL;
  char *text = NULL;
  size_t nlen = 0;
  while (p < ps->end && *p != ' ' && *p != '\t' && *p != '\n' &&
      *p != '\r' && *p != '>') {
    p++;
  }
  nlen = (size_t)(p - name);
  gt = memchr(p, '>', (size_t)(ps->end - p));
  if (gt == NULL) {
    ps->failed = 1;
    return;
  }
  after = gt + 1;
  if (ps->skip > 0) {
    ps->skip--;
    ps->p = after;
    return;
  }
  if (ps->depth == 0) {
    ps->failed = 1;
    return;
  }
  if (strlen(ps->stack[ps->depth - 1]) != nlen ||
      memcmp(ps->stack[ps->depth - 1], name, nlen) != 0) {
    ps->failed = 1;
    return;
  }
  text_start = ps->tstart[ps->depth - 1];
  text = deps_trimmed(ps->a, text_start, (size_t)(ps->p - text_start));
  deps_close_path(ps, text);
  deps_pop(ps);
  ps->p = after;
}

// 0 on malformed XML, else 1. Text must be NUL-terminated.
static int deps_parse_pom(ccb_arena *a, const char *text, size_t len,
    deps_pom *pom) {
  deps_parser ps;
  memset(&ps, 0, sizeof ps);
  ps.a = a;
  ps.p = text;
  ps.end = text + len;
  ps.pom = pom;
  while (ps.p < ps.end && !ps.failed) {
    const char *lt = memchr(ps.p, '<', (size_t)(ps.end - ps.p));
    if (lt == NULL) {
      break;
    }
    ps.p = lt;
    if (lt + 1 >= ps.end) {
      ps.failed = 1;
      break;
    }
    if (lt[1] == '!') {
      if (strncmp(lt, "<!--", 4) == 0) {
        deps_skip_to(&ps, "-->");
      } else if (strncmp(lt, "<![CDATA[", 9) == 0) {
        deps_skip_to(&ps, "]]>");
      } else {
        deps_skip_to(&ps, ">");
      }
    } else if (lt[1] == '?') {
      deps_skip_to(&ps, "?>");
    } else if (lt[1] == '/') {
      deps_close_tag(&ps);
    } else {
      deps_open_tag(&ps);
    }
  }
  if (ps.failed || ps.depth != 0 || ps.skip != 0) {
    return 0;
  }
  return 1;
}

// ---------- Property substitution ----------

// Replace the first ${...} in raw; NULL + *bad on an unresolvable
// reference. Lookup: project.* coords, ${env:VAR}, then properties.
static char *deps_subst_one(ccb_arena *a, const deps_pom *pom,
    const char *raw, int *bad) {
  const char *d = strstr(raw, "${");
  const char *e = NULL;
  char *name = NULL;
  const char *val = NULL;
  size_t pre = 0;
  size_t vlen = 0;
  size_t suf = 0;
  char *out = NULL;
  if (d == NULL) {
    return ccb_arena_strdup(a, raw);
  }
  e = strchr(d + 2, '}');
  if (e == NULL) {
    *bad = 1;
    return NULL;
  }
  name = ccb_arena_strndup(a, d + 2, (size_t)(e - (d + 2)));
  if (strcmp(name, "project.groupId") == 0) {
    val = pom->group;
  } else if (strcmp(name, "project.artifactId") == 0) {
    val = pom->artifact;
  } else if (strcmp(name, "project.version") == 0) {
    val = pom->version;
  } else if (strncmp(name, "env:", 4) == 0) {
    val = getenv(name + 4);
  } else {
    val = deps_prop_get(pom, name);
  }
  if (val == NULL) {
    *bad = 1;
    return NULL;
  }
  pre = (size_t)(d - raw);
  vlen = strlen(val);
  suf = strlen(e + 1);
  out = ccb_arena_alloc(a, pre + vlen + suf + 1);
  memcpy(out, raw, pre);
  memcpy(out + pre, val, vlen);
  memcpy(out + pre + vlen, e + 1, suf + 1);
  return out;
}

// Expand all ${...} (a few passes cover nested references); NULL +
// *bad when any reference cannot resolve.
static char *deps_subst(ccb_arena *a, const deps_pom *pom, const char *raw,
    int *bad) {
  char *cur = ccb_arena_strdup(a, raw);
  for (int pass = 0; pass < 4; pass++) {
    if (strstr(cur, "${") == NULL) {
      return cur;
    }
    cur = deps_subst_one(a, pom, cur, bad);
    if (*bad) {
      return NULL;
    }
  }
  if (strstr(cur, "${") != NULL) {
    *bad = 1;
    return NULL;
  }
  return cur;
}

// ---------- Parent merging ----------

static int deps_dep_present(deps_dep *arr, size_t count, const char *group,
    const char *artifact) {
  for (size_t i = 0; i < count; i++) {
    if (arr[i].group != NULL && arr[i].artifact != NULL &&
        strcmp(arr[i].group, group) == 0 &&
        strcmp(arr[i].artifact, artifact) == 0) {
      return 1;
    }
  }
  return 0;
}

static void deps_merge_deps(ccb_arena *a, deps_dep **arr, size_t *count,
    size_t *cap, deps_dep *src, size_t src_count) {
  for (size_t i = 0; i < src_count; i++) {
    deps_dep *d = &src[i];
    if (d->group == NULL || d->artifact == NULL) {
      continue;
    }
    if (deps_dep_present(*arr, *count, d->group, d->artifact)) {
      continue;
    }
    DEPS_GROW(a, *arr, *count, *cap, deps_dep);
    (*arr)[*count] = *d;
    (*count)++;
  }
}

// Parent entries merge into the child; child entries win, nearest
// ancestor wins among parents. Coordinates inherit when omitted.
static void deps_merge_parent(ccb_arena *a, deps_pom *child,
    const deps_pom *parent) {
  for (size_t i = 0; i < parent->props_count; i++) {
    deps_prop_put(a, child, parent->props[i].key, parent->props[i].val);
  }
  deps_merge_deps(a, &child->deps, &child->deps_count, &child->deps_cap,
    parent->deps, parent->deps_count);
  deps_merge_deps(a, &child->mgmt, &child->mgmt_count, &child->mgmt_cap,
    parent->mgmt, parent->mgmt_count);
  for (size_t i = 0; i < parent->profiles_count; i++) {
    deps_profile *prof = &parent->profiles[i];
    int seen = 0;
    if (prof->id == NULL) {
      continue;
    }
    for (size_t j = 0; j < child->profiles_count; j++) {
      if (child->profiles[j].id != NULL &&
          strcmp(child->profiles[j].id, prof->id) == 0) {
        seen = 1;
      }
    }
    if (seen) {
      continue;
    }
    DEPS_GROW(a, child->profiles, child->profiles_count,
      child->profiles_cap, deps_profile);
    child->profiles[child->profiles_count] = *prof;
    child->profiles_count++;
  }
  if (child->group == NULL) {
    child->group = parent->group;
  }
  if (child->version == NULL) {
    child->version = parent->version;
  }
}

// A profile is active when its id is listed in [deps] maven_profiles,
// or when it is activeByDefault and that list is empty.
static int deps_profile_active(const ccb_config *cfg,
    const deps_profile *prof) {
  for (size_t i = 0; i < cfg->maven_profiles_count; i++) {
    if (prof->id != NULL && strcmp(cfg->maven_profiles[i], prof->id) == 0) {
      return 1;
    }
  }
  return prof->active_default && cfg->maven_profiles_count == 0;
}

// Active profiles contribute properties, dependencies, and
// dependencyManagement to the effective POM (plain entries win).
static void deps_merge_profiles(ccb_arena *a, const ccb_config *cfg,
    deps_pom *pom) {
  for (size_t i = 0; i < pom->profiles_count; i++) {
    deps_profile *prof = &pom->profiles[i];
    if (!deps_profile_active(cfg, prof)) {
      continue;
    }
    for (size_t j = 0; j < prof->props_count; j++) {
      deps_prop_put(a, pom, prof->props[j].key, prof->props[j].val);
    }
    deps_merge_deps(a, &pom->deps, &pom->deps_count, &pom->deps_cap,
      prof->deps, prof->deps_count);
    deps_merge_deps(a, &pom->mgmt, &pom->mgmt_count, &pom->mgmt_cap,
      prof->mgmt, prof->mgmt_count);
  }
}

// ---------- POM loading ----------

// Cache path for an artifact leaf: cache/group-path/artifact/version/leaf.
static char *deps_cache_leaf(ccb_arena *a, const char *cache,
    const char *group, const char *artifact, const char *version,
    const char *leaf) {
  ccb_str s;
  char *out = NULL;
  ccb_str_init(&s);
  ccb_str_append(&s, cache);
  ccb_str_append_c(&s, '/');
  for (const char *p = group; *p != '\0'; p++) {
    ccb_str_append_c(&s, *p == '.' ? '/' : *p);
  }
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, artifact);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, version);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, leaf);
  out = ccb_arena_strdup(a, s.buf);
  ccb_str_free(&s);
  return out;
}

// Cache path of a POM named by coordinates. NULL when the version is
// a spec this module cannot locate (range, LATEST, RELEASE) or the
// file is absent. Snapshot versions take the timestamped POM in the
// version directory (first, sorted).
static char *deps_cache_pom_path(ccb_arena *a, const char *cache,
    const char *group, const char *artifact, const char *version) {
  size_t vlen = strlen(version);
  if (strchr(version, '[') != NULL || strchr(version, '(') != NULL) {
    return NULL;
  }
  if (strcmp(version, "LATEST") == 0 || strcmp(version, "RELEASE") == 0) {
    return NULL;
  }
  if (vlen > 9 && strcmp(version + vlen - 9, "-SNAPSHOT") == 0) {
    ccb_str dir;
    char **files = NULL;
    size_t count = 0;
    char *out = NULL;
    ccb_str_init(&dir);
    ccb_str_append(&dir, cache);
    ccb_str_append_c(&dir, '/');
    for (const char *p = group; *p != '\0'; p++) {
      ccb_str_append_c(&dir, *p == '.' ? '/' : *p);
    }
    ccb_str_append_c(&dir, '/');
    ccb_str_append(&dir, artifact);
    ccb_str_append_c(&dir, '/');
    ccb_str_append(&dir, version);
    if (ccb_collect_files(dir.buf, ".pom", &files, &count) != CCB_OK ||
        count == 0) {
      ccb_str_free(&dir);
      return NULL;
    }
    out = ccb_arena_strdup(a, files[0]);
    ccb_free_str_array(files, count);
    ccb_str_free(&dir);
    return out;
  }
  {
    ccb_str leaf;
    char *path = NULL;
    ccb_str_init(&leaf);
    ccb_str_append(&leaf, artifact);
    ccb_str_append_c(&leaf, '-');
    ccb_str_append(&leaf, version);
    ccb_str_append(&leaf, ".pom");
    path = deps_cache_leaf(a, cache, group, artifact, version, leaf.buf);
    ccb_str_free(&leaf);
    if (!ccb_path_exists(path)) {
      return NULL;
    }
    return path;
  }
}

static int deps_seen(char **seen, size_t count, const char *coord) {
  for (size_t i = 0; i < count; i++) {
    if (strcmp(seen[i], coord) == 0) {
      return 1;
    }
  }
  return 0;
}

// Load and merge a POM file: parse it, walk the <parent> chain
// (child props substitute the parent reference, per the resolver),
// then merge active profiles. NULL when the file is missing or
// unparseable; the caller then treats the artifact as a leaf.
static deps_pom *deps_load_file(ccb_arena *a, const ccb_config *cfg,
    const char *cache, const char *pom_path, char **seen, size_t *seen_count,
    int depth) {
  char *text = NULL;
  size_t len = 0;
  deps_pom *pom = NULL;
  if (depth > DEPS_PARENT_MAX) {
    return NULL;
  }
  if (ccb_read_file(pom_path, &text, &len) != CCB_OK) {
    return NULL;
  }
  pom = ccb_arena_alloc(a, sizeof *pom);
  memset(pom, 0, sizeof *pom);
  if (!deps_parse_pom(a, text, len, pom)) {
    free(text);
    return NULL;
  }
  free(text);
  if (pom->parent_group != NULL && pom->parent_artifact != NULL &&
      pom->parent_version != NULL) {
    int bad = 0;
    char *pg = deps_subst(a, pom, pom->parent_group, &bad);
    char *pa = bad ? NULL : deps_subst(a, pom, pom->parent_artifact, &bad);
    char *pv = bad ? NULL : deps_subst(a, pom, pom->parent_version, &bad);
    if (!bad) {
      char *coord = deps_format(a, "%s:%s:%s", pg, pa, pv);
      if (!deps_seen(seen, *seen_count, coord) &&
          *seen_count < DEPS_PARENT_MAX + 2) {
        char *ppath = NULL;
        deps_pom *parent = NULL;
        seen[(*seen_count)++] = coord;
        ppath = deps_cache_pom_path(a, cache, pg, pa, pv);
        if (ppath != NULL) {
          parent = deps_load_file(a, cfg, cache, ppath, seen, seen_count,
            depth + 1);
        }
        if (parent != NULL) {
          deps_merge_parent(a, pom, parent);
        }
      }
    }
  }
  deps_merge_profiles(a, cfg, pom);
  return pom;
}

// POM path for a resolved entry: the artifact path with its extension
// swapped to .pom (pom entries already point at the POM).
static char *deps_pom_path_for_entry(ccb_arena *a, const char *path) {
  const char *slash = strrchr(path, '/');
  const char *base = slash == NULL ? path : slash + 1;
  const char *dot = strrchr(base, '.');
  if (dot == NULL) {
    return NULL;
  }
  if (strcmp(dot, ".pom") == 0) {
    return ccb_arena_strdup(a, path);
  }
  if (strcmp(dot, ".aar") == 0 || strcmp(dot, ".jar") == 0) {
    return deps_format(a, "%.*s.pom", (int)(dot - path), path);
  }
  return NULL;
}

// Load the merged POM for one resolved entry. NULL when the POM is
// missing or unusable; the artifact is then a leaf.
static deps_pom *deps_load_node(ccb_arena *a, const ccb_config *cfg,
    const char *cache, const ccb_maven_entry *e) {
  char *pom_path = NULL;
  char *seen[DEPS_PARENT_MAX + 2];
  size_t seen_count = 0;
  if (cache == NULL) {
    return NULL;
  }
  pom_path = deps_pom_path_for_entry(a, e->path);
  if (pom_path == NULL) {
    return NULL;
  }
  seen[seen_count++] = deps_format(a, "%s:%s:%s", e->group, e->artifact,
    e->version);
  return deps_load_file(a, cfg, cache, pom_path, seen, &seen_count, 0);
}

// ---------- Resolved graph ----------

typedef struct {
  size_t target;
  char *requested; // version the parent asked for (NULL: unknown)
  deps_excl *excls;
  size_t excl_count;
  size_t excl_cap;
} deps_edge;

typedef struct {
  const ccb_maven_entry *entry;
  char *declared; // raw declared version from ccb.toml, NULL when transitive
  int direct;
  deps_pom *pom; // NULL when the POM could not be loaded
  deps_edge *edges;
  size_t edge_count;
  size_t edge_cap;
  int edges_built;
} deps_node;

typedef struct {
  char *key; // group:artifact of the loser
  char *requested; // losing version
  char *requester; // group:artifact:version that asked for it
  char *winner; // resolved version
} deps_conflict;

typedef struct {
  ccb_arena *a;
  const ccb_config *cfg;
  const char *cache;
  const ccb_maven_result *res;
  deps_node *nodes;
  size_t node_count;
  deps_conflict *conflicts;
  size_t conflict_count;
  size_t conflict_cap;
} deps_ctx;

static long deps_find(const deps_ctx *ctx, const char *group,
    const char *artifact) {
  for (size_t i = 0; i < ctx->node_count; i++) {
    if (strcmp(ctx->nodes[i].entry->group, group) == 0 &&
        strcmp(ctx->nodes[i].entry->artifact, artifact) == 0) {
      return (long)i;
    }
  }
  return -1;
}

static deps_dep *deps_mgmt_find(deps_pom *pom, const char *group,
    const char *artifact) {
  for (size_t i = 0; i < pom->mgmt_count; i++) {
    if (pom->mgmt[i].group != NULL && pom->mgmt[i].artifact != NULL &&
        strcmp(pom->mgmt[i].group, group) == 0 &&
        strcmp(pom->mgmt[i].artifact, artifact) == 0) {
      return &pom->mgmt[i];
    }
  }
  return NULL;
}

static void deps_edge_excl(ccb_arena *a, deps_edge *edge, const char *group,
    const char *artifact) {
  if (group == NULL || artifact == NULL) {
    return;
  }
  DEPS_GROW(a, edge->excls, edge->excl_count, edge->excl_cap, deps_excl);
  edge->excls[edge->excl_count].group = ccb_arena_strdup(a, group);
  edge->excls[edge->excl_count].artifact = ccb_arena_strdup(a, artifact);
  edge->excl_count++;
}

// Effective children of one node, from its merged POM: compile/runtime
// scope, non-optional, present in the resolved set. The requested
// version comes from the dependency, else dependencyManagement, after
// property substitution; NULL when it cannot be determined.
static void deps_build_edges(deps_ctx *ctx, size_t idx) {
  deps_node *n = &ctx->nodes[idx];
  ccb_arena *a = ctx->a;
  deps_pom *pom = NULL;
  if (n->edges_built || n->pom == NULL) {
    return;
  }
  n->edges_built = 1;
  pom = n->pom;
  for (size_t i = 0; i < pom->deps_count; i++) {
    deps_dep *dep = &pom->deps[i];
    deps_dep *mgmt = NULL;
    int bad = 0;
    char *version = NULL;
    const char *scope = NULL;
    const char *optional = NULL;
    long target = -1;
    deps_edge *edge = NULL;
    if (dep->group == NULL || dep->artifact == NULL) {
      continue;
    }
    mgmt = deps_mgmt_find(pom, dep->group, dep->artifact);
    if (dep->version != NULL) {
      version = deps_subst(a, pom, dep->version, &bad);
    }
    if (version == NULL && !bad && mgmt != NULL && mgmt->version != NULL) {
      version = deps_subst(a, pom, mgmt->version, &bad);
    }
    if (bad) {
      version = NULL;
    }
    scope = dep->scope;
    if (scope == NULL && mgmt != NULL) {
      scope = mgmt->scope;
    }
    if (scope != NULL && strcmp(scope, "compile") != 0 &&
        strcmp(scope, "runtime") != 0) {
      continue;
    }
    optional = dep->optional;
    if (optional == NULL && mgmt != NULL) {
      optional = mgmt->optional;
    }
    if (optional != NULL && strcmp(optional, "true") == 0) {
      continue;
    }
    target = deps_find(ctx, dep->group, dep->artifact);
    if (target < 0) {
      continue;
    }
    DEPS_GROW(a, n->edges, n->edge_count, n->edge_cap, deps_edge);
    edge = &n->edges[n->edge_count++];
    memset(edge, 0, sizeof *edge);
    edge->target = (size_t)target;
    edge->requested = version;
    for (size_t j = 0; j < dep->excl_count; j++) {
      deps_edge_excl(a, edge, dep->excls[j].group, dep->excls[j].artifact);
    }
    if (mgmt != NULL) {
      for (size_t j = 0; j < mgmt->excl_count; j++) {
        deps_edge_excl(a, edge, mgmt->excls[j].group, mgmt->excls[j].artifact);
      }
    }
  }
}

// ---------- Walk helpers ----------

// Exclusions inherited down the path that reached a node: a linked
// list, so extending it for a child costs one arena node, no copies.
typedef struct deps_inh {
  char *group;
  char *artifact;
  const struct deps_inh *next;
} deps_inh;

static int deps_excluded(const deps_inh *inh, const char *group,
    const char *artifact) {
  for (const deps_inh *p = inh; p != NULL; p = p->next) {
    if (strcmp(p->group, group) == 0 && strcmp(p->artifact, artifact) == 0) {
      return 1;
    }
  }
  return 0;
}

static const deps_inh *deps_inh_extend(ccb_arena *a, const deps_inh *inh,
    deps_excl *excls, size_t count) {
  const deps_inh *head = inh;
  for (size_t i = 0; i < count; i++) {
    deps_inh *node = ccb_arena_alloc(a, sizeof *node);
    node->group = excls[i].group;
    node->artifact = excls[i].artifact;
    node->next = head;
    head = node;
  }
  return head;
}

static int deps_in_path(const size_t *path, size_t len, size_t idx) {
  for (size_t i = 0; i < len; i++) {
    if (path[i] == idx) {
      return 1;
    }
  }
  return 0;
}

// star: subtree already printed at its first occurrence (Gradle's
// (*) marker), appended after the note.
static void deps_print_line(FILE *out, const ccb_maven_entry *e, int depth,
    const char *note, int star) {
  for (int i = 0; i < depth; i++) {
    fputs("  ", out);
  }
  fprintf(out, "%s:%s:%s", e->group, e->artifact, e->version);
  if (note != NULL) {
    fprintf(out, " (%s)", note);
  }
  if (star) {
    fputs(" (*)", out);
  }
  fputc('\n', out);
}

static void deps_add_conflict(deps_ctx *ctx, const ccb_maven_entry *child,
    const char *requested, const ccb_maven_entry *requester) {
  char *key = deps_format(ctx->a, "%s:%s", child->group, child->artifact);
  char *req_by = deps_format(ctx->a, "%s:%s:%s", requester->group,
    requester->artifact, requester->version);
  deps_conflict *c = NULL;
  for (size_t i = 0; i < ctx->conflict_count; i++) {
    c = &ctx->conflicts[i];
    if (strcmp(c->key, key) == 0 && strcmp(c->requested, requested) == 0 &&
        strcmp(c->requester, req_by) == 0) {
      return;
    }
  }
  DEPS_GROW(ctx->a, ctx->conflicts, ctx->conflict_count, ctx->conflict_cap,
    deps_conflict);
  c = &ctx->conflicts[ctx->conflict_count++];
  c->key = key;
  c->requested = ccb_arena_strdup(ctx->a, requested);
  c->requester = req_by;
  c->winner = ccb_arena_strdup(ctx->a, child->version);
}

typedef struct {
  deps_ctx *ctx;
  FILE *out;
  size_t path[DEPS_DEPTH_MAX + 1];
  size_t path_len;
  // Nodes whose subtree is already printed (first occurrence wins;
  // later occurrences print as (*) instead of re-expanding). Nodes
  // printed at all (expanded, (*), or cycle), for the unreached check.
  unsigned char *expanded;
  unsigned char *seen;
} deps_walk;

// A version spec (range, LATEST, RELEASE, -SNAPSHOT) is not an exact
// version: its pick cannot be determined from the cached POM alone,
// so a spec that differs from the winner is never reported as a
// nearest-wins loss (a range that resolves to the winner is not a
// loss at all, e.g. [1.13.0] resolving to 1.13.0).
static int deps_is_version_spec(const char *v) {
  size_t n = strlen(v);
  if (strchr(v, '[') != NULL || strchr(v, '(') != NULL ||
      strchr(v, ']') != NULL || strchr(v, ')') != NULL ||
      strchr(v, ',') != NULL) {
    return 1;
  }
  if (strcmp(v, "LATEST") == 0 || strcmp(v, "RELEASE") == 0) {
    return 1;
  }
  return n > 9 && strcmp(v + n - 9, "-SNAPSHOT") == 0;
}

static void deps_print_rec(deps_walk *w, size_t idx, int depth,
    const deps_inh *inh, const char *note) {
  deps_ctx *ctx = w->ctx;
  deps_node *node = &ctx->nodes[idx];
  deps_print_line(w->out, node->entry, depth, note, 0);
  w->expanded[idx] = 1;
  w->seen[idx] = 1;
  if (depth >= DEPS_DEPTH_MAX) {
    return;
  }
  deps_build_edges(ctx, idx);
  if (w->path_len >= DEPS_DEPTH_MAX) {
    return;
  }
  w->path[w->path_len++] = idx;
  for (size_t i = 0; i < node->edge_count; i++) {
    deps_edge *edge = &node->edges[i];
    deps_node *child = &ctx->nodes[edge->target];
    char *note2 = NULL;
    const deps_inh *inh2 = NULL;
    if (deps_excluded(inh, child->entry->group, child->entry->artifact)) {
      continue;
    }
    if (edge->requested != NULL &&
        !deps_is_version_spec(edge->requested) &&
        strcmp(edge->requested, child->entry->version) != 0) {
      deps_add_conflict(ctx, child->entry, edge->requested, node->entry);
      note2 = deps_format(ctx->a, "nearest wins: %s:%s:%s wanted %s",
        node->entry->group, node->entry->artifact, node->entry->version,
        edge->requested);
    }
    if (deps_in_path(w->path, w->path_len, edge->target)) {
      deps_print_line(w->out, child->entry, depth + 1, "cycle", 0);
      w->seen[edge->target] = 1;
      continue;
    }
    if (w->expanded[edge->target]) {
      deps_print_line(w->out, child->entry, depth + 1, NULL, 1);
      w->seen[edge->target] = 1;
      continue;
    }
    inh2 = deps_inh_extend(ctx->a, inh, edge->excls, edge->excl_count);
    deps_print_rec(w, edge->target, depth + 1, inh2, note2);
  }
  w->path_len--;
}

// Unique jar/aar artifacts reachable from idx (excluding idx itself),
// following edges with path-inherited exclusions. The count is what
// the tree walk shows for that subtree.
static size_t deps_closure_rec(deps_ctx *ctx, size_t idx,
    const deps_inh *inh, unsigned char *seen, int depth) {
  deps_node *node = &ctx->nodes[idx];
  const char *pack = node->entry->packaging;
  size_t count = 0;
  if (seen[idx]) {
    return 0;
  }
  seen[idx] = 1;
  if (strcmp(pack, "jar") == 0 || strcmp(pack, "aar") == 0) {
    count = 1;
  }
  if (depth >= DEPS_DEPTH_MAX) {
    return count;
  }
  deps_build_edges(ctx, idx);
  for (size_t i = 0; i < node->edge_count; i++) {
    deps_edge *edge = &node->edges[i];
    deps_node *child = &ctx->nodes[edge->target];
    const deps_inh *inh2 = NULL;
    if (seen[edge->target]) {
      continue;
    }
    if (deps_excluded(inh, child->entry->group, child->entry->artifact)) {
      continue;
    }
    inh2 = deps_inh_extend(ctx->a, inh, edge->excls, edge->excl_count);
    count += deps_closure_rec(ctx, edge->target, inh2, seen, depth + 1);
  }
  return count;
}

static size_t deps_transitive_count(deps_ctx *ctx, size_t idx) {
  unsigned char *seen = ccb_arena_alloc(ctx->a, ctx->node_count);
  size_t total = 0;
  const char *pack = NULL;
  memset(seen, 0, ctx->node_count);
  total = deps_closure_rec(ctx, idx, NULL, seen, 0);
  pack = ctx->nodes[idx].entry->packaging;
  if (strcmp(pack, "jar") == 0 || strcmp(pack, "aar") == 0) {
    total -= 1;
  }
  return total;
}

static void deps_run_tree(deps_ctx *ctx, FILE *out) {
  size_t direct = 0;
  deps_walk w;
  size_t best = 0;
  size_t best_n = 0;
  size_t unreached = 0;
  memset(&w, 0, sizeof w);
  w.ctx = ctx;
  w.out = out;
  w.expanded = ccb_arena_alloc(ctx->a, ctx->node_count == 0 ? 1 : ctx->node_count);
  w.seen = ccb_arena_alloc(ctx->a, ctx->node_count == 0 ? 1 : ctx->node_count);
  memset(w.expanded, 0, ctx->node_count);
  memset(w.seen, 0, ctx->node_count);
  for (size_t i = 0; i < ctx->node_count; i++) {
    if (ctx->nodes[i].direct) {
      direct++;
    }
  }
  fprintf(out, "dependencies (%zu artifact%s, %zu direct):\n",
    ctx->node_count, ctx->node_count == 1 ? "" : "s", direct);
  for (size_t i = 0; i < ctx->node_count; i++) {
    deps_node *n = NULL;
    char *note = NULL;
    if (!ctx->nodes[i].direct) {
      continue;
    }
    n = &ctx->nodes[i];
    if (n->declared != NULL && strcmp(n->declared, n->entry->version) != 0) {
      note = deps_format(ctx->a, "declared, version spec %s resolved to %s",
        n->declared, n->entry->version);
    } else {
      note = ccb_arena_strdup(ctx->a, "declared");
    }
    w.path_len = 0;
    if (w.expanded[i]) {
      deps_print_line(out, n->entry, 0, note, 1);
      w.seen[i] = 1;
      continue;
    }
    deps_print_rec(&w, i, 0, NULL, note);
  }
  for (size_t i = 0; i < ctx->node_count; i++) {
    if (!w.seen[i]) {
      unreached++;
    }
  }
  if (unreached > 0) {
    fprintf(stderr,
      "warning: %zu resolved artifact%s not shown in the tree "
      "(edge data missing from its POM)\n",
      unreached, unreached == 1 ? "" : "s");
    for (size_t i = 0; i < ctx->node_count; i++) {
      if (!w.seen[i]) {
        fprintf(stderr, "  not shown: %s:%s:%s\n",
          ctx->nodes[i].entry->group, ctx->nodes[i].entry->artifact,
          ctx->nodes[i].entry->version);
      }
    }
  }
  fprintf(out, "\nconflicts (%zu):\n", ctx->conflict_count);
  if (ctx->conflict_count == 0) {
    fputs("  none\n", out);
  }
  for (size_t i = 0; i < ctx->conflict_count; i++) {
    deps_conflict *c = &ctx->conflicts[i];
    fprintf(out, "  %s: %s requested by %s, resolved %s (nearest wins)\n",
      c->key, c->requested, c->requester, c->winner);
  }
  for (size_t i = 0; i < ctx->node_count; i++) {
    size_t n = deps_transitive_count(ctx, i);
    if (n > best_n) {
      best_n = n;
      best = i;
    }
  }
  if (best_n > 0) {
    deps_node *n = &ctx->nodes[best];
    fprintf(out, "\nheaviest: %s:%s:%s pulls in %zu transitive artifact%s\n",
      n->entry->group, n->entry->artifact, n->entry->version, best_n,
      best_n == 1 ? "" : "s");
  }
}

// ---------- --why ----------

// Split "group:artifact" or "group:artifact:version"; 0 when malformed.
static int deps_split_coord(ccb_arena *a, const char *s, char **group,
    char **artifact, char **version) {
  const char *c1 = strchr(s, ':');
  const char *c2 = NULL;
  if (c1 == NULL) {
    return 0;
  }
  c2 = strchr(c1 + 1, ':');
  if (c2 != NULL && strchr(c2 + 1, ':') != NULL) {
    return 0;
  }
  *group = ccb_arena_strndup(a, s, (size_t)(c1 - s));
  if (c2 == NULL) {
    *artifact = ccb_arena_strdup(a, c1 + 1);
    *version = NULL;
  } else {
    *artifact = ccb_arena_strndup(a, c1 + 1, (size_t)(c2 - (c1 + 1)));
    *version = ccb_arena_strdup(a, c2 + 1);
  }
  if ((*group)[0] == '\0' || (*artifact)[0] == '\0') {
    return 0;
  }
  if (c2 != NULL && (*version)[0] == '\0') {
    return 0;
  }
  return 1;
}

typedef struct {
  deps_ctx *ctx;
  size_t path[DEPS_DEPTH_MAX + 1];
  size_t path_len;
  size_t found[DEPS_DEPTH_MAX + 1];
  size_t found_len;
  int found_flag;
} deps_why_walk;

// Depth-first search mirroring the tree walk (same edge filtering, so
// the chain matches what the tree shows). 1 when the target is found.
static int deps_why_rec(deps_why_walk *w, size_t idx, size_t target,
    const deps_inh *inh, int depth) {
  deps_ctx *ctx = w->ctx;
  deps_node *node = NULL;
  if (idx == target) {
    for (size_t i = 0; i < w->path_len; i++) {
      w->found[i] = w->path[i];
    }
    w->found[w->path_len] = idx;
    w->found_len = w->path_len + 1;
    w->found_flag = 1;
    return 1;
  }
  if (depth >= DEPS_DEPTH_MAX || w->path_len >= DEPS_DEPTH_MAX) {
    return 0;
  }
  node = &ctx->nodes[idx];
  deps_build_edges(ctx, idx);
  w->path[w->path_len++] = idx;
  for (size_t i = 0; i < node->edge_count; i++) {
    deps_edge *edge = &node->edges[i];
    deps_node *child = &ctx->nodes[edge->target];
    const deps_inh *inh2 = NULL;
    if (deps_excluded(inh, child->entry->group, child->entry->artifact)) {
      continue;
    }
    if (deps_in_path(w->path, w->path_len, edge->target)) {
      continue;
    }
    inh2 = deps_inh_extend(ctx->a, inh, edge->excls, edge->excl_count);
    if (deps_why_rec(w, edge->target, target, inh2, depth + 1)) {
      return 1;
    }
  }
  w->path_len--;
  return 0;
}

static ccb_status deps_run_why(deps_ctx *ctx, FILE *out, const char *why) {
  char *group = NULL;
  char *artifact = NULL;
  char *version = NULL;
  long target = -1;
  deps_node *tnode = NULL;
  deps_why_walk w;
  if (!deps_split_coord(ctx->a, why, &group, &artifact, &version)) {
    fprintf(stderr, "error: malformed coordinate '%s' (want group:artifact[:version])\n",
      why);
    return CCB_ERR_USAGE;
  }
  target = deps_find(ctx, group, artifact);
  if (target < 0) {
    fprintf(stderr, "error: no such dependency: %s\n", why);
    return CCB_ERR_USAGE;
  }
  tnode = &ctx->nodes[target];
  if (version != NULL && strcmp(version, tnode->entry->version) != 0) {
    fprintf(out, "note: %s was not selected; resolved version is %s\n", why,
      tnode->entry->version);
  }
  if (tnode->direct) {
    fprintf(out, "%s:%s:%s is declared directly in ccb.toml.\n",
      tnode->entry->group, tnode->entry->artifact, tnode->entry->version);
    return CCB_OK;
  }
  memset(&w, 0, sizeof w);
  w.ctx = ctx;
  for (size_t i = 0; i < ctx->node_count; i++) {
    if (!ctx->nodes[i].direct) {
      continue;
    }
    w.path_len = 0;
    w.found_flag = 0;
    if (deps_why_rec(&w, i, (size_t)target, NULL, 0)) {
      break;
    }
  }
  if (!w.found_flag) {
    fprintf(stderr, "error: no chain brings in %s\n", why);
    return CCB_ERR_USAGE;
  }
  fprintf(out, "%s:%s:%s is brought in by:\n", tnode->entry->group,
    tnode->entry->artifact, tnode->entry->version);
  for (size_t i = 0; i < w.found_len; i++) {
    char *note = NULL;
    if (i == 0) {
      note = ccb_arena_strdup(ctx->a, "declared");
    } else if (i == w.found_len - 1 && w.found_len >= 2) {
      // The chain's last edge may itself be a losing one (a deeper
      // path found first): say which version it wanted.
      size_t parent = w.found[w.found_len - 2];
      deps_build_edges(ctx, parent);
      for (size_t j = 0; j < ctx->nodes[parent].edge_count; j++) {
        deps_edge *edge = &ctx->nodes[parent].edges[j];
        deps_node *pnode = &ctx->nodes[parent];
        if (edge->target == (size_t)target && edge->requested != NULL &&
            !deps_is_version_spec(edge->requested) &&
            strcmp(edge->requested, tnode->entry->version) != 0) {
          note = deps_format(ctx->a, "nearest wins: %s:%s:%s wanted %s",
            pnode->entry->group, pnode->entry->artifact,
            pnode->entry->version, edge->requested);
        }
      }
    }
    deps_print_line(out, ctx->nodes[w.found[i]].entry, (int)i, note, 0);
  }
  return CCB_OK;
}

// ---------- Entry point ----------

ccb_status ccb_deps_run(const ccb_config *cfg, const char *why, FILE *out,
    ccb_diag_list *diags) {
  CCB_AUTO_ARENA ccb_arena *a = ccb_arena_create();
  ccb_maven_result res;
  ccb_status rc = CCB_OK;
  deps_ctx ctx;
  char *cache_raw = NULL;
  char *cache = NULL;
  if (cfg->maven_count == 0) {
    fputs("no Maven dependencies declared\n", out);
    return CCB_OK;
  }
  memset(&res, 0, sizeof res);
  rc = ccb_maven_resolve(cfg, 0, 0, 1, &res, diags);
  if (rc != CCB_OK) {
    return rc;
  }
  memset(&ctx, 0, sizeof ctx);
  ctx.a = a;
  ctx.cfg = cfg;
  ctx.res = &res;
  cache_raw = ccb_maven_cache_dir();
  cache = cache_raw == NULL ? NULL : ccb_arena_strdup(a, cache_raw);
  free(cache_raw);
  ctx.cache = cache;
  ctx.node_count = res.entries_count;
  ctx.nodes = ccb_arena_alloc(a,
    (ctx.node_count == 0 ? 1 : ctx.node_count) * sizeof(deps_node));
  memset(ctx.nodes, 0, ctx.node_count * sizeof(deps_node));
  for (size_t i = 0; i < res.entries_count; i++) {
    ctx.nodes[i].entry = &res.entries[i];
  }
  for (size_t j = 0; j < cfg->maven_count; j++) {
    char *group = NULL;
    char *artifact = NULL;
    char *version = NULL;
    long idx = -1;
    if (!deps_split_coord(a, cfg->maven[j], &group, &artifact, &version)) {
      continue;
    }
    idx = deps_find(&ctx, group, artifact);
    if (idx < 0) {
      continue;
    }
    ctx.nodes[idx].direct = 1;
    ctx.nodes[idx].declared = version;
  }
  for (size_t i = 0; i < ctx.node_count; i++) {
    ctx.nodes[i].pom = deps_load_node(a, cfg, cache, &res.entries[i]);
  }
  if (why != NULL) {
    rc = deps_run_why(&ctx, out, why);
  } else {
    deps_run_tree(&ctx, out);
    rc = CCB_OK;
  }
  ccb_maven_result_free(&res);
  return rc;
}
