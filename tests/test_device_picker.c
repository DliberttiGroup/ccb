// Tests for device selection: `adb devices` parsing, menu choice
// parsing, the default/temporary preference rule, the state files,
// the non-TTY picker (it must fail fast, never prompt), and the
// `ccb device` subcommand. The interactive menu keystrokes are not
// CI-testable; the logic around them is. Takes the ccb binary as
// argv[1] (CTest passes $<TARGET_FILE:ccb>) for the CLI checks;
// without it, the CLI checks are skipped.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_str.h"
#include "ccb_diag.h"
#include "ccb_proc.h"
#include "ccb_cli_internal.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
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

static const char *diag_message(ccb_diag_list *d, const char *code) {
  for (size_t i = 0; i < d->count; i++) {
    if (strcmp(d->items[i].code, code) == 0) {
      return d->items[i].message;
    }
  }
  return NULL;
}

static const char *diag_suggestion(ccb_diag_list *d, const char *code) {
  for (size_t i = 0; i < d->count; i++) {
    if (strcmp(d->items[i].code, code) == 0) {
      return d->items[i].suggestion;
    }
  }
  return NULL;
}

// Fake adb: prints the given device lines for `devices -l`, exits 0
// for anything else (including `version`, which find_adb probes).
// The lines use spaces, like real `adb devices -l` (plain
// `adb devices` uses a tab; both separators must parse).
// serial2 NULL means one device. An offline line is always added
// to prove it is filtered out.
static void write_fake_adb(const char *path, const char *serial1,
    const char *serial2) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "#!/bin/sh\nif [ \"$1\" = \"devices\" ]; then\n");
  ccb_str_append(&s, "printf 'List of devices attached\\n");
  ccb_str_appendf(&s,
    "%s    device product:panther model:Pixel_7_Pro device:panther transport_id:1\\n",
    serial1);
  if (serial2 != NULL) {
    ccb_str_appendf(&s,
      "%s device product:panther model:Pixel_7_Pro device:panther transport_id:2\\n",
      serial2);
  }
  ccb_str_append(&s, "deadbeef\\toffline\\n'\nfi\nexit 0\n");
  write_script(path, s.buf);
  ccb_str_free(&s);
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

static int run_ccb(const char *ccb, char *const args[], ccb_proc_result *r) {
  char *argv[8];
  int i = 0;
  argv[i++] = (char *)ccb;
  for (int j = 0; args[j] != NULL && i < 7; j++) {
    argv[i++] = args[j];
  }
  argv[i] = NULL;
  return ccb_proc_run(argv, NULL, NULL, r) == CCB_OK;
}

static int str_contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

#define DEV_MDNS "adb-28021FDH300395-DstkFo._adb-tls-connect._tcp"
#define DEV_TCP "100.115.6.50:35773"

// Every attempt makes exactly one install call, never an uninstall or retry.
static void check_install_call(const char *serial) {
  ccb_str expected;
  ccb_str_init(&expected);
  ccb_str_append(&expected, "CALL\n");
  if (serial != NULL) {
    ccb_str_appendf(&expected, "-s\n%s\n", serial);
  }
  ccb_str_appendf(&expected, "install\n-r\n%s\n", B("build/outputs/debug/app.apk"));
  char *call = ccb_test_try_read(B("adb-call"));
  CHECK(call != NULL);
  if (call != NULL) {
    CHECK_STR_EQ(call, expected.buf);
  }
  free(call);
  ccb_str_free(&expected);
  write_text(B("adb-call"), "");
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof BASE, "device_picker");
  char *save_home = saved_env("HOME");
  char *save_xdg_config = saved_env("XDG_CONFIG_HOME");
  char *save_xdg_state = saved_env("XDG_STATE_HOME");
  char *save_android_home = saved_env("ANDROID_HOME");
  char *save_android_root = saved_env("ANDROID_SDK_ROOT");
  char *save_ccb_adb = saved_env("CCB_ADB");
  char *save_serial = saved_env("ANDROID_SERIAL");

  // The picker must never prompt in tests: stdin is /dev/null, so
  // any prompt reads EOF instead of hanging.
  CHECK(freopen("/dev/null", "r", stdin) != NULL);

  ccb_remove_recursive(BASE);
  CHECK(ccb_mkdir_p(B("home")) == CCB_OK);
  set_env("HOME", B("home"));
  set_env("XDG_CONFIG_HOME", NULL);
  set_env("XDG_STATE_HOME", NULL);
  set_env("ANDROID_HOME", NULL);
  set_env("ANDROID_SDK_ROOT", NULL);
  set_env("CCB_ADB", NULL);
  set_env("ANDROID_SERIAL", NULL);

  // --- `adb devices` parsing ---
  {
    ccb_adb_device *devices = NULL;
    size_t n = ccb_parse_adb_devices(
      "List of devices attached\n"
      "emulator-5554\tdevice product:sdk model:Pixel_7_Pro device:panther\n"
      "100.115.6.50:35773\tdevice\n"
      "deadbeef\toffline\n"
      "cafef00d\tunauthorized\n"
      "\n",
      &devices);
    CHECK(n == 2);
    CHECK_STR_EQ(devices[0].serial, "emulator-5554");
    CHECK_STR_EQ(devices[0].model, "Pixel_7_Pro");
    CHECK_STR_EQ(devices[1].serial, "100.115.6.50:35773");
    CHECK(devices[1].model == NULL);
    ccb_free_devices(devices, n);
  }
  {
    // The real duplicate shape: one phone listed twice (mDNS + TCP).
    // Space-separated, like `adb devices -l` actually prints.
    ccb_adb_device *devices = NULL;
    char *text = NULL;
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append(&s, "List of devices attached\n");
    ccb_str_appendf(&s, "%s device product:panther model:Pixel_7_Pro device:panther\n",
      DEV_MDNS);
    ccb_str_appendf(&s, "%s    device product:panther model:Pixel_7_Pro device:panther\n",
      DEV_TCP);
    text = ccb_xstrdup(s.buf);
    ccb_str_free(&s);
    size_t n = ccb_parse_adb_devices(text, &devices);
    CHECK(n == 2);
    CHECK_STR_EQ(devices[0].serial, DEV_MDNS);
    CHECK_STR_EQ(devices[0].model, "Pixel_7_Pro");
    CHECK_STR_EQ(devices[1].serial, DEV_TCP);
    CHECK_STR_EQ(devices[1].model, "Pixel_7_Pro");
    ccb_free_devices(devices, n);
    free(text);
  }
  {
    ccb_adb_device *devices = NULL;
    CHECK(ccb_parse_adb_devices(NULL, &devices) == 0);
    CHECK(ccb_parse_adb_devices("", &devices) == 0);
    CHECK(ccb_parse_adb_devices("List of devices attached\n", &devices) == 0);
    ccb_free_devices(devices, 0);
  }

  // --- menu choice parsing ---
  CHECK(ccb_parse_device_choice("1", 2) == 0);
  CHECK(ccb_parse_device_choice("2", 2) == 1);
  CHECK(ccb_parse_device_choice("1\n", 2) == 0);
  CHECK(ccb_parse_device_choice(" 2 ", 2) == 1);
  CHECK(ccb_parse_device_choice("0", 2) == -1);
  CHECK(ccb_parse_device_choice("3", 2) == -1);
  CHECK(ccb_parse_device_choice("x", 2) == -1);
  CHECK(ccb_parse_device_choice("2x", 2) == -1);
  CHECK(ccb_parse_device_choice("", 2) == -1);
  CHECK(ccb_parse_device_choice(NULL, 2) == -1);
  CHECK(ccb_parse_device_choice("1", 0) == -1);

  // --- preferred-device rule (clock faked) ---
  {
    long t = 1700000000;
    CHECK(ccb_device_preferred("TEMP", t, t + 29 * 60, "DEF") != NULL);
    CHECK_STR_EQ(ccb_device_preferred("TEMP", t, t + 29 * 60, "DEF"), "TEMP");
    // Exactly 30 minutes: expired, the default is tried again.
    CHECK_STR_EQ(ccb_device_preferred("TEMP", t, t + 30 * 60, "DEF"), "DEF");
    CHECK_STR_EQ(ccb_device_preferred("TEMP", t, t + 31 * 60, "DEF"), "DEF");
    CHECK_STR_EQ(ccb_device_preferred(NULL, 0, t, "DEF"), "DEF");
    CHECK(ccb_device_preferred(NULL, 0, t, NULL) == NULL);
    CHECK_STR_EQ(ccb_device_preferred("TEMP", t, t + 60, NULL), "TEMP");
  }

  // --- state files (fake HOME) ---
  {
    CHECK(ccb_device_read_default() == NULL);
    char *ts = NULL;
    long tw = 0;
    CHECK(ccb_device_read_temp(&ts, &tw) != 0);
    CHECK(ccb_device_write_default(DEV_TCP) == 0);
    char *def = ccb_device_read_default();
    CHECK(def != NULL);
    CHECK_STR_EQ(def, DEV_TCP);
    free(def);
    CHECK(ccb_device_write_temp(DEV_MDNS, 1700000000) == 0);
    CHECK(ccb_device_read_temp(&ts, &tw) == 0);
    CHECK_STR_EQ(ts, DEV_MDNS);
    CHECK(tw == 1700000000);
    free(ts);
    // A new default clears the temporary choice.
    CHECK(ccb_device_write_default(DEV_MDNS) == 0);
    CHECK(ccb_device_read_temp(&ts, &tw) != 0);
    CHECK(ccb_device_clear_default() == 0);
    CHECK(ccb_device_read_default() == NULL);
    CHECK(ccb_device_read_temp(&ts, &tw) != 0);
    // Malformed temp file (no timestamp) reads as absent.
    CHECK(ccb_mkdir_p(B("home/.local/state/ccb")) == CCB_OK);
    write_text(B("home/.local/state/ccb/temp-device"), "nosuchtime\n");
    CHECK(ccb_device_read_temp(&ts, &tw) != 0);
    // Bad inputs are rejected.
    CHECK(ccb_device_write_default("") != 0);
    CHECK(ccb_device_write_default("has space") != 0);
    CHECK(ccb_device_write_temp("ok", -1) != 0);
  }

  // --- picker: two devices, no default, non-TTY -> fail, never hang ---
  {
    write_fake_adb(B("adb2"), DEV_MDNS, DEV_TCP);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("adb2"), &diags);
    CHECK(picked == NULL);
    CHECK(has_code(&diags, "CCB-E5001"));
    CHECK_STR_EQ(diag_message(&diags, "CCB-E5001"), "more than one device connected");
    CHECK(str_contains(diag_suggestion(&diags, "CCB-E5001"), "ANDROID_SERIAL"));
    free(picked);
    ccb_diag_list_free(&diags);
  }

  // --- picker: default attached -> used silently, no menu ---
  {
    CHECK(ccb_device_write_default(DEV_TCP) == 0);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("adb2"), &diags);
    CHECK(picked != NULL);
    CHECK_STR_EQ(picked, DEV_TCP);
    CHECK(diags.count == 0);
    free(picked);
    ccb_diag_list_free(&diags);
    CHECK(ccb_device_clear_default() == 0);
  }

  // --- picker: default missing, one other attached, non-TTY -> fail ---
  {
    write_fake_adb(B("adb1"), DEV_TCP, NULL);
    CHECK(ccb_device_write_default("gone-device-serial") == 0);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("adb1"), &diags);
    CHECK(picked == NULL);
    CHECK(has_code(&diags, "CCB-E5001"));
    CHECK_STR_EQ(diag_message(&diags, "CCB-E5001"), "default device not available");
    free(picked);
    ccb_diag_list_free(&diags);
    CHECK(ccb_device_clear_default() == 0);
  }

  // --- picker: fresh temp beats an absent default ---
  {
    long now = (long)time(NULL);
    CHECK(ccb_device_write_default("gone-device-serial") == 0);
    CHECK(ccb_device_write_temp(DEV_TCP, now) == 0);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("adb1"), &diags);
    CHECK(picked != NULL);
    CHECK_STR_EQ(picked, DEV_TCP);
    CHECK(diags.count == 0);
    free(picked);
    ccb_diag_list_free(&diags);
  }

  // --- picker: expired temp -> default tried again, temp file dropped ---
  {
    long now = (long)time(NULL);
    CHECK(ccb_device_write_default(DEV_TCP) == 0);
    CHECK(ccb_device_write_temp(DEV_MDNS, now - 31 * 60) == 0);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("adb1"), &diags);
    CHECK(picked != NULL);
    CHECK_STR_EQ(picked, DEV_TCP);
    CHECK(diags.count == 0);
    free(picked);
    ccb_diag_list_free(&diags);
    char *ts = NULL;
    long tw = 0;
    CHECK(ccb_device_read_temp(&ts, &tw) != 0);
    CHECK(ccb_device_clear_default() == 0);
  }

  // --- picker: ANDROID_SERIAL wins over everything, no adb call needed ---
  {
    set_env("ANDROID_SERIAL", DEV_TCP);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    char *picked = ccb_pick_device(B("no-such-adb"), &diags);
    CHECK(picked == NULL);
    CHECK(diags.count == 0);
    free(picked);
    ccb_diag_list_free(&diags);
    set_env("ANDROID_SERIAL", NULL);
  }

  // --- `ccb device` subcommand ---
  char *ccb = find_binary(argc, argv);
  if (ccb == NULL) {
    fprintf(stderr, "skip: no ccb binary given, `ccb device` checks skipped\n");
  } else {
    ccb_proc_result r;
    // set: stores the default under the fake HOME.
    {
      char *args[] = { "device", "set", DEV_TCP, NULL };
      CHECK(run_ccb(ccb, args, &r));
      CHECK(r.exit_code == 0);
      CHECK(str_contains(r.out, "default device set to "));
      CHECK(str_contains(r.out, DEV_TCP));
      ccb_proc_result_free(&r);
      char *text = NULL;
      size_t len = 0;
      CHECK(ccb_read_file(B("home/.config/ccb/default-device"), &text, &len) == CCB_OK);
      CHECK(str_contains(text, DEV_TCP));
      free(text);
    }
    // list: finds the fake adb in the default SDK home and marks
    // the default.
    {
      CHECK(ccb_mkdir_p(B("home/Android/Sdk/platform-tools")) == CCB_OK);
      write_fake_adb(B("home/Android/Sdk/platform-tools/adb"), DEV_MDNS, DEV_TCP);
      char *args[] = { "device", "list", NULL };
      CHECK(run_ccb(ccb, args, &r));
      CHECK(r.exit_code == 0);
      CHECK(str_contains(r.out, DEV_TCP));
      CHECK(str_contains(r.out, "[default]"));
      CHECK(str_contains(r.out, DEV_MDNS));
      ccb_proc_result_free(&r);
    }
    // clear: removes the default.
    {
      char *args[] = { "device", "clear", NULL };
      CHECK(run_ccb(ccb, args, &r));
      CHECK(r.exit_code == 0);
      CHECK(str_contains(r.out, "default device cleared"));
      ccb_proc_result_free(&r);
      CHECK(ccb_device_read_default() == NULL);
    }
    // Unknown subcommand and missing serial fail with exit 2.
    {
      char *args[] = { "device", "bogus", NULL };
      CHECK(run_ccb(ccb, args, &r));
      CHECK(r.exit_code == 2);
      ccb_proc_result_free(&r);
      char *args2[] = { "device", "set", NULL };
      CHECK(run_ccb(ccb, args2, &r));
      CHECK(r.exit_code == 2);
      ccb_proc_result_free(&r);
    }
    // Simulate installing a stale APK after the project package was renamed.
    // The uninstall command must name the package reported by adb.
    {
      CHECK(ccb_mkdir_p(B("build/outputs/debug")) == CCB_OK);
      write_text(B("build/outputs/debug/app.apk"), "");
      write_text(B("ccb.toml"), "ccb_version = 1\n[project]\nname = \"hello\"\n"
        "package = \"com.example.renamed\"\nversion = \"1.0\"\nversion_code = 1\n"
        "min_sdk = 26\ntarget_sdk = 35\ncompile_sdk = 35\n"
        "[paths]\nmanifest = \"AndroidManifest.xml\"\n");
      write_text(B("AndroidManifest.xml"), "<manifest package=\"com.example.renamed\"/>");
      write_script(B("adb"), "#!/bin/sh\ncase \"$1\" in\nversion) exit 0 ;;\n"
        "devices) printf 'List of devices attached\\n" DEV_TCP "\\tdevice\\n';\n"
        "if [ \"$SINGLE\" != 1 ]; then printf '" DEV_MDNS "\\tdevice\\n'; fi;\n"
        "exit 0 ;;\nesac\n"
        "printf '%s\\n' CALL \"$@\" >> \"$CALL_LOG\"\n"
        "if [ \"$1\" = -s ]; then shift 2; fi\n"
        "[ \"$1\" = install ] || exit 2\n"
        "if [ \"$FAILURE\" = success ]; then echo Success; exit 0; fi\n"
        "echo \"Failure [$FAILURE]\" >&\"${CHANNEL}\"\nexit 1\n");
      set_env("CCB_ADB", B("adb"));
      set_env("ANDROID_SERIAL", DEV_TCP);
      char *args[] = { ccb, "install", NULL };
      ccb_str log_env;
      ccb_str_init(&log_env);
      ccb_str_appendf(&log_env, "CALL_LOG=%s", B("adb-call"));
      write_text(B("adb-call"), "");
      char *mismatch = "FAILURE=INSTALL_FAILED_UPDATE_INCOMPATIBLE: "
        "Existing package com.example.hello signatures do not match newer version; ignoring!";
      for (int channel = 1; channel <= 2; channel++) {
        char *env[] = { mismatch,
          channel == 1 ? "CHANNEL=1" : "CHANNEL=2", log_env.buf, NULL };
        CHECK(ccb_proc_run(args, BASE, env, &r) == CCB_OK);
        CHECK(r.exit_code == 5);
        CHECK(str_contains(channel == 1 ? r.out : r.err, "Failure ["));
        CHECK(str_contains(r.err, "different signature"));
        CHECK(str_contains(r.err, "CCB-E5001"));
        CHECK(str_contains(r.err, "old app and its data"));
        CHECK(str_contains(r.err, "adb -s " DEV_TCP " uninstall com.example.hello"));
        CHECK(!str_contains(r.err, "adb devices"));
        CHECK(!str_contains(r.err, "[y/N]"));
        ccb_proc_result_free(&r);
        check_install_call(NULL); // ANDROID_SERIAL is inherited by adb.
      }
      // The suggested command must keep a stored default or temporary device.
      set_env("ANDROID_SERIAL", NULL);
      CHECK(ccb_device_write_default(DEV_TCP) == 0);
      char *mismatch_env[] = { mismatch,
        "CHANNEL=2", log_env.buf, NULL };
      CHECK(ccb_proc_run(args, BASE, mismatch_env, &r) == CCB_OK);
      CHECK(r.exit_code == 5);
      CHECK(str_contains(r.err, "adb -s " DEV_TCP " uninstall com.example.hello"));
      ccb_proc_result_free(&r);
      check_install_call(DEV_TCP);
      CHECK(ccb_device_write_temp(DEV_MDNS, (long)time(NULL)) == 0);
      CHECK(ccb_proc_run(args, BASE, mismatch_env, &r) == CCB_OK);
      CHECK(r.exit_code == 5);
      CHECK(str_contains(r.err, "adb -s " DEV_MDNS " uninstall com.example.hello"));
      ccb_proc_result_free(&r);
      check_install_call(DEV_MDNS);
      CHECK(ccb_device_clear_default() == 0);

      // Pin the install and uninstall suggestion to the sole attached device.
      set_env("ANDROID_SERIAL", "");
      char *single_env[] = { mismatch,
        "CHANNEL=2", "SINGLE=1", log_env.buf, NULL };
      CHECK(ccb_proc_run(args, BASE, single_env, &r) == CCB_OK);
      CHECK(r.exit_code == 5);
      CHECK(str_contains(r.err, "adb -s " DEV_TCP " uninstall com.example.hello"));
      CHECK(!str_contains(r.err, "[y/N]"));
      ccb_proc_result_free(&r);
      check_install_call(DEV_TCP);

      // JSON carries the same diagnostic and suggestion.
      set_env("ANDROID_SERIAL", DEV_TCP);
      char *json_args[] = { ccb, "install", "--json", NULL };
      CHECK(ccb_proc_run(json_args, BASE, mismatch_env, &r) == CCB_OK);
      CHECK(r.exit_code == 5);
      CHECK(str_contains(r.out, "\"event\":\"diagnostic\""));
      CHECK(str_contains(r.out, "\"code\":\"CCB-E5001\""));
      CHECK(str_contains(r.out, "different signature"));
      CHECK(str_contains(r.out, "adb -s " DEV_TCP " uninstall com.example.hello"));
      CHECK(!str_contains(r.out, "adb devices"));
      ccb_proc_result_free(&r);
      check_install_call(NULL);

      // The uninstall suggestion quotes a custom adb path, not just its serial.
      char *script = ccb_test_try_read(B("adb"));
      CHECK(script != NULL);
      if (script != NULL) {
        write_script(B("adb tool's;$x"), script);
        free(script);
        set_env("CCB_ADB", B("adb tool's;$x"));
        CHECK(ccb_proc_run(args, BASE, mismatch_env, &r) == CCB_OK);
        CHECK(r.exit_code == 5);
        CHECK(str_contains(r.err, "adb tool'\\''s;$x' -s " DEV_TCP " uninstall"));
        ccb_proc_result_free(&r);
        check_install_call(NULL);
        set_env("CCB_ADB", B("adb"));
      }

      // A missing or malformed package must never fall back to ccb.toml.
      char *unknown[] = {
        "FAILURE=INSTALL_FAILED_UPDATE_INCOMPATIBLE",
        "FAILURE=INSTALL_FAILED_UPDATE_INCOMPATIBLE: "
          "Existing package com.example.hello;bad signatures do not match",
        NULL
      };
      for (size_t i = 0; unknown[i] != NULL; i++) {
        char *env[] = { unknown[i], "CHANNEL=2", log_env.buf, NULL };
        CHECK(ccb_proc_run(args, BASE, env, &r) == CCB_OK);
        CHECK(r.exit_code == 5);
        CHECK(str_contains(r.err, "different signature"));
        CHECK(str_contains(r.err, "verify the package name"));
        CHECK(!str_contains(r.err, "adb uninstall"));
        CHECK(!str_contains(r.err, " -s "));
        CHECK(!str_contains(r.err, "com.example.renamed"));
        ccb_proc_result_free(&r);
        check_install_call(NULL);
      }

      // Ordinary failures still get the generic device diagnostic.
      char *env[] = { "FAILURE=INSTALL_FAILED_VERSION_DOWNGRADE", "CHANNEL=2", log_env.buf, NULL };
      CHECK(ccb_proc_run(args, BASE, env, &r) == CCB_OK);
      CHECK(r.exit_code == 5);
      CHECK(str_contains(r.err, "adb install failed"));
      CHECK(!str_contains(r.err, "uninstall"));
      ccb_proc_result_free(&r);
      check_install_call(NULL);
      // Successful installs stay successful and never offer deletion.
      char *success_env[] = { "FAILURE=success", log_env.buf, NULL };
      CHECK(ccb_proc_run(args, BASE, success_env, &r) == CCB_OK);
      CHECK(r.exit_code == 0);
      CHECK_STR_EQ(r.out, "installed\n");
      CHECK_STR_EQ(r.err, "");
      ccb_proc_result_free(&r);
      check_install_call(NULL);
      ccb_str_free(&log_env);
    }
    free(ccb);
  }

  restore_env("HOME", save_home);
  restore_env("XDG_CONFIG_HOME", save_xdg_config);
  restore_env("XDG_STATE_HOME", save_xdg_state);
  restore_env("ANDROID_HOME", save_android_home);
  restore_env("ANDROID_SDK_ROOT", save_android_root);
  restore_env("CCB_ADB", save_ccb_adb);
  restore_env("ANDROID_SERIAL", save_serial);
  ccb_remove_recursive(BASE);
  TEST_MAIN_END();
}
