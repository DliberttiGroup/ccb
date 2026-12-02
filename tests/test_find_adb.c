// Tests for ccb_find_adb: the ~/Android/Sdk default-home fallback.
// With no config, no ANDROID_HOME/ANDROID_SDK_ROOT/CCB_ADB, and adb
// not on PATH, find_adb must still find the adb that `ccb setup`
// installed into its default home. The fixture adbs are fake shell
// scripts that exit 0, so no real Android SDK is required.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_str.h"
#include "ccb_diag.h"
#include "ccb_config.h"
#include "ccb_cli_internal.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char BASE[256];
#define B(rel) ccb_test_path(BASE, rel)

static void write_text(const char *path, const char *text) {
  CHECK(ccb_write_file(path, text, strlen(text)) == CCB_OK);
}

static void write_script(const char *path, const char *body) {
  write_text(path, body);
  CHECK(chmod(path, 0755) == 0);
}

static char *saved_env(const char *name) {
  const char *v = getenv(name);
  return v == NULL ? NULL : ccb_xstrdup(v);
}

static void restore_env(const char *name, char *saved) {
  if (saved != NULL) {
    setenv(name, saved, 1);
  } else {
    unsetenv(name);
  }
  free(saved);
}

static void set_env(const char *name, const char *value) {
  if (value == NULL) {
    unsetenv(name);
  } else {
    setenv(name, value, 1);
  }
}

static int has_code(ccb_diag_list *d, const char *code) {
  for (size_t i = 0; i < d->count; i++) {
    if (strcmp(d->items[i].code, code) == 0) {
      return 1;
    }
  }
  return 0;
}

// Clear every input find_adb reads, then set only what the case needs.
static void clear_inputs(void) {
  set_env("ANDROID_HOME", NULL);
  set_env("ANDROID_SDK_ROOT", NULL);
  set_env("CCB_ADB", NULL);
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  ccb_test_tmpdir(BASE, sizeof BASE, "find_adb");
  char *save_home = saved_env("HOME");
  char *save_android_home = saved_env("ANDROID_HOME");
  char *save_android_root = saved_env("ANDROID_SDK_ROOT");
  char *save_ccb_adb = saved_env("CCB_ADB");
  char *save_path = saved_env("PATH");

  ccb_remove_recursive(BASE);
  CHECK(ccb_mkdir_p(B("home/Android/Sdk/platform-tools")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("sdk2/platform-tools")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("sdk3/platform-tools")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("pathbin")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("emptyhome")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("emptybin")) == CCB_OK);
  write_script(B("home/Android/Sdk/platform-tools/adb"), "#!/bin/sh\nexit 0\n");
  write_script(B("sdk2/platform-tools/adb"), "#!/bin/sh\nexit 0\n");
  write_script(B("sdk3/platform-tools/adb"), "#!/bin/sh\nexit 0\n");
  write_script(B("pathbin/adb"), "#!/bin/sh\nexit 0\n");

  // Default home: no config, no env vars, adb not on PATH.
  {
    clear_inputs();
    set_env("HOME", B("home"));
    set_env("PATH", "/usr/bin:/bin");
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("home/Android/Sdk/platform-tools/adb"));
    CHECK(diags.count == 0);
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // ANDROID_HOME beats the default home.
  {
    clear_inputs();
    set_env("HOME", B("home"));
    set_env("ANDROID_HOME", B("sdk2"));
    set_env("PATH", "/usr/bin:/bin");
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("sdk2/platform-tools/adb"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // ANDROID_SDK_ROOT beats the default home.
  {
    clear_inputs();
    set_env("HOME", B("home"));
    set_env("ANDROID_SDK_ROOT", B("sdk2"));
    set_env("PATH", "/usr/bin:/bin");
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("sdk2/platform-tools/adb"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // Config [sdk] home beats env.
  {
    clear_inputs();
    set_env("HOME", B("home"));
    set_env("ANDROID_HOME", B("sdk2"));
    set_env("PATH", "/usr/bin:/bin");
    ccb_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.sdk_home = B("sdk3");
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(&cfg, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("sdk3/platform-tools/adb"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // PATH fallback: no SDK home anywhere.
  {
    clear_inputs();
    set_env("HOME", B("emptyhome"));
    ccb_str path;
    ccb_str_init(&path);
    ccb_str_append(&path, B("pathbin"));
    ccb_str_append(&path, ":/usr/bin:/bin");
    set_env("PATH", path.buf);
    ccb_str_free(&path);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("pathbin/adb"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // Unrunnable default-home adb falls through to the PATH copy.
  {
    clear_inputs();
    CHECK(chmod(B("home/Android/Sdk/platform-tools/adb"), 0644) == 0);
    set_env("HOME", B("home"));
    ccb_str path;
    ccb_str_init(&path);
    ccb_str_append(&path, B("pathbin"));
    ccb_str_append(&path, ":/usr/bin:/bin");
    set_env("PATH", path.buf);
    ccb_str_free(&path);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb != NULL);
    CHECK_STR_EQ(adb, B("pathbin/adb"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // Explicit override that is missing: NULL + CCB-E2009, no fallback.
  {
    clear_inputs();
    set_env("HOME", B("home"));
    set_env("CCB_ADB", B("no-such-adb"));
    set_env("PATH", "/usr/bin:/bin");
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb == NULL);
    CHECK(has_code(&diags, "CCB-E2009"));
    free(adb);
    ccb_diag_list_free(&diags);
  }

  // Nothing anywhere: NULL, no diagnostic.
  {
    clear_inputs();
    set_env("HOME", B("emptyhome"));
    set_env("PATH", B("emptybin"));
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *adb = ccb_find_adb(NULL, &diags);
    CHECK(adb == NULL);
    CHECK(diags.count == 0);
    free(adb);
    ccb_diag_list_free(&diags);
  }

  restore_env("HOME", save_home);
  restore_env("ANDROID_HOME", save_android_home);
  restore_env("ANDROID_SDK_ROOT", save_android_root);
  restore_env("CCB_ADB", save_ccb_adb);
  restore_env("PATH", save_path);
  ccb_remove_recursive(BASE);
  TEST_MAIN_END();
}
