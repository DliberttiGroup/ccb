// ccb_cache implementation: JSON manifest load/save.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_hash.h"
#include "ccb_json.h"
#include "ccb_fs.h"
#include "ccb_cache.h"

static void strmap_set(ccb_strmap *m, const char *key, const char *val) {
  for (size_t i = 0; i < m->count; i++) {
    if (strcmp(m->keys[i], key) == 0) {
      free(m->vals[i]);
      m->vals[i] = ccb_xstrdup(val);
      return;
    }
  }
  if (m->count == m->cap) {
    size_t ncap = m->cap == 0 ? 16 : m->cap * 2;
    m->keys = ccb_xrealloc(m->keys, ncap * sizeof(*m->keys));
    m->vals = ccb_xrealloc(m->vals, ncap * sizeof(*m->vals));
    m->cap = ncap;
  }
  m->keys[m->count] = ccb_xstrdup(key);
  m->vals[m->count] = ccb_xstrdup(val);
  m->count++;
}

static const char *strmap_get(const ccb_strmap *m, const char *key) {
  for (size_t i = 0; i < m->count; i++) {
    if (strcmp(m->keys[i], key) == 0) {
      return m->vals[i];
    }
  }
  return NULL;
}

static void strmap_free(ccb_strmap *m) {
  ccb_free_str_array(m->keys, m->count);
  ccb_free_str_array(m->vals, m->count);
  memset(m, 0, sizeof(*m));
}

static void load_map(const ccb_json_value *obj, ccb_strmap *m) {
  if (obj == NULL || obj->type != CCB_JSON_OBJ) {
    return;
  }
  for (size_t i = 0; i < obj->kcount; i++) {
    if (obj->vals[i]->type == CCB_JSON_STR) {
      strmap_set(m, obj->keys[i], obj->vals[i]->str);
    }
  }
}

ccb_status ccb_cache_load(const char *path, ccb_cache **out) {
  ccb_cache *c = ccb_xcalloc(1, sizeof(*c));
  *out = c;
  char *text = NULL;
  size_t len = 0;
  if (ccb_read_file(path, &text, &len) != CCB_OK) {
    return CCB_OK;
  }
  char *err = NULL;
  ccb_json_value *root = ccb_json_parse(ccb_slice_from(text), &err);
  free(text);
  if (root == NULL) {
    free(err);
    return CCB_OK;
  }
  if (root->type != CCB_JSON_OBJ) {
    ccb_json_free(root);
    return CCB_OK;
  }
  const ccb_json_value *ver = ccb_json_obj_get(root, "version");
  if (ver == NULL || ver->type != CCB_JSON_NUM || ver->num != 1) {
    ccb_json_free(root);
    return CCB_OK;
  }
  const ccb_json_value *tools = ccb_json_obj_get(root, "tools");
  if (tools != NULL && tools->type == CCB_JSON_STR) {
    c->tool_fingerprint = ccb_xstrdup(tools->str);
  }
  load_map(ccb_json_obj_get(root, "steps"), &c->steps);
  load_map(ccb_json_obj_get(root, "files"), &c->files);
  ccb_json_free(root);
  return CCB_OK;
}

// One cache entry borrowed from the map, for canonical sorting on save.
typedef struct {
  const char *key;
  const char *val;
} ccb_cache_pair;

static int ccb_cache_pair_cmp(const void *a, const void *b) {
  const ccb_cache_pair *x = a;
  const ccb_cache_pair *y = b;
  return strcmp(x->key, y->key);
}

// Writes one map as a JSON object, entries sorted by key. Canonical
// order makes the file byte-identical for equivalent caches no matter
// the order steps were recorded in (module deltas merge at the join
// in topological order, so recording order is deterministic, but the
// sort is what guarantees it). Load is a map lookup, so order never
// affects behavior.
static void write_map(ccb_str *s, const char *name, const ccb_strmap *m) {
  ccb_cache_pair *pairs = NULL;
  if (m->count > 0) {
    pairs = ccb_xmalloc(m->count * sizeof(*pairs));
    for (size_t i = 0; i < m->count; i++) {
      pairs[i].key = m->keys[i];
      pairs[i].val = m->vals[i];
    }
    qsort(pairs, m->count, sizeof(*pairs), ccb_cache_pair_cmp);
  }
  ccb_str_append(s, ",\n  \"");
  ccb_str_append(s, name);
  ccb_str_append(s, "\": {");
  for (size_t i = 0; i < m->count; i++) {
    if (i > 0) {
      ccb_str_append(s, ",");
    }
    ccb_str_append(s, "\n    ");
    ccb_json_escape(s, pairs[i].key);
    ccb_str_append(s, ": ");
    ccb_json_escape(s, pairs[i].val);
  }
  if (m->count > 0) {
    ccb_str_append(s, "\n  ");
  }
  ccb_str_append(s, "}");
  free(pairs);
}

ccb_status ccb_cache_save(const ccb_cache *cache, const char *path) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "{\n  \"version\": 1");
  ccb_str_append(&s, ",\n  \"tools\": ");
  if (cache->tool_fingerprint != NULL) {
    ccb_json_escape(&s, cache->tool_fingerprint);
  } else {
    ccb_str_append(&s, "null");
  }
  write_map(&s, "steps", &cache->steps);
  write_map(&s, "files", &cache->files);
  ccb_str_append(&s, "\n}\n");
  // Atomic publish: an interrupted save leaves the previous cache
  // intact instead of a torn ccb-cache.json. A corrupt cache still
  // loads as empty (see ccb_cache_load), so the worst case of any
  // save failure is rebuilding everything, never a wrong build.
  ccb_status rc = ccb_write_file_atomic(path, s.buf, s.len);
  ccb_str_free(&s);
  return rc;
}

void ccb_cache_free(ccb_cache *cache) {
  if (cache == NULL) {
    return;
  }
  free(cache->tool_fingerprint);
  strmap_free(&cache->steps);
  strmap_free(&cache->files);
  free(cache);
}

const char *ccb_cache_step_fp(const ccb_cache *c, const char *step) {
  return strmap_get(&c->steps, step);
}

void ccb_cache_set_step(ccb_cache *c, const char *step, const char *fp) {
  strmap_set(&c->steps, step, fp);
}

const char *ccb_cache_file_hash(const ccb_cache *c, const char *relpath) {
  return strmap_get(&c->files, relpath);
}

void ccb_cache_set_file(ccb_cache *c, const char *relpath, const char *hash) {
  strmap_set(&c->files, relpath, hash);
}

void ccb_cache_delta_init(ccb_cache_delta *d) {
  memset(d, 0, sizeof(*d));
}

void ccb_cache_delta_free(ccb_cache_delta *d) {
  if (d == NULL) {
    return;
  }
  strmap_free(&d->steps);
  strmap_free(&d->files);
}

void ccb_cache_delta_set_step(ccb_cache_delta *d, const char *step,
    const char *fp) {
  strmap_set(&d->steps, step, fp);
}

void ccb_cache_delta_set_file(ccb_cache_delta *d, const char *relpath,
    const char *hash) {
  strmap_set(&d->files, relpath, hash);
}

void ccb_cache_delta_merge(ccb_cache *c, const ccb_cache_delta *d) {
  for (size_t i = 0; i < d->steps.count; i++) {
    ccb_cache_set_step(c, d->steps.keys[i], d->steps.vals[i]);
  }
  for (size_t i = 0; i < d->files.count; i++) {
    ccb_cache_set_file(c, d->files.keys[i], d->files.vals[i]);
  }
}

char *ccb_cache_hash_file(const char *path) {
  char hex[65];
  if (ccb_sha256_file(path, hex) != CCB_OK) {
    return NULL;
  }
  return ccb_xstrdup(hex);
}

char *ccb_cache_fingerprint(const char **keys, const char **values, size_t count) {
  ccb_sha256 ctx;
  ccb_sha256_init(&ctx);
  for (size_t i = 0; i < count; i++) {
    ccb_sha256_update(&ctx, keys[i], strlen(keys[i]));
    ccb_sha256_update(&ctx, "=", 1);
    ccb_sha256_update(&ctx, values[i], strlen(values[i]));
    ccb_sha256_update(&ctx, "\n", 1);
  }
  unsigned char digest[32];
  ccb_sha256_final(&ctx, digest);
  char *hex = ccb_xmalloc(65);
  ccb_sha256_to_hex(digest, hex);
  return hex;
}
