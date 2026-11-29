// ccb_resns: cross-module resource namespacing (see ccb_resns.h).
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_resns.h"

static void resns_push_entry(ccb_res_entry **arr, size_t *n, size_t *cap,
    const char *type, const char *name) {
  for (size_t i = 0; i < *n; i++) {
    if (strcmp((*arr)[i].type, type) == 0 &&
        strcmp((*arr)[i].name, name) == 0) {
      return;
    }
  }
  if (*n == *cap) {
    *arr = ccb_xgrow(*arr, cap, sizeof(**arr), 16);
  }
  (*arr)[*n].type = ccb_xstrdup(type);
  (*arr)[*n].name = ccb_xstrdup(name);
  (*n)++;
}

void ccb_resns_entries_free(ccb_res_entry *e, size_t n) {
  if (e == NULL) {
    return;
  }
  for (size_t i = 0; i < n; i++) {
    free(e[i].type);
    free(e[i].name);
  }
  free(e);
}

void ccb_resns_collisions_free(ccb_res_collision *c, size_t n) {
  if (c == NULL) {
    return;
  }
  for (size_t i = 0; i < n; i++) {
    free(c[i].type);
    free(c[i].name);
    free(c[i].winner);
    ccb_free_str_array(c[i].losers, c[i].nlosers);
  }
  free(c);
}

// Skip blanks (space/tab) from j up to end.
static size_t resns_skip_blanks(const char *text, size_t j, size_t end) {
  while (j < end && (text[j] == ' ' || text[j] == '\t')) {
    j++;
  }
  return j;
}

// Read a quoted value starting at the quote at text[*j]; returns the
// malloc'd value (up to the closing quote, or end when unterminated).
static char *resns_quoted_value(const char *text, size_t end, size_t *j) {
  char q = text[*j];
  (*j)++;
  size_t start = *j;
  while (*j < end && text[*j] != q) {
    (*j)++;
  }
  return ccb_xstrndup(text + start, *j - start);
}

// A values XML name attribute: `name="..."` or `name='...'` inside the
// tag text (up to end, exclusive). Returns a malloc'd value or NULL.
static char *resns_tag_name(const char *text, size_t end) {
  size_t i = 0;
  while (i + 5 < end) {
    if (strncmp(text + i, "name", 4) != 0 ||
        (text[i + 4] != '=' && text[i + 4] != ' ' && text[i + 4] != '\t')) {
      i++;
      continue;
    }
    size_t j = resns_skip_blanks(text, i + 4, end);
    if (j >= end || text[j] != '=') {
      return NULL;
    }
    j = resns_skip_blanks(text, j + 1, end);
    if (j >= end || (text[j] != '"' && text[j] != '\'')) {
      return NULL;
    }
    return resns_quoted_value(text, end, &j);
  }
  return NULL;
}

// Index just past a comment starting at text[i] ("<!--").
static size_t resns_skip_comment(const char *text, size_t len, size_t i) {
  const char *end = strstr(text + i + 4, "-->");
  return end == NULL ? len : (size_t)(end - text) + 3;
}

// Index just past the next '>' at or after text[i + 2] (processing
// instructions, declarations, and closing tags).
static size_t resns_skip_to_gt(const char *text, size_t len, size_t i) {
  const char *end = strchr(text + i + 2, '>');
  return end == NULL ? len : (size_t)(end - text) + 1;
}

// Index just past the tag name starting at text[j].
static size_t resns_tag_name_end(const char *text, size_t len, size_t j) {
  while (j < len && text[j] != '>' && text[j] != ' ' &&
      text[j] != '\t' && text[j] != '\n' && text[j] != '\r' &&
      text[j] != '/') {
    j++;
  }
  return j;
}

// Scan one values XML file for depth-1 elements with a name attribute.
// Depth is tracked textually: comments, processing instructions, and
// declarations never change it; a self-closing tag opens and closes at
// once. Only elements opened at depth 1 are recorded.
static void resns_scan_values(const char *text, ccb_res_entry **out,
    size_t *n, size_t *cap) {
  size_t len = strlen(text);
  size_t depth = 0;
  size_t i = 0;
  while (i < len) {
    if (text[i] != '<') {
      i++;
      continue;
    }
    if (i + 3 < len && strncmp(text + i, "<!--", 4) == 0) {
      i = resns_skip_comment(text, len, i);
      continue;
    }
    if (i + 1 < len && (text[i + 1] == '?' || text[i + 1] == '!')) {
      i = resns_skip_to_gt(text, len, i);
      continue;
    }
    if (i + 1 < len && text[i + 1] == '/') {
      i = resns_skip_to_gt(text, len, i);
      if (depth > 0) {
        depth--;
      }
      continue;
    }
    size_t j = resns_tag_name_end(text, len, i + 1);
    if (j == i + 1) {
      i++;
      continue;
    }
    const char *end = strchr(text + j, '>');
    if (end == NULL) {
      return;
    }
    size_t tag_end = (size_t)(end - text);
    int self_close = tag_end > j && text[tag_end - 1] == '/';
    if (depth == 1) {
      char *tag = ccb_xstrndup(text + i + 1, j - (i + 1));
      char *name = resns_tag_name(text + j, tag_end - j);
      if (name != NULL) {
        resns_push_entry(out, n, cap, tag, name);
        free(name);
      }
      free(tag);
    }
    if (!self_close) {
      depth++;
    }
    i = tag_end + 1;
  }
}

static int resns_is_values_dir(const char *dir) {
  if (strncmp(dir, "values", 6) != 0) {
    return 0;
  }
  return dir[6] == '\0' || dir[6] == '-';
}

// Scan one file under dir: a values dir gets the XML scan, any other
// dir contributes one (type, name) entry from the file name.
static ccb_status resns_scan_one(const char *dir, const char *path,
    ccb_res_entry **out, size_t *n, size_t *cap) {
  size_t dlen = strlen(dir);
  const char *rel = path + dlen + 1;
  const char *slash = strchr(rel, '/');
  if (slash == NULL) {
    return CCB_OK;
  }
  char *type_dir = ccb_xstrndup(rel, (size_t)(slash - rel));
  ccb_status rc = CCB_OK;
  if (resns_is_values_dir(type_dir)) {
    char *text = NULL;
    size_t tlen = 0;
    if (ccb_read_file(path, &text, &tlen) != CCB_OK) {
      rc = CCB_ERR_IO;
    } else {
      resns_scan_values(text, out, n, cap);
      free(text);
    }
  } else {
    char *dash = strchr(type_dir, '-');
    if (dash != NULL) {
      *dash = '\0';
    }
    const char *base = slash + 1;
    const char *dot = strrchr(base, '.');
    size_t nlen = dot == NULL ? strlen(base) : (size_t)(dot - base);
    char *name = ccb_xstrndup(base, nlen);
    resns_push_entry(out, n, cap, type_dir, name);
    free(name);
  }
  free(type_dir);
  return rc;
}

ccb_status ccb_resns_scan_dir(const char *dir, ccb_res_entry **out,
    size_t *n_out) {
  *out = NULL;
  *n_out = 0;
  if (dir == NULL || !ccb_path_is_dir(dir)) {
    return CCB_OK;
  }
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(dir, NULL, &files, &nfiles) != CCB_OK) {
    return CCB_ERR_IO;
  }
  ccb_res_entry *entries = NULL;
  size_t n = 0;
  size_t cap = 0;
  ccb_status rc = CCB_OK;
  for (size_t i = 0; i < nfiles; i++) {
    if (resns_scan_one(dir, files[i], &entries, &n, &cap) != CCB_OK) {
      rc = CCB_ERR_IO;
      break;
    }
  }
  ccb_free_str_array(files, nfiles);
  if (rc != CCB_OK) {
    ccb_resns_entries_free(entries, n);
    return rc;
  }
  *out = entries;
  *n_out = n;
  return CCB_OK;
}

// One seen entry: first source index + its collision record index.
typedef struct {
  char *type;
  char *name;
  size_t first;
  size_t coll;
} resns_seen;

// Index of the seen entry for (type, name), or nseen when new.
static size_t resns_find_seen(const resns_seen *seen, size_t nseen,
    const char *type, const char *name) {
  for (size_t k = 0; k < nseen; k++) {
    if (strcmp(seen[k].type, type) == 0 &&
        strcmp(seen[k].name, name) == 0) {
      return k;
    }
  }
  return nseen;
}

// Start a collision record for (type, name); returns its index.
static size_t resns_start_collision(ccb_res_collision **colls,
    size_t *ncolls, size_t *colls_cap, const char *type,
    const char *name, const char *winner) {
  if (*ncolls == *colls_cap) {
    *colls = ccb_xgrow(*colls, colls_cap, sizeof(**colls), 8);
  }
  ccb_res_collision *c = &(*colls)[*ncolls];
  c->type = ccb_xstrdup(type);
  c->name = ccb_xstrdup(name);
  c->winner = ccb_xstrdup(winner);
  c->losers = NULL;
  c->nlosers = 0;
  return (*ncolls)++;
}

// Record src_name as a loser once.
static void resns_add_loser(ccb_res_collision *c, const char *src_name) {
  for (size_t k = 0; k < c->nlosers; k++) {
    if (strcmp(c->losers[k], src_name) == 0) {
      return;
    }
  }
  c->losers = ccb_xrealloc(c->losers,
    (c->nlosers + 1) * sizeof(*c->losers));
  c->losers[c->nlosers++] = ccb_xstrdup(src_name);
}

ccb_status ccb_resns_collisions(char **src_names,
    ccb_res_entry **src_entries, size_t *src_counts, size_t nsrc,
    ccb_res_collision **out, size_t *n_out) {
  *out = NULL;
  *n_out = 0;
  resns_seen *seen = NULL;
  size_t nseen = 0;
  size_t seen_cap = 0;
  ccb_res_collision *colls = NULL;
  size_t ncolls = 0;
  size_t colls_cap = 0;
  for (size_t s = 0; s < nsrc; s++) {
    for (size_t e = 0; e < src_counts[s]; e++) {
      const char *type = src_entries[s][e].type;
      const char *name = src_entries[s][e].name;
      size_t found = resns_find_seen(seen, nseen, type, name);
      if (found == nseen) {
        if (nseen == seen_cap) {
          seen = ccb_xgrow(seen, &seen_cap, sizeof(*seen), 16);
        }
        seen[nseen].type = ccb_xstrdup(type);
        seen[nseen].name = ccb_xstrdup(name);
        seen[nseen].first = s;
        seen[nseen].coll = (size_t)-1;
        nseen++;
        continue;
      }
      if (seen[found].first == s) {
        continue;
      }
      if (seen[found].coll == (size_t)-1) {
        seen[found].coll = resns_start_collision(&colls, &ncolls,
          &colls_cap, type, name, src_names[seen[found].first]);
      }
      resns_add_loser(&colls[seen[found].coll], src_names[s]);
    }
  }
  for (size_t k = 0; k < nseen; k++) {
    free(seen[k].type);
    free(seen[k].name);
  }
  free(seen);
  *out = colls;
  *n_out = ncolls;
  return CCB_OK;
}
