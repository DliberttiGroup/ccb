// Tests for ccb_apk (APK doctor) and ccb_dexcheck_bytes.
// Builds synthetic APKs with the zip writer: a binary-XML manifest,
// hand-built dex files, aligned/misaligned native libs, an oversized
// asset, v1 signature files, a duplicate-name zip, and a v2 signing
// block. No SDK needed; the CLI half runs when argv[1] is the ccb
// binary (CTest passes $<TARGET_FILE:ccb>).
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_zip.h"
#include "ccb_dexcheck.h"
#include "ccb_apk.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define B(rel) ccb_test_path(dir, rel)

// ---------- growable byte buffer ----------

typedef struct {
  uint8_t *b;
  size_t len;
  size_t cap;
} tbuf;

static void tb_put(tbuf *t, const void *d, size_t n) {
  if (t->len + n > t->cap) {
    t->cap = (t->len + n) * 2 + 64;
    t->b = ccb_xrealloc(t->b, t->cap);
  }
  memcpy(t->b + t->len, d, n);
  t->len += n;
}

static void tb_u8(tbuf *t, uint8_t v) {
  tb_put(t, &v, 1);
}

static void tb_u16(tbuf *t, uint16_t v) {
  uint8_t b[2] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff) };
  tb_put(t, b, 2);
}

static void tb_u32(tbuf *t, uint32_t v) {
  uint8_t b[4] = { (uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff),
    (uint8_t)((v >> 16) & 0xff), (uint8_t)((v >> 24) & 0xff) };
  tb_put(t, b, 4);
}

static void tb_patch_u16(tbuf *t, size_t off, uint16_t v) {
  t->b[off] = (uint8_t)(v & 0xff);
  t->b[off + 1] = (uint8_t)((v >> 8) & 0xff);
}

static void tb_patch_u32(tbuf *t, size_t off, uint32_t v) {
  t->b[off] = (uint8_t)(v & 0xff);
  t->b[off + 1] = (uint8_t)((v >> 8) & 0xff);
  t->b[off + 2] = (uint8_t)((v >> 16) & 0xff);
  t->b[off + 3] = (uint8_t)((v >> 24) & 0xff);
}

// ---------- minimal dex ----------

// Write a little-endian u32 into a raw buffer.
static void put32_at(uint8_t *b, size_t off, uint32_t v) {
  b[off] = (uint8_t)(v & 0xff);
  b[off + 1] = (uint8_t)((v >> 8) & 0xff);
  b[off + 2] = (uint8_t)((v >> 16) & 0xff);
  b[off + 3] = (uint8_t)((v >> 24) & 0xff);
}

// One dex image: one type per string, class_defs for defined[].
// All ids are 0-based string indices. Layout is built directly
// in final order: header, string_ids, string_data, type_ids,
// class_defs.
static uint8_t *make_dex(const char **strings, size_t nstrings,
    const size_t *defined, size_t ndefined, size_t *out_len) {
  size_t str_ids_off = 112;
  size_t str_data_off = 112 + 4 * nstrings;
  size_t data_len = 0;
  size_t type_ids_off = 0;
  size_t class_defs_off = 0;
  size_t total = 0;
  uint8_t *b = NULL;
  size_t at = 0;
  for (size_t i = 0; i < nstrings; i++) {
    data_len += 1 + strlen(strings[i]) + 1;
  }
  type_ids_off = str_data_off + data_len;
  class_defs_off = type_ids_off + 4 * nstrings;
  total = class_defs_off + 32 * ndefined;
  b = ccb_xcalloc(total == 0 ? 1 : total, 1);
  memcpy(b, "dex\n035\0", 8);
  put32_at(b, 32, (uint32_t)total); // file_size
  put32_at(b, 36, 112); // header_size
  put32_at(b, 40, 0x12345678); // endian_tag
  put32_at(b, 56, (uint32_t)nstrings); // string_ids_size
  put32_at(b, 60, (uint32_t)str_ids_off);
  put32_at(b, 64, (uint32_t)nstrings); // type_ids_size
  put32_at(b, 68, (uint32_t)type_ids_off);
  put32_at(b, 96, (uint32_t)ndefined); // class_defs_size
  put32_at(b, 100, (uint32_t)class_defs_off);
  put32_at(b, 104, (uint32_t)(total - str_ids_off)); // data_size
  put32_at(b, 108, (uint32_t)str_ids_off); // data_off
  at = str_data_off;
  for (size_t i = 0; i < nstrings; i++) {
    size_t slen = strlen(strings[i]);
    put32_at(b, str_ids_off + 4 * i, (uint32_t)at);
    b[at++] = (uint8_t)slen; // ULEB128, one byte: test strings are short
    memcpy(b + at, strings[i], slen);
    at += slen;
    b[at++] = 0;
  }
  for (size_t i = 0; i < nstrings; i++) {
    put32_at(b, type_ids_off + 4 * i, (uint32_t)i);
  }
  for (size_t i = 0; i < ndefined; i++) {
    size_t off = class_defs_off + 32 * i;
    put32_at(b, off, (uint32_t)defined[i]); // class_idx
    put32_at(b, off + 4, 1); // access_flags
    put32_at(b, off + 8, 0xffffffffu); // superclass_idx: none
    put32_at(b, off + 12, 0); // interfaces_off
    put32_at(b, off + 16, 0xffffffffu); // source_file_idx: none
    put32_at(b, off + 20, 0); // annotations_off
    put32_at(b, off + 24, 0); // class_data_off
    put32_at(b, off + 28, 0); // static_values_off
  }
  *out_len = total;
  return b;
}

// ---------- minimal binary-XML manifest ----------

static const char *axml_strings[] = {
  "manifest", // 0
  "package", // 1
  "com.example.hello", // 2
  "uses-sdk", // 3
  "http://schemas.android.com/apk/res/android", // 4
  "minSdkVersion", // 5
  "targetSdkVersion", // 6
  "uses-permission", // 7
  "name", // 8
  "android.permission.INTERNET", // 9
  "android.permission.ACCESS_NETWORK_STATE", // 10
};

static void ax_start(tbuf *t, size_t *chunk_out, uint32_t ns,
    uint32_t name) {
  *chunk_out = t->len;
  tb_u16(t, 0x0102);
  tb_u16(t, 16);
  tb_u32(t, 0); // size, patched by ax_start_end
  tb_u32(t, 1); // lineNumber
  tb_u32(t, 0xffffffffu); // comment
  tb_u32(t, ns);
  tb_u32(t, name);
  tb_u16(t, 20); // attributeStart: relative to the attrExt struct
  tb_u16(t, 20); // attributeSize
  tb_u16(t, 0); // attributeCount, patched by ax_start_end
  tb_u16(t, 0); // idIndex
  tb_u16(t, 0); // classIndex
  tb_u16(t, 0); // styleIndex
}

static void ax_attr(tbuf *t, uint32_t ns, uint32_t name, uint32_t raw,
    uint8_t dtype, uint32_t data) {
  tb_u32(t, ns);
  tb_u32(t, name);
  tb_u32(t, raw);
  tb_u16(t, 8); // value size
  tb_u8(t, 0); // res0
  tb_u8(t, dtype);
  tb_u32(t, data);
}

static void ax_start_end(tbuf *t, size_t chunk, uint16_t count) {
  tb_patch_u32(t, chunk + 4, (uint32_t)(t->len - chunk));
  tb_patch_u16(t, chunk + 28, count);
}

static void ax_end(tbuf *t, uint32_t ns, uint32_t name) {
  tb_u16(t, 0x0103);
  tb_u16(t, 16);
  tb_u32(t, 24);
  tb_u32(t, 1);
  tb_u32(t, 0xffffffffu);
  tb_u32(t, ns);
  tb_u32(t, name);
}

static uint8_t *make_axml(size_t *out_len) {
  tbuf pool;
  tbuf t;
  size_t nstrings = CCB_ARRAY_LEN(axml_strings);
  size_t strings_start = 28 + 4 * nstrings;
  size_t *offs = ccb_xcalloc(nstrings, sizeof(*offs));
  size_t at = 0;
  memset(&pool, 0, sizeof(pool));
  memset(&t, 0, sizeof(t));
  // String pool chunk.
  tb_u16(&pool, 0x0001);
  tb_u16(&pool, 28);
  tb_u32(&pool, 0); // size, patched below
  tb_u32(&pool, (uint32_t)nstrings);
  tb_u32(&pool, 0); // styleCount
  tb_u32(&pool, 0x100); // flags: UTF-8
  tb_u32(&pool, (uint32_t)strings_start);
  tb_u32(&pool, 0); // stylesStart
  for (size_t i = 0; i < nstrings; i++) {
    tb_u32(&pool, 0); // offset, patched below
  }
  for (size_t i = 0; i < nstrings; i++) {
    size_t slen = strlen(axml_strings[i]);
    offs[i] = at;
    tb_u8(&pool, (uint8_t)slen); // UTF-16 length
    tb_u8(&pool, (uint8_t)slen); // UTF-8 length
    tb_put(&pool, axml_strings[i], slen);
    tb_u8(&pool, 0);
    at = pool.len - strings_start;
  }
  for (size_t i = 0; i < nstrings; i++) {
    tb_patch_u32(&pool, 28 + 4 * i, (uint32_t)offs[i]);
  }
  tb_patch_u32(&pool, 4, (uint32_t)pool.len);
  free(offs);
  // File header + pool + elements.
  tb_u16(&t, 0x0003);
  tb_u16(&t, 8);
  tb_u32(&t, 0); // size, patched below
  tb_put(&t, pool.b, pool.len);
  free(pool.b);
  size_t chunk = 0;
  ax_start(&t, &chunk, 0xffffffffu, 0); // <manifest>
  ax_attr(&t, 0xffffffffu, 1, 2, 0x03, 2); // package="com.example.hello"
  ax_start_end(&t, chunk, 1);
  ax_start(&t, &chunk, 0xffffffffu, 3); // <uses-sdk>
  ax_attr(&t, 4, 5, 0xffffffffu, 0x10, 26); // minSdkVersion 26
  ax_attr(&t, 4, 6, 0xffffffffu, 0x10, 35); // targetSdkVersion 35
  ax_start_end(&t, chunk, 2);
  ax_end(&t, 0xffffffffu, 3);
  ax_start(&t, &chunk, 0xffffffffu, 7); // <uses-permission>
  ax_attr(&t, 4, 8, 9, 0x03, 9);
  ax_start_end(&t, chunk, 1);
  ax_end(&t, 0xffffffffu, 7);
  ax_start(&t, &chunk, 0xffffffffu, 7); // <uses-permission>
  ax_attr(&t, 4, 8, 10, 0x03, 10);
  ax_start_end(&t, chunk, 1);
  ax_end(&t, 0xffffffffu, 7);
  ax_end(&t, 0xffffffffu, 0); // </manifest>
  tb_patch_u32(&t, 4, (uint32_t)t.len);
  *out_len = t.len;
  return t.b;
}

// ---------- APK builders ----------

// Pad bytes that put the lib data offset on a 16KB boundary.
// before is the offset of the pad entry's local header.
static size_t align_pad(size_t before, size_t pad_name_len,
    size_t lib_name_len) {
  size_t base = before + 30 + pad_name_len + 30 + lib_name_len;
  return (CCB_APK_PAGE_SIZE - (base % CCB_APK_PAGE_SIZE)) %
      CCB_APK_PAGE_SIZE;
}

// Standard fixture APK: manifest, dex, icon, pad, lib, big asset,
// strings, v1 signature files. pad_align 1 aligns the lib.
// Returns the file size.
static uint64_t build_apk(const char *path, int pad_align,
    const uint8_t *dex, size_t dex_len) {
  size_t axml_len = 0;
  uint8_t *axml = make_axml(&axml_len);
  size_t off = 0;
  size_t pad = 0;
  uint8_t *big = NULL;
  uint8_t lib[100];
  uint8_t padbuf[CCB_APK_PAGE_SIZE];
  ccb_zip_writer w;
  struct stat st;
  memset(lib, 0x7f, sizeof(lib));
  memset(padbuf, 0, sizeof(padbuf));
  off += 30 + strlen("AndroidManifest.xml") + axml_len;
  off += 30 + strlen("classes.dex") + dex_len;
  off += 30 + strlen("res/drawable/icon.png") + 4;
  pad = pad_align ? align_pad(off, strlen("assets/pad.bin"),
    strlen("lib/arm64-v8a/libx.so")) : 0;
  big = ccb_xcalloc(2u * 1024u * 1024u, 1);
  CHECK(ccb_zip_writer_init(&w, path) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "AndroidManifest.xml", axml,
    axml_len) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "classes.dex", dex, dex_len) ==
    CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "res/drawable/icon.png", "PNG!",
    4) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "assets/pad.bin", padbuf, pad) ==
    CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "lib/arm64-v8a/libx.so", lib,
    sizeof(lib)) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "assets/big.bin", big,
    2u * 1024u * 1024u) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "res/values/strings.xml",
    "<resources/>\n", 14) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "META-INF/MANIFEST.MF",
    "Manifest-Version: 1.0\n", 22) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "META-INF/CERT.SF",
    "Signature-Version: 1.0\n", 23) == CCB_OK);
  CHECK(ccb_zip_writer_add_data(&w, "META-INF/CERT.RSA", "x", 1) ==
    CCB_OK);
  CHECK(ccb_zip_writer_finish(&w) == CCB_OK);
  free(axml);
  free(big);
  CHECK(stat(path, &st) == 0);
  return (uint64_t)st.st_size;
}

// Write one stored entry (local header + data) to f.
static void dup_entry(FILE *f, const char *name, const char *data,
    size_t len, long *off_out) {
  uint32_t crc = ccb_zip_crc32(data, len);
  uint8_t hdr[30];
  *off_out = ftell(f);
  memset(hdr, 0, sizeof(hdr));
  put32_at(hdr, 0, 0x04034b50);
  put32_at(hdr, 4, 20);
  put32_at(hdr, 14, crc);
  put32_at(hdr, 18, (uint32_t)len);
  put32_at(hdr, 22, (uint32_t)len);
  hdr[26] = (uint8_t)strlen(name);
  fwrite(hdr, 1, 30, f);
  fwrite(name, 1, strlen(name), f);
  fwrite(data, 1, len, f);
}

// A zip with two entries sharing one name: the writer rejects
// duplicates, so this is built by hand.
static void write_dup_zip(const char *path) {
  FILE *f = fopen(path, "wb");
  long off1 = 0;
  long off2 = 0;
  long cd = 0;
  CHECK(f != NULL);
  dup_entry(f, "dup.txt", "one", 3, &off1);
  dup_entry(f, "dup.txt", "two", 3, &off2);
  cd = ftell(f);
  uint8_t hdr[46];
  const struct {
    long off;
    const char *data;
  } entries[] = {
    { off1, "one" },
    { off2, "two" },
  };
  for (size_t i = 0; i < 2; i++) {
    uint32_t crc = ccb_zip_crc32(entries[i].data, 3);
    memset(hdr, 0, sizeof(hdr));
    put32_at(hdr, 0, 0x02014b50);
    put32_at(hdr, 4, 0x031e);
    put32_at(hdr, 6, 20);
    put32_at(hdr, 16, crc);
    put32_at(hdr, 20, 3);
    put32_at(hdr, 24, 3);
    hdr[28] = 7; // name length
    put32_at(hdr, 38, 0100644u << 16);
    put32_at(hdr, 42, (uint32_t)entries[i].off);
    fwrite(hdr, 1, 46, f);
    fwrite("dup.txt", 1, 7, f);
  }
  uint8_t eocd[22];
  memset(eocd, 0, sizeof(eocd));
  put32_at(eocd, 0, 0x06054b50);
  eocd[8] = 2;
  eocd[10] = 2;
  put32_at(eocd, 12, (uint32_t)(ftell(f) - cd));
  put32_at(eocd, 16, (uint32_t)cd);
  fwrite(eocd, 1, 22, f);
  fclose(f);
}

// Insert a minimal v2 signing block before the central directory
// of the APK at path, patching the EOCD cd_offset.
static void insert_v2_block(const char *path) {
  char *data = NULL;
  size_t len = 0;
  CHECK(ccb_read_file(path, &data, &len) == CCB_OK);
  long eocd = -1;
  for (long i = (long)len - 22; i >= 0; i--) {
    uint32_t v = (uint32_t)(uint8_t)data[i] |
        ((uint32_t)(uint8_t)data[i + 1] << 8) |
        ((uint32_t)(uint8_t)data[i + 2] << 16) |
        ((uint32_t)(uint8_t)data[i + 3] << 24);
    if (v == 0x06054b50) {
      eocd = i;
      break;
    }
  }
  CHECK(eocd >= 0);
  uint32_t cd = (uint32_t)(uint8_t)data[eocd + 16] |
      ((uint32_t)(uint8_t)data[eocd + 17] << 8) |
      ((uint32_t)(uint8_t)data[eocd + 18] << 16) |
      ((uint32_t)(uint8_t)data[eocd + 19] << 24);
  uint8_t block[44];
  memset(block, 0, sizeof(block));
  put32_at(block, 0, 36); // block size (excludes leading size field)
  put32_at(block, 8, 4); // pair length
  put32_at(block, 16, 0x7109871a); // v2 id
  put32_at(block, 20, 36); // trailing size
  memcpy(block + 28, "APK Sig Block 42", 16);
  char *out = ccb_xmalloc(len + sizeof(block));
  memcpy(out, data, cd);
  memcpy(out + cd, block, sizeof(block));
  memcpy(out + cd + sizeof(block), data + cd, len - cd);
  // Patch the EOCD cd_offset in the shifted tail.
  size_t eocd2 = (size_t)eocd + sizeof(block);
  put32_at((uint8_t *)out, eocd2 + 16, cd + (uint32_t)sizeof(block));
  CHECK(ccb_write_file(path, out, len + sizeof(block)) == CCB_OK);
  free(out);
  free(data);
}

static char *find_binary(int argc, char **argv) {
  if (argc > 1 && argv[1] != NULL && access(argv[1], X_OK) == 0) {
    char resolved[4096];
    if (realpath(argv[1], resolved) != NULL) {
      return ccb_xstrdup(resolved);
    }
    return ccb_xstrdup(argv[1]);
  }
  return NULL;
}

int main(int argc, char **argv) {
  char dir[256];
  ccb_test_tmpdir(dir, sizeof dir, "apk");

  // dex bytes API: empty dex, malformed dex, missing class, merge.
  {
    size_t len = 0;
    uint8_t *empty = make_dex(NULL, 0, NULL, 0, &len);
    char **missing = NULL;
    size_t nmissing = 0;
    char *err = NULL;
    CHECK(ccb_dexcheck_bytes(empty, len, "classes.dex", &missing,
      &nmissing, &err) == CCB_OK);
    CHECK(nmissing == 0 && err == NULL);
    ccb_free_str_array(missing, nmissing);
    free(empty);
    static const char bad[] = "not a dex file";
    CHECK(ccb_dexcheck_bytes(bad, sizeof(bad) - 1, "classes.dex",
      &missing, &nmissing, &err) != CCB_OK);
    CHECK(err != NULL);
    free(err);
    const char *strs[] = { "Lcom/example/Foo;", "Lcom/example/Bar;" };
    size_t def0[] = { 0 };
    uint8_t *dex = make_dex(strs, 2, def0, 1, &len);
    CHECK(ccb_dexcheck_bytes(dex, len, "classes.dex", &missing,
      &nmissing, &err) == CCB_OK);
    CHECK(nmissing == 1);
    CHECK(missing != NULL && strcmp(missing[0], "com.example.Bar") == 0);
    ccb_free_str_array(missing, nmissing);
    const char *strs2[] = { "Lcom/example/Bar;" };
    size_t def1[] = { 0 };
    size_t len2 = 0;
    uint8_t *dex2 = make_dex(strs2, 1, def1, 1, &len2);
    const void *datas[] = { dex, dex2 };
    size_t lens[] = { len, len2 };
    const char *names[] = { "classes.dex", "classes2.dex" };
    CHECK(ccb_dexcheck_bytes_many(datas, lens, names, 2, &missing,
      &nmissing, &err) == CCB_OK);
    CHECK(nmissing == 0);
    ccb_free_str_array(missing, nmissing);
    free(dex);
    free(dex2);
  }

  // Aligned fixture APK: full report, numbers add up, no defects.
  size_t dex_len = 0;
  uint8_t *empty_dex = make_dex(NULL, 0, NULL, 0, &dex_len);
  uint64_t fsize = build_apk(B("good.apk"), 1, empty_dex, dex_len);
  free(empty_dex);
  ccb_apk_report *r = NULL;
  char *err = NULL;
  CHECK(ccb_apk_inspect(B("good.apk"), &r, &err) == CCB_OK);
  CHECK(err == NULL);
  CHECK(r->file_size == fsize);
  CHECK(r->entries == 10);
  CHECK(r->dex_bytes + r->res_bytes + r->lib_bytes + r->asset_bytes +
      r->other_bytes + r->overhead_bytes == r->file_size);
  CHECK(r->dex_count == 1 && r->lib_count == 1);
  CHECK(r->has_manifest);
  CHECK(r->package != NULL);
  CHECK_STR_EQ(r->package, "com.example.hello");
  CHECK(r->min_sdk == 26 && r->target_sdk == 35);
  CHECK(r->npermissions == 2);
  CHECK_STR_EQ(r->permissions[0], "android.permission.INTERNET");
  CHECK_STR_EQ(r->permissions[1],
    "android.permission.ACCESS_NETWORK_STATE");
  CHECK(r->signed_v1 && !r->signed_v2 && !r->signed_v3);
  CHECK(r->signer == NULL);
  CHECK(r->nmisaligned == 0);
  CHECK(r->dex_error == NULL && r->ndex_missing == 0);
  CHECK(r->nduplicates == 0);
  CHECK(r->noversized == 1);
  CHECK_STR_EQ(r->oversized[0].name, "assets/big.bin");
  CHECK(r->oversized[0].bytes == 2u * 1024u * 1024u);
  CHECK(!ccb_apk_has_defect(r));
  ccb_apk_report_free(r);

  // v2 block: same APK, signing block inserted.
  {
    uint64_t fsize2 = 0;
    size_t dlen = 0;
    uint8_t *d = make_dex(NULL, 0, NULL, 0, &dlen);
    fsize2 = build_apk(B("v2.apk"), 1, d, dlen);
    free(d);
    insert_v2_block(B("v2.apk"));
    CHECK(ccb_apk_inspect(B("v2.apk"), &r, &err) == CCB_OK);
    CHECK(r->signed_v2 && !r->signed_v3);
    CHECK(r->signed_v1);
    CHECK(r->file_size == fsize2 + 44);
    CHECK(r->dex_bytes + r->res_bytes + r->lib_bytes + r->asset_bytes +
        r->other_bytes + r->overhead_bytes == r->file_size);
    CHECK(!ccb_apk_has_defect(r));
    ccb_apk_report_free(r);
  }

  // Misaligned lib: same APK without the pad.
  {
    size_t dlen = 0;
    uint8_t *d = make_dex(NULL, 0, NULL, 0, &dlen);
    build_apk(B("bad-align.apk"), 0, d, dlen);
    free(d);
    CHECK(ccb_apk_inspect(B("bad-align.apk"), &r, &err) == CCB_OK);
    CHECK(r->nmisaligned == 1);
    CHECK_STR_EQ(r->misaligned[0], "lib/arm64-v8a/libx.so");
    CHECK(ccb_apk_has_defect(r));
    ccb_apk_report_free(r);
  }

  // Missing dex class through the APK path.
  {
    const char *strs[] = { "Lcom/example/Foo;", "Lcom/example/Bar;" };
    size_t def0[] = { 0 };
    size_t dlen = 0;
    uint8_t *d = make_dex(strs, 2, def0, 1, &dlen);
    build_apk(B("missing.apk"), 1, d, dlen);
    free(d);
    CHECK(ccb_apk_inspect(B("missing.apk"), &r, &err) == CCB_OK);
    CHECK(r->ndex_missing == 1);
    CHECK_STR_EQ(r->dex_missing[0], "com.example.Bar");
    CHECK(ccb_apk_has_defect(r));
    ccb_apk_report_free(r);
  }

  // No manifest: valid zip, defective report.
  {
    ccb_zip_writer w;
    CHECK(ccb_zip_writer_init(&w, B("nomanifest.apk")) == CCB_OK);
    CHECK(ccb_zip_writer_add_data(&w, "assets/x.txt", "x", 1) ==
      CCB_OK);
    CHECK(ccb_zip_writer_finish(&w) == CCB_OK);
    CHECK(ccb_apk_inspect(B("nomanifest.apk"), &r, &err) == CCB_OK);
    CHECK(!r->has_manifest && r->package == NULL);
    CHECK(r->dex_count == 0 && r->dex_error == NULL);
    CHECK(ccb_apk_has_defect(r));
    ccb_apk_report_free(r);
  }

  // Duplicate entry names, built by hand.
  write_dup_zip(B("dup.apk"));
  CHECK(ccb_apk_inspect(B("dup.apk"), &r, &err) == CCB_OK);
  CHECK(r->nduplicates == 1);
  CHECK_STR_EQ(r->duplicates[0], "dup.txt (2)");
  CHECK(ccb_apk_has_defect(r));
  ccb_apk_report_free(r);

  // Not a zip at all.
  CHECK(ccb_write_file(B("notzip.apk"), "hello", 5) == CCB_OK);
  CHECK(ccb_apk_inspect(B("notzip.apk"), &r, &err) != CCB_OK);
  CHECK(err != NULL);
  free(err);

  // CLI half, only when the binary is passed.
  char *bin = find_binary(argc, argv);
  if (bin != NULL) {
    ccb_proc_result res;
    char *args[] = { bin, "apk", B("good.apk"), NULL };
    CHECK(ccb_proc_run(args, dir, NULL, &res) == CCB_OK);
    CHECK(res.exit_code == 0);
    CHECK(ccb_test_contains(res.out, "com.example.hello"));
    CHECK(ccb_test_contains(res.out, "signed (v1)"));
    ccb_proc_result_free(&res);
    char *jargs[] = { bin, "apk", "--json", B("good.apk"), NULL };
    CHECK(ccb_proc_run(jargs, dir, NULL, &res) == CCB_OK);
    CHECK(res.exit_code == 0);
    CHECK(ccb_test_contains(res.out, "\"event\":\"apk\""));
    CHECK(ccb_test_contains(res.out, "\"min_sdk\":26"));
    CHECK(ccb_test_contains(res.out, "\"signed\":true"));
    ccb_proc_result_free(&res);
    char *bargs[] = { bin, "apk", B("bad-align.apk"), NULL };
    CHECK(ccb_proc_run(bargs, dir, NULL, &res) == CCB_OK);
    CHECK(res.exit_code == 1);
    CHECK(ccb_test_contains(res.out, "misaligned"));
    ccb_proc_result_free(&res);
    char *nargs[] = { bin, "apk", NULL };
    CHECK(ccb_proc_run(nargs, dir, NULL, &res) == CCB_OK);
    CHECK(res.exit_code == 2);
    ccb_proc_result_free(&res);
    char *margs[] = { bin, "apk", B("nope.apk"), NULL };
    CHECK(ccb_proc_run(margs, dir, NULL, &res) == CCB_OK);
    CHECK(res.exit_code == 2);
    ccb_proc_result_free(&res);
    free(bin);
  }

  ccb_remove_recursive(dir);
  TEST_MAIN_END();
}
