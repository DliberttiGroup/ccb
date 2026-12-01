// ccb_apk: APK doctor. See ccb_apk.h for the report contract.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_zip.h"
#include "ccb_dexcheck.h"
#include "ccb_apk.h"
#include <sys/stat.h>

// ---------- little-endian reads ----------

// Bounds-checked u16/u32 reads. Return 0 on success, -1 past the end.
static int apk_rd16(const uint8_t *d, size_t len, size_t off,
    uint16_t *out) {
  if (off > len || len - off < 2) {
    return -1;
  }
  *out = (uint16_t)(d[off] | ((uint16_t)d[off + 1] << 8));
  return 0;
}

static int apk_rd32(const uint8_t *d, size_t len, size_t off,
    uint32_t *out) {
  if (off > len || len - off < 4) {
    return -1;
  }
  *out = (uint32_t)d[off] | ((uint32_t)d[off + 1] << 8) |
      ((uint32_t)d[off + 2] << 16) | ((uint32_t)d[off + 3] << 24);
  return 0;
}

// Append one owned string to a growing list.
static void apk_push_str(char ***arr, size_t *n, size_t *cap, char *s) {
  if (*n == *cap) {
    *cap = *cap == 0 ? 8 : *cap * 2;
    *arr = ccb_xrealloc(*arr, *cap * sizeof(**arr));
  }
  (*arr)[(*n)++] = s;
}

// ---------- size buckets ----------

enum {
  APK_BUCK_DEX = 0,
  APK_BUCK_RES,
  APK_BUCK_LIB,
  APK_BUCK_ASSET,
  APK_BUCK_OTHER
};

// Table-driven bucketing: one row per rule, first match wins.
// A dex entry is classes*.dex; resources are res/, resources.arsc,
// and the manifest; libs are lib/; assets are assets/.
static int apk_bucket(const char *name) {
  static const struct {
    const char *prefix;
    const char *suffix;
  } rules[] = {
    { "classes", ".dex" },
    { "res/", NULL },
    { "resources.arsc", NULL },
    { "AndroidManifest.xml", NULL },
    { "lib/", NULL },
    { "assets/", NULL },
  };
  static const int buckets[] = {
    APK_BUCK_DEX,
    APK_BUCK_RES,
    APK_BUCK_RES,
    APK_BUCK_RES,
    APK_BUCK_LIB,
    APK_BUCK_ASSET,
  };
  for (size_t i = 0; i < CCB_ARRAY_LEN(rules); i++) {
    size_t plen = strlen(rules[i].prefix);
    if (strncmp(name, rules[i].prefix, plen) != 0) {
      continue;
    }
    if (rules[i].suffix == NULL) {
      return buckets[i];
    }
    size_t nlen = strlen(name);
    size_t slen = strlen(rules[i].suffix);
    if (nlen >= slen &&
        strcmp(name + nlen - slen, rules[i].suffix) == 0) {
      return buckets[i];
    }
  }
  return APK_BUCK_OTHER;
}

static int apk_is_dex(const char *name) {
  return apk_bucket(name) == APK_BUCK_DEX;
}

// ---------- binary XML string pool ----------

typedef struct {
  char **strs;
  size_t count;
} apk_pool;

static void apk_pool_free(apk_pool *pool) {
  for (size_t i = 0; i < pool->count; i++) {
    free(pool->strs[i]);
  }
  free(pool->strs);
  memset(pool, 0, sizeof(*pool));
}

// One UTF-8 pool string at d[off..]: a length byte (or two when the
// high bit is set), the same for the UTF-16 length, then bytes.
// Returns a malloc'd copy, or NULL when truncated.
static char *apk_pool_utf8(const uint8_t *d, size_t len, size_t off) {
  size_t p = off;
  uint32_t nbytes = 0;
  if (p >= len) {
    return NULL;
  }
  if (d[p] & 0x80) {
    if (p + 1 >= len) {
      return NULL;
    }
    p += 2; // two-byte UTF-16 length, value not needed
  } else {
    p += 1; // UTF-16 length, same value for ASCII strings
  }
  if (p >= len) {
    return NULL;
  }
  if (d[p] & 0x80) {
    if (p + 1 >= len) {
      return NULL;
    }
    nbytes = (uint32_t)(((d[p] & 0x7f) << 8) | d[p + 1]);
    p += 2;
  } else {
    nbytes = d[p];
    p += 1;
  }
  if (p > len || len - p < nbytes) {
    return NULL;
  }
  return ccb_xstrndup((const char *)d + p, nbytes);
}

// One UTF-16 pool string at d[off..]: a u16 length (0xFFFF escapes
// to a u32), then units plus NUL. Decoded to UTF-8.
static char *apk_pool_utf16(const uint8_t *d, size_t len, size_t off) {
  uint16_t n = 0;
  size_t p = off;
  uint32_t count = 0;
  if (apk_rd16(d, len, p, &n) != 0) {
    return NULL;
  }
  p += 2;
  if (n == 0xffff) {
    uint32_t big = 0;
    if (apk_rd32(d, len, p, &big) != 0) {
      return NULL;
    }
    count = big;
    p += 4;
  } else {
    count = n;
  }
  ccb_str s;
  ccb_str_init(&s);
  for (uint32_t i = 0; i < count; i++) {
    uint16_t u = 0;
    uint32_t cp = 0;
    if (apk_rd16(d, len, p, &u) != 0) {
      ccb_str_free(&s);
      return NULL;
    }
    p += 2;
    cp = u;
    // A high surrogate pairs with the next unit; a lone one is
    // replaced, never passed through as a raw value.
    if (u >= 0xd800 && u <= 0xdbff && i + 1 < count) {
      uint16_t lo = 0;
      if (apk_rd16(d, len, p, &lo) != 0) {
        ccb_str_free(&s);
        return NULL;
      }
      if (lo >= 0xdc00 && lo <= 0xdfff) {
        p += 2;
        i++;
        cp = 0x10000u + ((uint32_t)(u - 0xd800) << 10) +
            (uint32_t)(lo - 0xdc00);
      } else {
        cp = 0xfffd;
      }
    }
    ccb_str_append_utf8(&s, cp);
  }
  return ccb_str_steal(&s);
}

// Parse the string-pool chunk at d[off..]. Returns 0 on success
// with pool filled and *chunk_size_out set to the chunk size.
static int apk_pool_parse(const uint8_t *d, size_t len, size_t off,
    apk_pool *pool, size_t *chunk_size_out) {
  uint16_t type = 0;
  uint32_t size = 0;
  uint32_t count = 0;
  uint32_t flags = 0;
  uint32_t strings_start = 0;
  memset(pool, 0, sizeof(*pool));
  if (apk_rd16(d, len, off, &type) != 0 || type != 0x0001) {
    return -1;
  }
  if (apk_rd32(d, len, off + 4, &size) != 0 || size < 28) {
    return -1;
  }
  if (off > len || len - off < size) {
    return -1;
  }
  if (apk_rd32(d, len, off + 8, &count) != 0) {
    return -1;
  }
  if (apk_rd32(d, len, off + 16, &flags) != 0) {
    return -1;
  }
  if (apk_rd32(d, len, off + 20, &strings_start) != 0) {
    return -1;
  }
  if (strings_start > size || 28 + 4 * (size_t)count > size) {
    return -1;
  }
  pool->strs = ccb_xcalloc(count == 0 ? 1 : count, sizeof(*pool->strs));
  pool->count = count;
  int utf8 = (flags & 0x100) != 0;
  for (uint32_t i = 0; i < count; i++) {
    uint32_t soff = 0;
    char *s = NULL;
    if (apk_rd32(d, len, off + 28 + 4 * i, &soff) != 0) {
      apk_pool_free(pool);
      return -1;
    }
    size_t at = off + strings_start + soff;
    s = utf8 ? apk_pool_utf8(d, len, at) : apk_pool_utf16(d, len, at);
    if (s == NULL) {
      apk_pool_free(pool);
      return -1;
    }
    pool->strs[i] = s;
  }
  *chunk_size_out = size;
  return 0;
}

// Borrowed pool string, or NULL for an out-of-range index.
static const char *apk_pool_get(const apk_pool *pool, uint32_t idx) {
  if (idx == 0xffffffffu || idx >= pool->count) {
    return NULL;
  }
  return pool->strs[idx];
}

// ---------- binary XML manifest ----------

#define APK_ANDROID_NS "http://schemas.android.com/apk/res/android"

// Typed-value data types (Res_value).
#define APK_TYPE_STRING 0x03
#define APK_TYPE_INT_DEC 0x10
#define APK_TYPE_INT_HEX 0x11

// Resolve one attribute value to text: a string value comes from
// the pool, an int dec/hex formats as decimal, anything else falls
// back to rawValue. Returns 0 when a value exists.
static int apk_value_text(const apk_pool *pool, uint32_t raw,
    uint8_t dtype, uint32_t data, ccb_str *out) {
  const char *s = NULL;
  if (dtype == APK_TYPE_STRING) {
    s = apk_pool_get(pool, data);
    if (s == NULL) {
      return -1;
    }
    ccb_str_append(out, s);
    return 0;
  }
  if (dtype == APK_TYPE_INT_DEC || dtype == APK_TYPE_INT_HEX) {
    ccb_str_appendf(out, "%u", data);
    return 0;
  }
  s = apk_pool_get(pool, raw);
  if (s == NULL) {
    return -1;
  }
  ccb_str_append(out, s);
  return 0;
}

// Resolve one attribute value to a number: an int value is direct,
// a string value parses as decimal. Returns 0 on success.
static int apk_value_long(const apk_pool *pool, uint32_t raw,
    uint8_t dtype, uint32_t data, long *out) {
  const char *s = NULL;
  char *end = NULL;
  long v = 0;
  if (dtype == APK_TYPE_INT_DEC || dtype == APK_TYPE_INT_HEX) {
    *out = (long)(int32_t)data;
    return 0;
  }
  s = apk_pool_get(pool, dtype == APK_TYPE_STRING ? data : raw);
  if (s == NULL || s[0] == '\0') {
    return -1;
  }
  v = strtol(s, &end, 10);
  if (end == s || *end != '\0') {
    return -1;
  }
  *out = v;
  return 0;
}

// True when the attribute namespace index resolves to the Android
// namespace (or is absent, for unqualified attributes like
// package=).
static int apk_ns_is(const apk_pool *pool, uint32_t idx,
    const char *want) {
  const char *ns = apk_pool_get(pool, idx);
  if (want == NULL) {
    return idx == 0xffffffffu;
  }
  return ns != NULL && strcmp(ns, want) == 0;
}

// One attribute of a start-element chunk. name/value resolution
// fills the report; unknown attributes are skipped, never errors.
static void apk_read_attr(const apk_pool *pool, const char *elem,
    const uint8_t *d, size_t len, size_t aoff, ccb_apk_report *r) {
  uint32_t ns = 0;
  uint32_t name_idx = 0;
  uint32_t raw = 0;
  uint8_t dtype = 0;
  uint32_t data = 0;
  const char *name = NULL;
  if (apk_rd32(d, len, aoff, &ns) != 0) {
    return;
  }
  if (apk_rd32(d, len, aoff + 4, &name_idx) != 0) {
    return;
  }
  if (apk_rd32(d, len, aoff + 8, &raw) != 0) {
    return;
  }
  if (aoff + 15 >= len) {
    return;
  }
  dtype = d[aoff + 15];
  if (apk_rd32(d, len, aoff + 16, &data) != 0) {
    return;
  }
  name = apk_pool_get(pool, name_idx);
  if (name == NULL) {
    return;
  }
  if (strcmp(elem, "manifest") == 0 && strcmp(name, "package") == 0 &&
      apk_ns_is(pool, ns, NULL) && r->package == NULL) {
    ccb_str v;
    ccb_str_init(&v);
    if (apk_value_text(pool, raw, dtype, data, &v) == 0) {
      r->package = ccb_str_steal(&v);
    }
    ccb_str_free(&v);
    return;
  }
  if (strcmp(elem, "uses-sdk") == 0 &&
      apk_ns_is(pool, ns, APK_ANDROID_NS)) {
    long v = 0;
    if (strcmp(name, "minSdkVersion") == 0 &&
        apk_value_long(pool, raw, dtype, data, &v) == 0) {
      r->min_sdk = v;
    }
    if (strcmp(name, "targetSdkVersion") == 0 &&
        apk_value_long(pool, raw, dtype, data, &v) == 0) {
      r->target_sdk = v;
    }
    return;
  }
  if (strncmp(elem, "uses-permission", 15) == 0 &&
      strcmp(name, "name") == 0 &&
      apk_ns_is(pool, ns, APK_ANDROID_NS)) {
    ccb_str v;
    size_t i = 0;
    int seen = 0;
    ccb_str_init(&v);
    if (apk_value_text(pool, raw, dtype, data, &v) != 0) {
      ccb_str_free(&v);
      return;
    }
    for (i = 0; i < r->npermissions; i++) {
      if (strcmp(r->permissions[i], v.buf) == 0) {
        seen = 1;
      }
    }
    if (!seen) {
      apk_push_str(&r->permissions, &r->npermissions,
        &r->permissions_cap, ccb_str_steal(&v));
    }
    ccb_str_free(&v);
  }
}

// One start-element chunk: dispatch its attributes by element name.
static void apk_start_element(const apk_pool *pool, const uint8_t *d,
    size_t len, size_t off, uint32_t size, ccb_apk_report *r) {
  uint32_t name_idx = 0;
  uint16_t attr_start = 0;
  uint16_t attr_size = 0;
  uint16_t attr_count = 0;
  const char *elem = NULL;
  if (apk_rd32(d, len, off + 20, &name_idx) != 0) {
    return;
  }
  if (apk_rd16(d, len, off + 24, &attr_start) != 0) {
    return;
  }
  if (apk_rd16(d, len, off + 26, &attr_size) != 0) {
    return;
  }
  if (apk_rd16(d, len, off + 28, &attr_count) != 0) {
    return;
  }
  elem = apk_pool_get(pool, name_idx);
  if (elem == NULL || attr_size < 20) {
    return;
  }
  if (strcmp(elem, "manifest") == 0) {
    r->has_manifest = 1;
  }
  for (uint16_t i = 0; i < attr_count; i++) {
    // attributeStart is relative to the attrExt struct, which
    // starts 16 bytes into the chunk (after the node header).
    size_t aoff = off + 16 + attr_start + (size_t)i * attr_size;
    if (aoff > len || len - aoff < 20 || aoff - off + 20 > size) {
      break;
    }
    apk_read_attr(pool, elem, d, len, aoff, r);
  }
}

// Parse a binary-XML manifest into the report. A non-AXML file or
// a broken pool leaves has_manifest false: the caller reports it,
// the parse never fails the inspection.
static void apk_parse_manifest(const uint8_t *d, size_t len,
    ccb_apk_report *r) {
  uint16_t type = 0;
  uint32_t size = 0;
  apk_pool pool;
  size_t pool_size = 0;
  size_t pos = 0;
  if (len < 8) {
    return;
  }
  if (apk_rd16(d, len, 0, &type) != 0 || type != 0x0003) {
    return;
  }
  if (apk_rd32(d, len, 4, &size) != 0 || size > len) {
    return;
  }
  if (apk_pool_parse(d, len, 8, &pool, &pool_size) != 0) {
    return;
  }
  pos = 8 + pool_size;
  while (pos + 8 <= len) {
    uint16_t ctype = 0;
    uint32_t csize = 0;
    if (apk_rd16(d, len, pos, &ctype) != 0) {
      break;
    }
    if (apk_rd32(d, len, pos + 4, &csize) != 0) {
      break;
    }
    if (csize < 8 || len - pos < csize) {
      break;
    }
    if (ctype == 0x0102) {
      apk_start_element(&pool, d, len, pos, csize, r);
    }
    pos += csize;
  }
  apk_pool_free(&pool);
}

// ---------- DER certificate reader (v1 signer) ----------

// One DER tag-length-value. tag is the first tag byte only:
// multi-byte tags are consumed, never compared.
typedef struct {
  uint8_t tag;
  size_t len;
  size_t value;
  size_t next;
} apk_tlv;

// Parse one TLV at d[off..]. Returns 0 on success.
static int apk_der_read(const uint8_t *d, size_t len, size_t off,
    apk_tlv *t) {
  size_t p = off;
  size_t vlen = 0;
  if (p >= len) {
    return -1;
  }
  t->tag = d[p++];
  if ((t->tag & 0x1f) == 0x1f) {
    int n = 0;
    while (p < len && n < 4) {
      uint8_t b = d[p++];
      n++;
      if ((b & 0x80) == 0) {
        break;
      }
    }
    if (n == 4 && p < len && (d[p - 1] & 0x80) != 0) {
      return -1;
    }
  }
  if (p >= len) {
    return -1;
  }
  if (d[p] < 0x80) {
    vlen = d[p++];
  } else {
    size_t n = (size_t)(d[p++] & 0x7f);
    size_t i = 0;
    if (n == 0 || n > 4) {
      return -1;
    }
    if (p > len || len - p < n) {
      return -1;
    }
    for (i = 0; i < n; i++) {
      vlen = (vlen << 8) | d[p++];
    }
  }
  if (p > len || len - p < vlen) {
    return -1;
  }
  t->len = vlen;
  t->value = p;
  t->next = p + vlen;
  return 0;
}

// Index-th child of a constructed value. Returns 0 on success.
static int apk_der_child(const uint8_t *d, size_t len,
    const apk_tlv *parent, size_t index, apk_tlv *out) {
  size_t pos = parent->value;
  size_t i = 0;
  for (i = 0; i <= index; i++) {
    if (apk_der_read(d, len, pos, out) != 0) {
      return -1;
    }
    if (out->next > parent->next) {
      return -1;
    }
    pos = out->next;
  }
  return 0;
}

// Child index of parent, required to carry tag want.
static int apk_der_step(const uint8_t *d, size_t len,
    const apk_tlv *parent, size_t index, uint8_t want, apk_tlv *out) {
  if (apk_der_child(d, len, parent, index, out) != 0) {
    return -1;
  }
  return out->tag == want ? 0 : -1;
}

// True when t is an OID with exactly these value bytes.
static int apk_der_oid_is(const uint8_t *d, const apk_tlv *t,
    const uint8_t *oid, size_t n) {
  return t->tag == 0x06 && t->len == n &&
      memcmp(d + t->value, oid, n) == 0;
}

// A DER string value as UTF-8: ASCII string tags copy directly,
// BMPString (UTF-16BE) decodes unit by unit.
static char *apk_der_string(const uint8_t *d, size_t len,
    const apk_tlv *t) {
  ccb_str s;
  size_t p = 0;
  if (t->tag == 0x13 || t->tag == 0x0c || t->tag == 0x16 ||
      t->tag == 0x14) {
    return ccb_xstrndup((const char *)d + t->value, t->len);
  }
  if (t->tag != 0x1e || (t->len & 1) != 0) {
    return NULL;
  }
  ccb_str_init(&s);
  for (p = 0; p + 1 < t->len; p += 2) {
    uint32_t cp = ((uint32_t)d[t->value + p] << 8) |
        d[t->value + p + 1];
    if (cp >= 0xd800 && cp <= 0xdbff && p + 3 < t->len) {
      uint32_t lo = ((uint32_t)d[t->value + p + 2] << 8) |
          d[t->value + p + 3];
      if (lo >= 0xdc00 && lo <= 0xdfff) {
        cp = 0x10000u + ((cp - 0xd800) << 10) + (lo - 0xdc00);
        p += 2;
      }
    }
    ccb_str_append_utf8(&s, cp);
  }
  (void)len;
  return ccb_str_steal(&s);
}

// Subject CN of the first certificate in a PKCS#7 .RSA/.DSA/.EC
// file, or NULL when the file is not a SignedData with a readable
// certificate. Path, element by element:
// ContentInfo(SEQ) -> [1] signedData -> SignedData(SEQ) -> [3]
// certs -> cert(SEQ) -> [0] TBSCertificate(SEQ) -> [5] subject(SEQ)
// -> SET -> SEQ { OID 2.5.4.3, value }.
static char *apk_signer_cn(const uint8_t *d, size_t len) {
  static const uint8_t signed_data[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7,
    0x0d, 0x01, 0x07, 0x02 };
  static const uint8_t common_name[] = { 0x55, 0x04, 0x03 };
  apk_tlv top;
  apk_tlv oid;
  apk_tlv wrap;
  apk_tlv data;
  apk_tlv certs;
  apk_tlv cert;
  apk_tlv tbs;
  apk_tlv subject;
  apk_tlv set;
  apk_tlv pair;
  apk_tlv attr_oid;
  apk_tlv value;
  size_t pos = 0;
  if (apk_der_read(d, len, 0, &top) != 0 || top.tag != 0x30) {
    return NULL;
  }
  if (apk_der_step(d, len, &top, 0, 0x06, &oid) != 0) {
    return NULL;
  }
  if (!apk_der_oid_is(d, &oid, signed_data, sizeof(signed_data))) {
    return NULL;
  }
  if (apk_der_step(d, len, &top, 1, 0xa0, &wrap) != 0) {
    return NULL;
  }
  if (apk_der_read(d, len, wrap.value, &data) != 0 ||
      data.tag != 0x30) {
    return NULL;
  }
  if (apk_der_step(d, len, &data, 3, 0xa0, &certs) != 0) {
    return NULL;
  }
  if (apk_der_read(d, len, certs.value, &cert) != 0 ||
      cert.tag != 0x30) {
    return NULL;
  }
  if (apk_der_step(d, len, &cert, 0, 0x30, &tbs) != 0) {
    return NULL;
  }
  if (apk_der_step(d, len, &tbs, 5, 0x30, &subject) != 0) {
    return NULL;
  }
  pos = subject.value;
  while (pos < subject.next) {
    if (apk_der_read(d, len, pos, &set) != 0) {
      return NULL;
    }
    pos = set.next;
    if (set.tag != 0x31) {
      continue;
    }
    if (apk_der_child(d, len, &set, 0, &pair) != 0) {
      return NULL;
    }
    if (pair.tag != 0x30) {
      continue;
    }
    if (apk_der_step(d, len, &pair, 0, 0x06, &attr_oid) != 0) {
      continue;
    }
    if (!apk_der_oid_is(d, &attr_oid, common_name,
        sizeof(common_name))) {
      continue;
    }
    if (apk_der_child(d, len, &pair, 1, &value) != 0) {
      return NULL;
    }
    return apk_der_string(d, len, &value);
  }
  return NULL;
}

// ---------- APK Signing Block (v2/v3) ----------

// Read a little-endian u64 from a buffer. Returns 0 on success.
static int apk_rd64(const uint8_t *d, size_t len, size_t off,
    uint64_t *out) {
  uint32_t lo = 0;
  uint32_t hi = 0;
  if (apk_rd32(d, len, off, &lo) != 0) {
    return -1;
  }
  if (apk_rd32(d, len, off + 4, &hi) != 0) {
    return -1;
  }
  *out = (uint64_t)lo | ((uint64_t)hi << 32);
  return 0;
}

// Scan the file tail for the EOCD, then the 24-byte signing-block
// footer just before the central directory. Sets *v2/*v3 from the
// id-value pairs (v2 0x7109871a, v3 0xf05368c0, v3.1 0x1b93ad61).
// Anything unreadable or absent leaves both false: unsigned is a
// report, not an error.
static void apk_signing_block(const char *path, uint64_t file_size,
    int *v2, int *v3) {
  static const char magic[] = "APK Sig Block 42";
  FILE *f = NULL;
  uint8_t *tail = NULL;
  size_t tail_len = 0;
  long eocd = -1;
  uint32_t cd_offset = 0;
  uint8_t foot[24];
  uint64_t size = 0;
  uint64_t start = 0;
  uint8_t *block = NULL;
  size_t pos = 0;
  size_t end = 0;
  *v2 = 0;
  *v3 = 0;
  if (file_size < 46) {
    return;
  }
  tail_len = file_size > 65557 ? 65557 : (size_t)file_size;
  tail = ccb_xmalloc(tail_len);
  f = fopen(path, "rb");
  if (f == NULL) {
    free(tail);
    return;
  }
  if (fseek(f, (long)(file_size - tail_len), SEEK_SET) != 0 ||
      fread(tail, 1, tail_len, f) != tail_len) {
    fclose(f);
    free(tail);
    return;
  }
  for (long i = (long)tail_len - 22; i >= 0; i--) {
    uint32_t sig = 0;
    if (apk_rd32(tail, tail_len, (size_t)i, &sig) != 0) {
      continue;
    }
    if (sig == 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) {
    fclose(f);
    free(tail);
    return;
  }
  // cd_offset is read from the tail buffer before it is freed.
  if (apk_rd32(tail, tail_len, (size_t)eocd + 16, &cd_offset) != 0) {
    fclose(f);
    free(tail);
    return;
  }
  free(tail);
  if (cd_offset < 24 || cd_offset > file_size) {
    fclose(f);
    return;
  }
  if (fseek(f, (long)(cd_offset - 24), SEEK_SET) != 0 ||
      fread(foot, 1, 24, f) != 24) {
    fclose(f);
    return;
  }
  if (apk_rd64(foot, 24, 0, &size) != 0) {
    fclose(f);
    return;
  }
  if (memcmp(foot + 8, magic, 16) != 0) {
    fclose(f);
    return;
  }
  if (size < 24 || size > file_size) {
    fclose(f);
    return;
  }
  if (cd_offset < size + 8) {
    fclose(f);
    return;
  }
  // Block: [size:8][pairs: size-24][size:8][magic:16], so the
  // block starts size + 8 bytes before the central directory.
  start = cd_offset - size - 8;
  block = ccb_xmalloc((size_t)size + 8);
  if (fseek(f, (long)start, SEEK_SET) != 0 ||
      fread(block, 1, (size_t)size + 8, f) != (size_t)size + 8) {
    fclose(f);
    free(block);
    return;
  }
  fclose(f);
  // Pairs fill size - 24 bytes after the leading size field.
  pos = 8;
  end = 8 + (size_t)(size - 24);
  while (pos + 8 <= end) {
    uint64_t plen = 0;
    uint32_t id = 0;
    if (apk_rd64(block, (size_t)size + 8, pos, &plen) != 0) {
      break;
    }
    if (plen < 4 || pos + 8 + plen > end) {
      break;
    }
    if (apk_rd32(block, (size_t)size + 8, pos + 8, &id) != 0) {
      break;
    }
    if (id == 0x7109871au) {
      *v2 = 1;
    }
    if (id == 0xf05368c0u || id == 0x1b93ad61u) {
      *v3 = 1;
    }
    pos += 8 + (size_t)plen;
  }
  free(block);
}

// ---------- v1 (JAR) signature ----------

static int apk_has_suffix(const char *name, const char *suffix) {
  size_t nlen = strlen(name);
  size_t slen = strlen(suffix);
  return nlen >= slen && strcmp(name + nlen - slen, suffix) == 0;
}

// v1 is META-INF/MANIFEST.MF plus a .SF plus a signature file
// (.RSA/.DSA/.EC). The signer is the subject CN of the first
// signature file's certificate.
static void apk_signature_v1(const ccb_zip_archive *a,
    ccb_apk_report *r) {
  int mf = ccb_zip_find(a, "META-INF/MANIFEST.MF") != NULL;
  int sf = 0;
  int sig = 0;
  const ccb_zip_entry *sig_entry = NULL;
  for (size_t i = 0; i < a->count; i++) {
    const char *name = a->entries[i].name;
    if (strncmp(name, "META-INF/", 9) != 0) {
      continue;
    }
    if (apk_has_suffix(name, ".SF")) {
      sf = 1;
    }
    if (apk_has_suffix(name, ".RSA") ||
        apk_has_suffix(name, ".DSA") ||
        apk_has_suffix(name, ".EC")) {
      sig = 1;
      if (sig_entry == NULL) {
        sig_entry = &a->entries[i];
      }
    }
  }
  r->signed_v1 = mf && sf && sig;
  if (sig_entry == NULL) {
    return;
  }
  void *data = NULL;
  size_t len = 0;
  if (ccb_zip_read_entry(a, sig_entry, &data, &len) != CCB_OK) {
    return;
  }
  r->signer = apk_signer_cn(data, len);
  free(data);
}

// ---------- 16KB alignment ----------

// Data offset of one entry: local header (30 bytes) + name +
// extra. Returns 0 on success.
static int apk_data_offset(FILE *f, const ccb_zip_entry *e,
    uint64_t file_size, uint64_t *out) {
  uint8_t hdr[30];
  uint16_t nl = 0;
  uint16_t el = 0;
  uint64_t data = 0;
  if (fseek(f, (long)e->local_offset, SEEK_SET) != 0) {
    return -1;
  }
  if (fread(hdr, 1, 30, f) != 30) {
    return -1;
  }
  if (hdr[0] != 'P' || hdr[1] != 'K' || hdr[2] != 0x03 ||
      hdr[3] != 0x04) {
    return -1;
  }
  if (apk_rd16(hdr, 30, 26, &nl) != 0) {
    return -1;
  }
  if (apk_rd16(hdr, 30, 28, &el) != 0) {
    return -1;
  }
  data = (uint64_t)e->local_offset + 30 + nl + el;
  if (data > file_size) {
    return -1;
  }
  *out = data;
  return 0;
}

// Native libs whose data does not start on a 16KB boundary.
// Compressed libs cannot be page-aligned, and an unreadable local
// header is unverifiable, so both count as misaligned.
static void apk_check_alignment(const char *path, uint64_t file_size,
    const ccb_zip_archive *a, ccb_apk_report *r) {
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    return;
  }
  for (size_t i = 0; i < a->count; i++) {
    const ccb_zip_entry *e = &a->entries[i];
    uint64_t data_off = 0;
    int ok = 0;
    if (strncmp(e->name, "lib/", 4) != 0) {
      continue;
    }
    ok = apk_data_offset(f, e, file_size, &data_off) == 0;
    if (!ok || e->method != 0 ||
        data_off % CCB_APK_PAGE_SIZE != 0) {
      apk_push_str(&r->misaligned, &r->nmisaligned,
        &r->misaligned_cap, ccb_xstrdup(e->name));
    }
  }
  fclose(f);
}

// ---------- duplicates ----------

// Entry names that appear more than once, as "name (N)". Each
// name is listed once, at its first occurrence.
static void apk_find_duplicates(const ccb_zip_archive *a,
    ccb_apk_report *r) {
  for (size_t i = 0; i < a->count; i++) {
    size_t count = 0;
    int first = 1;
    for (size_t j = 0; j < a->count; j++) {
      if (strcmp(a->entries[j].name, a->entries[i].name) != 0) {
        continue;
      }
      count++;
      if (j < i) {
        first = 0;
      }
    }
    if (first && count > 1) {
      ccb_str v;
      ccb_str_init(&v);
      ccb_str_appendf(&v, "%s (%zu)", a->entries[i].name, count);
      apk_push_str(&r->duplicates, &r->nduplicates,
        &r->duplicates_cap, ccb_str_steal(&v));
      ccb_str_free(&v);
    }
  }
}

// ---------- dex ----------

// Dex health over all classes*.dex entries, merged across files.
// A read failure or a malformed dex sets dex_error and stops the
// check; an APK with no dex at all is valid (resource-only).
static void apk_check_dex(const ccb_zip_archive *a,
    ccb_apk_report *r) {
  const void **datas = NULL;
  size_t *lens = NULL;
  const char **names = NULL;
  size_t n = 0;
  size_t cap = 0;
  for (size_t i = 0; i < a->count; i++) {
    const ccb_zip_entry *e = &a->entries[i];
    void *data = NULL;
    size_t len = 0;
    if (!apk_is_dex(e->name)) {
      continue;
    }
    if (ccb_zip_read_entry(a, e, &data, &len) != CCB_OK) {
      ccb_str m;
      ccb_str_init(&m);
      ccb_str_appendf(&m, "cannot read dex entry %s", e->name);
      r->dex_error = ccb_str_steal(&m);
      ccb_str_free(&m);
      break;
    }
    // The three arrays grow in lockstep under one cap: grow once
    // when full, then realloc the other two to the same size.
    // (ccb_xgrow doubles on every call, so it cannot be called
    // three times for one growth.)
    if (n == cap) {
      size_t ncap = cap == 0 ? 8 : cap * 2;
      cap = ncap;
      datas = ccb_xrealloc(datas, ncap * sizeof(*datas));
      lens = ccb_xrealloc(lens, ncap * sizeof(*lens));
      names = ccb_xrealloc(names, ncap * sizeof(*names));
    }
    datas[n] = data;
    lens[n] = len;
    names[n] = e->name;
    n++;
  }
  if (r->dex_error == NULL && n > 0) {
    char *err = NULL;
    if (ccb_dexcheck_bytes_many(datas, lens, names, n,
        &r->dex_missing, &r->ndex_missing, &err) != CCB_OK) {
      r->dex_error = err;
    }
  }
  for (size_t i = 0; i < n; i++) {
    free((void *)datas[i]);
  }
  free(datas);
  free(lens);
  free(names);
}

// ---------- report ----------

void ccb_apk_report_free(ccb_apk_report *r) {
  if (r == NULL) {
    return;
  }
  free(r->path);
  free(r->package);
  ccb_free_str_array(r->permissions, r->npermissions);
  free(r->signer);
  ccb_free_str_array(r->misaligned, r->nmisaligned);
  ccb_free_str_array(r->dex_missing, r->ndex_missing);
  free(r->dex_error);
  ccb_free_str_array(r->duplicates, r->nduplicates);
  for (size_t i = 0; i < r->noversized; i++) {
    free(r->oversized[i].name);
  }
  free(r->oversized);
  free(r);
}

int ccb_apk_has_defect(const ccb_apk_report *r) {
  return !r->has_manifest || r->dex_error != NULL ||
      r->ndex_missing > 0 || r->nmisaligned > 0 || r->nduplicates > 0;
}

// Free the report and return an inspect error.
static ccb_status apk_inspect_fail(ccb_apk_report *r,
    ccb_zip_archive *a, char **err_out, const char *msg) {
  if (a != NULL) {
    ccb_zip_close(a);
  }
  ccb_apk_report_free(r);
  *err_out = ccb_xstrdup(msg);
  return CCB_ERR_IO;
}

ccb_status ccb_apk_inspect(const char *path, ccb_apk_report **out,
    char **err_out) {
  struct stat st;
  ccb_apk_report *r = NULL;
  ccb_zip_archive *a = NULL;
  uint64_t sum = 0;
  *out = NULL;
  *err_out = NULL;
  r = ccb_xcalloc(1, sizeof(*r));
  r->path = ccb_xstrdup(path);
  r->min_sdk = -1;
  r->target_sdk = -1;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
    ccb_str m;
    ccb_status rc = CCB_OK;
    ccb_str_init(&m);
    ccb_str_appendf(&m, "cannot read %s", path);
    rc = apk_inspect_fail(r, NULL, err_out, m.buf);
    ccb_str_free(&m);
    return rc;
  }
  r->file_size = (uint64_t)st.st_size;
  if (ccb_zip_open(path, &a) != CCB_OK) {
    ccb_str m;
    ccb_status rc = CCB_OK;
    ccb_str_init(&m);
    ccb_str_appendf(&m, "%s is not a ZIP archive", path);
    rc = apk_inspect_fail(r, NULL, err_out, m.buf);
    ccb_str_free(&m);
    return rc;
  }
  for (size_t i = 0; i < a->count; i++) {
    const ccb_zip_entry *e = &a->entries[i];
    int bucket = apk_bucket(e->name);
    sum += e->comp_size;
    if (bucket == APK_BUCK_DEX) {
      r->dex_bytes += e->comp_size;
      r->dex_count++;
    } else if (bucket == APK_BUCK_RES) {
      r->res_bytes += e->comp_size;
      r->res_count++;
    } else if (bucket == APK_BUCK_LIB) {
      r->lib_bytes += e->comp_size;
      r->lib_count++;
    } else if (bucket == APK_BUCK_ASSET) {
      r->asset_bytes += e->comp_size;
      r->asset_count++;
      if (e->size > CCB_APK_BIG_ASSET) {
        ccb_apk_big *big = NULL;
        if (r->noversized == r->oversized_cap) {
          size_t ncap = r->oversized_cap == 0 ? 8 : r->oversized_cap * 2;
          r->oversized_cap = ncap;
          r->oversized = ccb_xrealloc(r->oversized,
            ncap * sizeof(*r->oversized));
        }
        big = &r->oversized[r->noversized++];
        big->name = ccb_xstrdup(e->name);
        big->bytes = e->size;
      }
    } else {
      r->other_bytes += e->comp_size;
      r->other_count++;
    }
  }
  if (sum > r->file_size) {
    return apk_inspect_fail(r, a, err_out,
      "entry sizes exceed file size");
  }
  r->overhead_bytes = r->file_size - sum;
  r->entries = a->count;
  const ccb_zip_entry *mf = ccb_zip_find(a, "AndroidManifest.xml");
  if (mf != NULL) {
    void *data = NULL;
    size_t len = 0;
    if (ccb_zip_read_entry(a, mf, &data, &len) == CCB_OK) {
      apk_parse_manifest(data, len, r);
      free(data);
    }
  }
  apk_signature_v1(a, r);
  apk_signing_block(path, r->file_size, &r->signed_v2, &r->signed_v3);
  apk_check_alignment(path, r->file_size, a, r);
  apk_check_dex(a, r);
  apk_find_duplicates(a, r);
  ccb_zip_close(a);
  *out = r;
  return CCB_OK;
}
