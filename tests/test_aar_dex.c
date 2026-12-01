// Tests for the per-AAR dex cache key (opt-dex / opt-cache):
// ccb_aar_dex_key must cover the AAR bytes, min-api, and
// build-tools version: same inputs give the same key, changing any
// one input changes the key, and an unreadable AAR gives NULL.
// Pure: no toolchain, fast.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_pipeline_internal.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char BASE[256];
#define B(rel) ccb_test_path(BASE, rel)

static void write_text(const char *path, const char *text) {
  CHECK(ccb_write_file(path, text, strlen(text)) == CCB_OK);
}

int main(void) {
  ccb_test_tmpdir(BASE, sizeof BASE, "aardex");
  write_text(B("one.aar"), "aar bytes one");
  write_text(B("two.aar"), "aar bytes two");
  // Same bytes, different path: the key is content-addressed, so
  // the path itself must not change it.
  write_text(B("copy.aar"), "aar bytes one");

  char *k1 = ccb_aar_dex_key(B("one.aar"), 26, "35.0.0");
  char *k1b = ccb_aar_dex_key(B("one.aar"), 26, "35.0.0");
  char *kcopy = ccb_aar_dex_key(B("copy.aar"), 26, "35.0.0");
  char *k2 = ccb_aar_dex_key(B("two.aar"), 26, "35.0.0");
  char *kmin = ccb_aar_dex_key(B("one.aar"), 24, "35.0.0");
  char *kbt = ccb_aar_dex_key(B("one.aar"), 26, "36.0.0");
  CHECK(k1 != NULL);
  CHECK(k1b != NULL);
  CHECK(kcopy != NULL);
  CHECK(k2 != NULL);
  CHECK(kmin != NULL);
  CHECK(kbt != NULL);
  if (k1 != NULL && k1b != NULL) {
    CHECK_STR_EQ(k1, k1b);
  }
  if (k1 != NULL && kcopy != NULL) {
    CHECK_STR_EQ(k1, kcopy);
  }
  if (k1 != NULL && k2 != NULL) {
    CHECK(strcmp(k1, k2) != 0);
  }
  if (k1 != NULL && kmin != NULL) {
    CHECK(strcmp(k1, kmin) != 0);
  }
  if (k1 != NULL && kbt != NULL) {
    CHECK(strcmp(k1, kbt) != 0);
  }
  // One changed byte changes the key: a stale hit on edited AAR
  // bytes is impossible.
  write_text(B("one.aar"), "aar bytes onf");
  char *k1c = ccb_aar_dex_key(B("one.aar"), 26, "35.0.0");
  CHECK(k1c != NULL);
  if (k1 != NULL && k1c != NULL) {
    CHECK(strcmp(k1, k1c) != 0);
  }
  // An unreadable AAR has no key: the caller falls back to the jar.
  CHECK(ccb_aar_dex_key(B("missing.aar"), 26, "35.0.0") == NULL);
  free(k1);
  free(k1b);
  free(kcopy);
  free(k2);
  free(kmin);
  free(kbt);
  free(k1c);
  ccb_remove_recursive(BASE);
  TEST_MAIN_END();
}
