// ccb_dexcheck: post-build dex check (change-dexcheck).
//
// Reads dex files directly (no external tool): the 112-byte header,
// string_ids (MUTF-8), type_ids, and class_defs. Every type the dex
// references (type_ids) is normalized first — array markers stripped,
// primitives dropped — and then compared against the defined classes
// (class_defs). Normalizing before comparing matters: a reference
// to [Lcom/example/Foo; only counts when Foo itself is undefined.
// Over a directory the defined and referenced sets merge across all
// dex files before comparing: d8 splits large apps over classes.dex,
// classes2.dex, ..., and a class referenced in one file but defined
// in another is present, not missing.
//
// A type that is only referenced from an annotation or a generic
// signature still counts: d8 keeps it in type_ids, and if the class
// is genuinely missing the runtime throws for it just the same.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_dexcheck.h"
#include "ccb_fs.h"
#include "ccb_str.h"

// Platform packages: --lib inputs, never in the dex, never a bug.
// Keep this list small and explicit. L-kotlin/ and L-androidx/ are
// deliberately NOT here: the stdlib and AAR classes are program
// inputs, so their absence is a real bug. Two exceptions:
// L-androidx/window/extensions/ and L-androidx/window/sidecar/ are
// OEM extension APIs the window library loads reflectively from the
// device (WindowExtensionsProvider / SidecarProvider); no Maven
// artifact provides them. L-org/xmlpull/ is in android.jar, the
// --lib input, like L-org/xml/.
static const char *ccb_dexcheck_allow[] = {
  "Ljava/", "Landroid/", "Ljavax/", "Ldalvik/", "Lsun/",
  "Lcom/android/", "Lorg/xml/", "Lorg/w3c/", "Lorg/xmlpull/",
  "Landroidx/window/extensions/", "Landroidx/window/sidecar/",
};

static int ccb_dexcheck_cmp(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

// Sort + dedup a string array in place. Returns the new count.
static size_t ccb_dexcheck_uniq(char **arr, size_t n) {
  if (n == 0) {
    return 0;
  }
  qsort(arr, n, sizeof(*arr), ccb_dexcheck_cmp);
  size_t out = 1;
  for (size_t i = 1; i < n; i++) {
    if (strcmp(arr[i], arr[out - 1]) != 0) {
      arr[out++] = arr[i];
    } else {
      free(arr[i]);
    }
  }
  return out;
}

static int ccb_dexcheck_allowed(const char *desc) {
  for (size_t i = 0; i < CCB_ARRAY_LEN(ccb_dexcheck_allow); i++) {
    size_t n = strlen(ccb_dexcheck_allow[i]);
    if (strncmp(desc, ccb_dexcheck_allow[i], n) == 0) {
      return 1;
    }
  }
  return 0;
}

// Normalize one type descriptor: strip leading '[' array markers;
// a lone primitive letter is not a class (return NULL). Anything
// else must be an L...; class descriptor, returned malloc'd.
// Returns NULL for primitives, or on a malformed descriptor
// (*bad set to 1).
static char *ccb_dexcheck_norm(const char *desc, int *bad) {
  while (*desc == '[') {
    desc++;
  }
  if (desc[0] != '\0' && desc[1] == '\0' &&
      strchr("VZBCSIJFD", desc[0]) != NULL) {
    return NULL;
  }
  if (desc[0] != 'L' || desc[strlen(desc) - 1] != ';') {
    *bad = 1;
    return NULL;
  }
  return ccb_xstrdup(desc);
}

// Descriptor -> dotted class name ("Lkotlin/jvm/internal/Intrinsics;"
// -> "kotlin.jvm.internal.Intrinsics"). Malloc'd.
static char *ccb_dexcheck_dotted(const char *desc) {
  size_t n = strlen(desc);
  char *out = ccb_xmalloc(n); // "L" + ";" drop, plus NUL: n - 1 bytes
  size_t w = 0;
  for (size_t i = 1; i + 1 < n; i++) {
    out[w++] = desc[i] == '/' ? '.' : desc[i];
  }
  out[w] = '\0';
  return out;
}

// Bounds-checked little-endian u32 read. Returns 0 or -1.
static int ccb_dex_rd32(const unsigned char *d, size_t len, size_t off,
    uint32_t *out) {
  if (off > len || len - off < 4) {
    return -1;
  }
  *out = (uint32_t)d[off] | ((uint32_t)d[off + 1] << 8) |
      ((uint32_t)d[off + 2] << 16) | ((uint32_t)d[off + 3] << 24);
  return 0;
}

// Bounds-checked ULEB128 read. Returns 0 or -1 (truncated/overflow).
// *next_out is the offset just past the value, when non-NULL.
static int ccb_dex_uleb(const unsigned char *d, size_t len, size_t off,
    uint32_t *out, size_t *next_out) {
  uint32_t r = 0;
  unsigned shift = 0;
  for (int i = 0; i < 5; i++) {
    if (off >= len) {
      return -1;
    }
    unsigned char b = d[off++];
    if (shift == 28 && b > 0x0f) {
      return -1;
    }
    r |= (uint32_t)(b & 0x7f) << shift;
    if ((b & 0x80) == 0) {
      *out = r;
      if (next_out != NULL) {
        *next_out = off;
      }
      return 0;
    }
    shift += 7;
  }
  return -1;
}

// Read one string_data item: ULEB128 length (UTF-16 units, not used
// for sizing — bytes are found by the NUL terminator instead, since
// non-ASCII MUTF-8 is longer in bytes) then raw bytes to NUL.
// Malloc'd, or NULL with *bad set.
static char *ccb_dex_read_string(const unsigned char *d, size_t len,
    size_t off, int *bad) {
  uint32_t n = 0;
  size_t start = 0;
  if (ccb_dex_uleb(d, len, off, &n, &start) != 0) {
    *bad = 1;
    return NULL;
  }
  size_t p = start;
  while (p < len && d[p] != '\0') {
    p++;
  }
  if (p >= len) {
    *bad = 1;
    return NULL;
  }
  return ccb_xstrndup((const char *)d + start, p - start);
}

// Append one owned name to a growing string list.
static void ccb_dexcheck_push(char ***arr, size_t *n, size_t *cap, char *s) {
  if (*n == *cap) {
    *cap = *cap == 0 ? 16 : *cap * 2;
    *arr = ccb_xrealloc(*arr, *cap * sizeof(**arr));
  }
  (*arr)[(*n)++] = s;
}

// Append every owned string of src (nsrc) to dst, freeing only
// the src array itself. Shared by the per-file and per-buffer
// merge loops.
static void ccb_dexcheck_append_all(char ***dst, size_t *n, size_t *cap,
    char **src, size_t nsrc) {
  for (size_t i = 0; i < nsrc; i++) {
    ccb_dexcheck_push(dst, n, cap, src[i]);
  }
  free(src);
}

// One referenced class: missing from the dex (and not on the
// allow-list) means a missing entry. defined is sorted, so the
// lookup is a binary search, not a linear scan.
static void ccb_dexcheck_check_ref(char *ref, char **defined, size_t ndefined,
    char ***missing, size_t *nmissing, size_t *cap) {
  char *key = ref;
  int found = bsearch(&key, defined, ndefined,
    sizeof(*defined), ccb_dexcheck_cmp) != NULL;
  if (!found && !ccb_dexcheck_allowed(ref)) {
    ccb_dexcheck_push(missing, nmissing, cap, ccb_dexcheck_dotted(ref));
  }
}

// One global compare over the merged sets: a referenced class is
// missing only when no dex file defines it. Takes ownership of
// defined/refs and frees them. The reported names are sorted and
// deduplicated, so the result is deterministic no matter what order
// the dex files arrived in.
static void ccb_dexcheck_missing(char **defined, size_t ndefined,
    char **refs, size_t nrefs, char ***missing_out, size_t *nmissing_out) {
  if (ndefined > 1) {
    qsort(defined, ndefined, sizeof(*defined), ccb_dexcheck_cmp);
  }
  nrefs = ccb_dexcheck_uniq(refs, nrefs);
  char **missing = NULL;
  size_t nmissing = 0;
  size_t cap = 0;
  for (size_t i = 0; i < nrefs; i++) {
    ccb_dexcheck_check_ref(refs[i], defined, ndefined, &missing,
      &nmissing, &cap);
  }
  ccb_free_str_array(defined, ndefined);
  ccb_free_str_array(refs, nrefs);
  nmissing = ccb_dexcheck_uniq(missing, nmissing);
  *missing_out = missing;
  *nmissing_out = nmissing;
}

// Parse one dex image into owned defined + referenced descriptor
// arrays (dotted names are made later, only for missing classes).
// d/len is the whole dex file, borrowed; name only appears in
// error messages. On a malformed file returns CCB_ERR_BUILD with
// *err_out set.
static ccb_status ccb_dexcheck_collect_bytes(const unsigned char *d,
    size_t len, const char *name, char ***defined_out,
    size_t *ndefined_out, char ***refs_out, size_t *nrefs_out,
    char **err_out) {
  *defined_out = NULL;
  *ndefined_out = 0;
  *refs_out = NULL;
  *nrefs_out = 0;
  *err_out = NULL;
  int bad = 0;
  char *why = NULL;
  // Header: 112 bytes, "dex\n" magic, little-endian tag.
  uint32_t endian = 0;
  if (len < 112 || memcmp(d, "dex\n", 4) != 0 ||
      ccb_dex_rd32(d, len, 40, &endian) != 0 || endian != 0x12345678) {
    why = "not a dex file (bad magic or endian tag)";
  }
  uint32_t str_n = 0, str_off = 0, type_n = 0, type_off = 0;
  uint32_t cls_n = 0, cls_off = 0;
  if (why == NULL &&
      (ccb_dex_rd32(d, len, 56, &str_n) != 0 ||
       ccb_dex_rd32(d, len, 60, &str_off) != 0 ||
       ccb_dex_rd32(d, len, 64, &type_n) != 0 ||
       ccb_dex_rd32(d, len, 68, &type_off) != 0 ||
       ccb_dex_rd32(d, len, 96, &cls_n) != 0 ||
       ccb_dex_rd32(d, len, 100, &cls_off) != 0)) {
    why = "truncated dex header";
  }
  char **strs = NULL;
  char **types = NULL;
  char **defined = NULL;
  size_t ndefined = 0;
  if (why == NULL) {
    strs = ccb_xcalloc(str_n == 0 ? 1 : str_n, sizeof(*strs));
    for (uint32_t i = 0; i < str_n && why == NULL; i++) {
      uint32_t off = 0;
      if (ccb_dex_rd32(d, len, (size_t)str_off + 4 * i, &off) != 0) {
        why = "string_ids table out of bounds";
        break;
      }
      strs[i] = ccb_dex_read_string(d, len, off, &bad);
      if (bad) {
        why = "string data out of bounds";
        break;
      }
    }
  }
  if (why == NULL) {
    types = ccb_xcalloc(type_n == 0 ? 1 : type_n, sizeof(*types));
    for (uint32_t i = 0; i < type_n && why == NULL; i++) {
      uint32_t idx = 0;
      if (ccb_dex_rd32(d, len, (size_t)type_off + 4 * i, &idx) != 0 ||
          idx >= str_n) {
        why = "type_ids table out of bounds";
        break;
      }
      types[i] = strs[idx];
    }
  }
  if (why == NULL) {
    defined = ccb_xcalloc(cls_n == 0 ? 1 : cls_n, sizeof(*defined));
    for (uint32_t i = 0; i < cls_n && why == NULL; i++) {
      uint32_t cidx = 0;
      if (ccb_dex_rd32(d, len, (size_t)cls_off + 32 * i, &cidx) != 0 ||
          cidx >= type_n) {
        why = "class_defs table out of bounds";
        break;
      }
      defined[ndefined++] = ccb_xstrdup(types[cidx]);
    }
  }
  char **refs = NULL;
  size_t nrefs = 0;
  if (why == NULL) {
    // Referenced types, normalized first: an array reference only
    // counts when its element class is undefined.
    refs = ccb_xcalloc(type_n == 0 ? 1 : type_n, sizeof(*refs));
    for (uint32_t i = 0; i < type_n && why == NULL; i++) {
      int nbad = 0;
      char *norm = ccb_dexcheck_norm(types[i], &nbad);
      if (nbad) {
        why = "malformed type descriptor in dex";
        break;
      }
      if (norm != NULL) {
        refs[nrefs++] = norm;
      }
    }
  }
  // strs own the strings; types only borrows them. defined/refs are
  // owned copies, handed out on success, freed here on failure.
  for (uint32_t i = 0; i < str_n; i++) {
    free(strs[i]);
  }
  free(strs);
  free(types);
  if (why != NULL) {
    ccb_free_str_array(defined, ndefined);
    ccb_free_str_array(refs, nrefs);
    ccb_str m;
    ccb_str_init(&m);
    ccb_str_appendf(&m, "malformed dex file %s: %s", name, why);
    *err_out = ccb_str_steal(&m);
    return CCB_ERR_BUILD;
  }
  *defined_out = defined;
  *ndefined_out = ndefined;
  *refs_out = refs;
  *nrefs_out = nrefs;
  return CCB_OK;
}

// File-backed collect: read the file, parse the bytes.
static ccb_status ccb_dexcheck_collect(const char *path,
    char ***defined_out, size_t *ndefined_out, char ***refs_out,
    size_t *nrefs_out, char **err_out) {
  char *data = NULL;
  size_t len = 0;
  if (ccb_read_file(path, &data, &len) != CCB_OK) {
    ccb_str m;
    ccb_str_init(&m);
    ccb_str_appendf(&m, "cannot read dex file %s", path);
    *err_out = ccb_str_steal(&m);
    return CCB_ERR_BUILD;
  }
  ccb_status rc = ccb_dexcheck_collect_bytes(
    (const unsigned char *)data, len, path, defined_out, ndefined_out,
    refs_out, nrefs_out, err_out);
  free(data);
  return rc;
}

ccb_status ccb_dexcheck_bytes(const void *data, size_t len,
    const char *name, char ***missing_out, size_t *nmissing_out,
    char **err_out) {
  *missing_out = NULL;
  *nmissing_out = 0;
  *err_out = NULL;
  char **defined = NULL;
  size_t ndefined = 0;
  char **refs = NULL;
  size_t nrefs = 0;
  ccb_status rc = ccb_dexcheck_collect_bytes(
    (const unsigned char *)data, len, name, &defined, &ndefined,
    &refs, &nrefs, err_out);
  if (rc != CCB_OK) {
    return rc;
  }
  ccb_dexcheck_missing(defined, ndefined, refs, nrefs, missing_out,
    nmissing_out);
  return CCB_OK;
}

ccb_status ccb_dexcheck_bytes_many(const void **datas,
    const size_t *lens, const char **names, size_t count,
    char ***missing_out, size_t *nmissing_out, char **err_out) {
  *missing_out = NULL;
  *nmissing_out = 0;
  *err_out = NULL;
  if (count == 0) {
    ccb_str m;
    ccb_str_init(&m);
    ccb_str_append(&m, "no dex files found");
    *err_out = ccb_str_steal(&m);
    return CCB_ERR_BUILD;
  }
  char **defined = NULL;
  size_t ndefined = 0;
  size_t defined_cap = 0;
  char **refs = NULL;
  size_t nrefs = 0;
  size_t refs_cap = 0;
  ccb_status rc = CCB_OK;
  for (size_t i = 0; i < count && rc == CCB_OK; i++) {
    char **fdef = NULL;
    size_t nfdef = 0;
    char **fref = NULL;
    size_t nfref = 0;
    char *err = NULL;
    rc = ccb_dexcheck_collect_bytes((const unsigned char *)datas[i],
      lens[i], names[i], &fdef, &nfdef, &fref, &nfref, &err);
    if (rc != CCB_OK) {
      *err_out = err;
    } else {
      ccb_dexcheck_append_all(&defined, &ndefined, &defined_cap,
        fdef, nfdef);
      ccb_dexcheck_append_all(&refs, &nrefs, &refs_cap, fref, nfref);
    }
  }
  if (rc != CCB_OK) {
    ccb_free_str_array(defined, ndefined);
    ccb_free_str_array(refs, nrefs);
    return rc;
  }
  ccb_dexcheck_missing(defined, ndefined, refs, nrefs, missing_out,
    nmissing_out);
  return CCB_OK;
}

ccb_status ccb_dexcheck_file(const char *path, char ***missing_out,
    size_t *nmissing_out, char **err_out) {
  *missing_out = NULL;
  *nmissing_out = 0;
  *err_out = NULL;
  char **defined = NULL;
  size_t ndefined = 0;
  char **refs = NULL;
  size_t nrefs = 0;
  ccb_status rc = ccb_dexcheck_collect(path, &defined, &ndefined, &refs,
    &nrefs, err_out);
  if (rc != CCB_OK) {
    return rc;
  }
  ccb_dexcheck_missing(defined, ndefined, refs, nrefs, missing_out,
    nmissing_out);
  return CCB_OK;
}

static ccb_status ccb_dexcheck_no_dex(const char *dir, char **err_out) {
  ccb_str m;
  ccb_str_init(&m);
  ccb_str_appendf(&m, "no dex files found in %s", dir);
  *err_out = ccb_str_steal(&m);
  return CCB_ERR_BUILD;
}

ccb_status ccb_dexcheck_dir(const char *dir, char ***missing_out,
    size_t *nmissing_out, char **err_out) {
  *missing_out = NULL;
  *nmissing_out = 0;
  *err_out = NULL;
  char **files = NULL;
  size_t nfiles = 0;
  if (!ccb_path_is_dir(dir) ||
      ccb_collect_files(dir, ".dex", &files, &nfiles) != CCB_OK) {
    return ccb_dexcheck_no_dex(dir, err_out);
  }
  if (nfiles == 0) {
    ccb_free_str_array(files, nfiles);
    return ccb_dexcheck_no_dex(dir, err_out);
  }
  // Collect defined + referenced across ALL dex files first: d8
  // splits large apps over classes.dex, classes2.dex, ..., and a
  // class referenced in one file but defined in another is present,
  // not missing. Comparing per file reports it falsely.
  char **defined = NULL;
  size_t ndefined = 0;
  size_t defined_cap = 0;
  char **refs = NULL;
  size_t nrefs = 0;
  size_t refs_cap = 0;
  ccb_status rc = CCB_OK;
  for (size_t i = 0; i < nfiles && rc == CCB_OK; i++) {
    char **fdef = NULL;
    size_t nfdef = 0;
    char **fref = NULL;
    size_t nfref = 0;
    char *err = NULL;
    rc = ccb_dexcheck_collect(files[i], &fdef, &nfdef, &fref, &nfref,
      &err);
    if (rc != CCB_OK) {
      *err_out = err;
    } else {
      ccb_dexcheck_append_all(&defined, &ndefined, &defined_cap,
        fdef, nfdef);
      ccb_dexcheck_append_all(&refs, &nrefs, &refs_cap, fref, nfref);
    }
  }
  ccb_free_str_array(files, nfiles);
  if (rc != CCB_OK) {
    ccb_free_str_array(defined, ndefined);
    ccb_free_str_array(refs, nrefs);
    return rc;
  }
  ccb_dexcheck_missing(defined, ndefined, refs, nrefs, missing_out,
    nmissing_out);
  return CCB_OK;
}
