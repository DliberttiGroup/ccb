// ccb_cli_device: `ccb install` / `ccb run` / `ccb logcat` handlers.
// Split from ccb_cli.c.

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_json.h"
#include "ccb_net.h"
#include "ccb_maven.h"
#include "ccb_diag.h"
#include "ccb_log.h"
#include "ccb_proc.h"
#include "ccb_config.h"
#include "ccb_daemon.h"
#include "ccb_sdk.h"
#include "ccb_pipeline.h"
#include "ccb_zip.h"
#include "ccb_cli.h"
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <time.h>
#include "ccb_cli_internal.h"

// ---------- install / run / logcat ----------

// The path when it names a runnable adb, else NULL. Owned.
static char *runnable_adb(const char *path) {
  if (path == NULL) {
    return NULL;
  }
  if (access(path, X_OK) == 0 && ccb_sdk_tool_runnable(path, "version")) {
    return ccb_xstrdup(path);
  }
  return NULL;
}

// adb lives under the SDK's platform-tools; no full toolchain resolve is
// needed just to find it (that would waste a kotlinc -version probe).
// Precedence: [sdk] adb, then CCB_ADB, then the SDK's platform-tools
// adb ([sdk] home, ANDROID_HOME, ANDROID_SDK_ROOT, then ~/Android/Sdk),
// then adb on PATH. A broken explicit override warns (CCB-W2009,
// when warnings is given) and falls back to the SDK copy, then
// PATH — the same rule as the other tool overrides. SDK and PATH
// candidates must actually run: an SDK adb can exist yet be
// unrunnable (x86-64 binary on Termux aarch64), in which case the
// PATH copy wins. CCB-E2009 fires only when an override was skipped
// and nothing anywhere is usable; with no override, silence is
// preserved and callers print their own "adb not found" line.
char *ccb_find_adb(ccb_config *cfg, ccb_diag_list *diags, ccb_diag_list *warnings) {
  const char *ov = cfg != NULL ? cfg->adb_override : NULL;
  const char *label = "[sdk] adb";
  if (ov == NULL) {
    const char *env = getenv("CCB_ADB");
    if (env != NULL && env[0] != '\0') {
      ov = env;
      label = "CCB_ADB";
    }
  }
  int override_skipped = 0;
  if (ov != NULL) {
    ccb_str what;
    ccb_str_init(&what);
    ccb_str_append(&what, "explicit tool override ");
    ccb_str_append(&what, label);
    char *adb = ccb_sdk_try_tool(ov, "version", what.buf, "the default adb",
      "fix the override path, or unset it to use the default adb", warnings);
    ccb_str_free(&what);
    if (adb != NULL) {
      return adb;
    }
    override_skipped = 1;
  }
  const char *sdk_home = NULL;
  if (cfg != NULL) {
    sdk_home = cfg->sdk_home;
  }
  if (sdk_home == NULL) {
    sdk_home = getenv("ANDROID_HOME");
  }
  if (sdk_home == NULL) {
    sdk_home = getenv("ANDROID_SDK_ROOT");
  }
  char *default_home = NULL;
  if (sdk_home == NULL) {
    const char *h = getenv("HOME");
    if (h != NULL) {
      default_home = ccb_path_join(h, "Android/Sdk");
      sdk_home = default_home;
    }
  }
  if (sdk_home != NULL) {
    char *cand = ccb_path_join(sdk_home, "platform-tools/adb");
    char *adb = runnable_adb(cand);
    free(cand);
    if (adb != NULL) {
      free(default_home);
      return adb;
    }
  }
  free(default_home);
  char *on_path = ccb_sdk_find_on_path("adb");
  char *adb = runnable_adb(on_path);
  free(on_path);
  if (adb != NULL) {
    return adb;
  }
  if (override_skipped && diags != NULL) {
    ccb_str m;
    ccb_str_init(&m);
    ccb_str_appendf(&m,
      "%s points at %s but it is missing, not executable, or cannot run on this machine",
      label, ov);
    ccb_diag d = ccb_diag_make("CCB-E2009", "device", m.buf);
    d.suggestion = ccb_xstrdup("fix the override path, or unset it to use the default adb");
    ccb_str_free(&m);
    ccb_diag_list_push(diags, &d);
  }
  return NULL;
}

// The device-selection core shared by install, run, and logcat.
// The ccb_adb_device struct lives in ccb_cli_internal.h so the
// tests can use the parser.
void ccb_free_devices(ccb_adb_device *devices, size_t n) {
  if (devices == NULL) {
    return;
  }
  for (size_t i = 0; i < n; i++) {
    free(devices[i].serial);
    free(devices[i].model);
  }
  free(devices);
}

// One line of `adb devices` output: "<serial><ws><state> ...".
// Plain `adb devices` separates with a tab; `adb devices -l`
// separates with spaces. Appends the device when state is "device";
// other states (offline, unauthorized, no permissions) and
// malformed lines are skipped.
static void parse_device_line(char *line, ccb_adb_device **out, size_t *n, size_t *cap) {
  char *sep = line;
  while (*sep != '\0' && *sep != ' ' && *sep != '\t') {
    sep++;
  }
  if (sep == line || *sep == '\0') {
    return;
  }
  *sep = '\0';
  char *state = sep + 1;
  while (*state == ' ' || *state == '\t') {
    state++;
  }
  char *state_end = state;
  while (*state_end != '\0' && *state_end != ' ' && *state_end != '\t') {
    state_end++;
  }
  if (state_end == state) {
    return;
  }
  char saved = *state_end;
  *state_end = '\0';
  int is_device = strcmp(state, "device") == 0;
  *state_end = saved;
  if (!is_device) {
    return;
  }
  char *model = NULL;
  char *m = strstr(state_end, "model:");
  if (m != NULL) {
    m += 6;
    char *mend = m;
    while (*mend != '\0' && *mend != ' ' && *mend != '\t') {
      mend++;
    }
    model = ccb_xstrndup(m, (size_t)(mend - m));
  }
  if (*n == *cap) {
    *cap = *cap == 0 ? 4 : *cap * 2;
    *out = ccb_xrealloc(*out, *cap * sizeof(**out));
  }
  (*out)[*n].serial = ccb_xstrdup(line);
  (*out)[*n].model = model;
  (*n)++;
}

// Parse `adb devices` output (plain or -l) into the devices in
// state "device". Returns the count; *out gets a malloc'd array,
// freed with ccb_free_devices.
size_t ccb_parse_adb_devices(const char *text, ccb_adb_device **out) {
  *out = NULL;
  size_t n = 0;
  size_t cap = 0;
  if (text == NULL) {
    return 0;
  }
  const char *p = text;
  while (p != NULL && *p != '\0') {
    const char *nl = strchr(p, '\n');
    size_t len = nl == NULL ? strlen(p) : (size_t)(nl - p);
    if (len > 0) {
      char *line = ccb_xstrndup(p, len);
      parse_device_line(line, out, &n, &cap);
      free(line);
    }
    p = nl == NULL ? NULL : nl + 1;
  }
  return n;
}

// Parse a menu choice: "1".."count" (1-based, surrounding
// whitespace allowed) into a 0-based index, or -1 when invalid.
int ccb_parse_device_choice(const char *line, size_t count) {
  if (line == NULL || count == 0) {
    return -1;
  }
  char *end = NULL;
  long v = strtol(line, &end, 10);
  if (end == line || v < 1 || (size_t)v > count) {
    return -1;
  }
  while (*end != '\0') {
    if (*end != ' ' && *end != '\t' && *end != '\n' && *end != '\r') {
      return -1;
    }
    end++;
  }
  return (int)(v - 1);
}

// Print the numbered menu to stderr and read a choice from stdin.
// Re-prompts on bad input; returns the 0-based index, or -1 on EOF.
static int read_device_choice(ccb_adb_device *devices, size_t n) {
  fprintf(stderr, "Multiple devices connected:\n");
  for (size_t i = 0; i < n; i++) {
    if (devices[i].model != NULL) {
      fprintf(stderr, "  %zu) %s (%s)\n", i + 1, devices[i].serial, devices[i].model);
    } else {
      fprintf(stderr, "  %zu) %s\n", i + 1, devices[i].serial);
    }
  }
  for (;;) {
    fprintf(stderr, "Select a device [1-%zu]: ", n);
    char buf[64];
    if (fgets(buf, sizeof buf, stdin) == NULL) {
      return -1;
    }
    int choice = ccb_parse_device_choice(buf, n);
    if (choice >= 0) {
      return choice;
    }
    fprintf(stderr, "Invalid choice, enter a number between 1 and %zu.\n", n);
  }
}

// ---------- default device state ----------

// The default device is user-level state, never project state: a
// serial is machine-specific and must not be committed. It lives in
// the XDG config dir, one line, the serial. The 30-minute temporary
// choice lives in the XDG state dir instead: one line, "<serial>
// <unix time the choice was made>".
static char *ccb_device_config_dir(void) {
  const char *xdg = getenv("XDG_CONFIG_HOME");
  if (xdg != NULL && xdg[0] != '\0') {
    return ccb_path_join(xdg, "ccb");
  }
  const char *home = getenv("HOME");
  if (home != NULL && home[0] != '\0') {
    return ccb_path_join3(home, ".config", "ccb");
  }
  return NULL;
}

static char *ccb_device_state_dir(void) {
  const char *xdg = getenv("XDG_STATE_HOME");
  if (xdg != NULL && xdg[0] != '\0') {
    return ccb_path_join(xdg, "ccb");
  }
  const char *home = getenv("HOME");
  if (home != NULL && home[0] != '\0') {
    return ccb_path_join3(home, ".local", "state/ccb");
  }
  return NULL;
}

// Read one trimmed line from a state file. NULL when missing,
// empty, or unreadable. Owned.
static char *read_device_state_line(const char *path) {
  char *text = NULL;
  size_t len = 0;
  if (ccb_read_file(path, &text, &len) != CCB_OK || text == NULL) {
    return NULL;
  }
  while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t' ||
      text[len - 1] == '\n' || text[len - 1] == '\r')) {
    text[--len] = '\0';
  }
  if (len == 0) {
    free(text);
    return NULL;
  }
  return text;
}

// Write one line atomically; a torn default must never be visible.
// Returns 0 on success, -1 otherwise.
static int write_device_state_line(const char *dir, const char *name,
    const char *line) {
  if (dir == NULL) {
    return -1;
  }
  if (ccb_mkdir_p(dir) != CCB_OK) {
    return -1;
  }
  char *path = ccb_path_join(dir, name);
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, line);
  ccb_str_append_c(&s, '\n');
  ccb_status rc = ccb_write_file_atomic(path, s.buf, strlen(s.buf));
  ccb_str_free(&s);
  free(path);
  return rc == CCB_OK ? 0 : -1;
}

// Remove one state file. Missing counts as removed. Returns 0 on
// success, -1 otherwise.
static int remove_device_state_file(const char *dir, const char *name) {
  if (dir == NULL) {
    return -1;
  }
  char *path = ccb_path_join(dir, name);
  int rc = remove(path) == 0 || errno == ENOENT ? 0 : -1;
  free(path);
  return rc;
}

#define CCB_DEVICE_DEFAULT_FILE "default-device"
#define CCB_DEVICE_TEMP_FILE "temp-device"

// A temporary choice lasts 30 minutes.
#define CCB_DEVICE_TEMP_TTL_SECONDS (30 * 60)

// Preferred device for this run: the temporary choice while it is
// fresh, else the stored default. Returns a pointer into one of the
// inputs (no allocation), or NULL when neither is set. `now` is
// seconds since the epoch, passed in so tests can fake the clock
// instead of waiting 30 minutes.
const char *ccb_device_preferred(const char *temp_serial, long temp_time,
    long now, const char *default_serial) {
  if (temp_serial != NULL && temp_time + CCB_DEVICE_TEMP_TTL_SECONDS > now) {
    return temp_serial;
  }
  return default_serial;
}

char *ccb_device_read_default(void) {
  char *dir = ccb_device_config_dir();
  if (dir == NULL) {
    return NULL;
  }
  char *path = ccb_path_join(dir, CCB_DEVICE_DEFAULT_FILE);
  free(dir);
  char *text = read_device_state_line(path);
  free(path);
  if (text == NULL || strchr(text, ' ') != NULL || strchr(text, '\t') != NULL) {
    free(text);
    return NULL;
  }
  return text;
}

// Setting a new default clears the temporary choice: it would
// otherwise override the new default for up to 30 minutes.
int ccb_device_write_default(const char *serial) {
  if (serial == NULL || serial[0] == '\0' || strchr(serial, ' ') != NULL ||
      strchr(serial, '\t') != NULL) {
    return -1;
  }
  char *dir = ccb_device_config_dir();
  int rc = write_device_state_line(dir, CCB_DEVICE_DEFAULT_FILE, serial);
  free(dir);
  if (rc == 0) {
    ccb_device_clear_temp();
  }
  return rc;
}

int ccb_device_clear_default(void) {
  char *dir = ccb_device_config_dir();
  int rc = remove_device_state_file(dir, CCB_DEVICE_DEFAULT_FILE);
  free(dir);
  ccb_device_clear_temp();
  return rc;
}

int ccb_device_read_temp(char **serial, long *when) {
  *serial = NULL;
  *when = 0;
  char *dir = ccb_device_state_dir();
  if (dir == NULL) {
    return -1;
  }
  char *path = ccb_path_join(dir, CCB_DEVICE_TEMP_FILE);
  free(dir);
  char *text = read_device_state_line(path);
  free(path);
  if (text == NULL) {
    return -1;
  }
  char *sp = strchr(text, ' ');
  if (sp == NULL) {
    free(text);
    return -1;
  }
  *sp = '\0';
  char *end = NULL;
  long t = strtol(sp + 1, &end, 10);
  if (end == sp + 1 || *end != '\0' || t < 0 || text[0] == '\0') {
    free(text);
    return -1;
  }
  *serial = text;
  *when = t;
  return 0;
}

int ccb_device_write_temp(const char *serial, long when) {
  if (serial == NULL || serial[0] == '\0' || strchr(serial, ' ') != NULL ||
      strchr(serial, '\t') != NULL || when < 0) {
    return -1;
  }
  char *dir = ccb_device_state_dir();
  ccb_str line;
  ccb_str_init(&line);
  ccb_str_appendf(&line, "%s %ld", serial, when);
  int rc = write_device_state_line(dir, CCB_DEVICE_TEMP_FILE, line.buf);
  ccb_str_free(&line);
  free(dir);
  return rc;
}

int ccb_device_clear_temp(void) {
  char *dir = ccb_device_state_dir();
  int rc = remove_device_state_file(dir, CCB_DEVICE_TEMP_FILE);
  free(dir);
  return rc;
}

static void ccb_device_diag(ccb_diag_list *diags, const char *code, const char *msg) {
  ccb_diag d = ccb_diag_make(code, "device", msg);
  d.suggestion = ccb_xstrdup(
    "run 'adb devices' to list devices; if more than one is listed, pick one with ANDROID_SERIAL=<device>.");
  ccb_diag_list_push(diags, &d);
}

// Pick a device for install/run/logcat. Returns a malloc'd serial
// to pass as `-s <serial>`, or NULL when adb inherits ANDROID_SERIAL.
// On failure pushes a CCB-E5001 diag and returns NULL.
// Never prompts when stdin is not a TTY.
//
// Selection order: an explicit choice (ANDROID_SERIAL) wins; then
// the preferred device (temporary choice while fresh, else the
// stored default) when it is attached; then, with no preferred
// device, the single attached device, or a menu when several are
// attached. When the preferred device is missing and another
// device is attached, the user is offered that device instead and
// asked whether it becomes the new default; saying no remembers
// it for 30 minutes.
char *ccb_pick_device(const char *adb, ccb_diag_list *diags) {
  const char *serial_env = getenv("ANDROID_SERIAL");
  if (serial_env != NULL && serial_env[0] != '\0') {
    return NULL;
  }
  char *argv[] = { (char *)adb, "devices", "-l", NULL };
  ccb_proc_result r;
  ccb_adb_device *devices = NULL;
  size_t n = 0;
  if (ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK) {
    n = ccb_parse_adb_devices(r.out, &devices);
  }
  ccb_proc_result_free(&r);
  if (n == 0) {
    ccb_device_diag(diags, "CCB-E5001", "no device connected");
    return NULL;
  }
  char *temp_serial = NULL;
  long temp_time = 0;
  int have_temp = ccb_device_read_temp(&temp_serial, &temp_time) == 0;
  char *default_serial = ccb_device_read_default();
  long now = (long)time(NULL);
  if (have_temp && ccb_device_preferred(temp_serial, temp_time, now, NULL) == NULL) {
    // The temporary choice expired; drop it so it never applies again.
    ccb_device_clear_temp();
  }
  const char *preferred = ccb_device_preferred(
    have_temp ? temp_serial : NULL, temp_time, now, default_serial);
  if (preferred != NULL) {
    for (size_t i = 0; i < n; i++) {
      if (strcmp(devices[i].serial, preferred) == 0) {
        char *use = ccb_xstrdup(preferred);
        free(temp_serial);
        free(default_serial);
        ccb_free_devices(devices, n);
        return use;
      }
    }
    // The preferred device is not attached.
    fprintf(stderr, "default device not available\n");
    free(temp_serial);
    free(default_serial);
    if (!isatty(STDIN_FILENO)) {
      ccb_device_diag(diags, "CCB-E5001", "default device not available");
      ccb_free_devices(devices, n);
      return NULL;
    }
    int choice = 0;
    if (n > 1) {
      choice = read_device_choice(devices, n);
      if (choice < 0) {
        ccb_device_diag(diags, "CCB-E5001", "more than one device connected");
        ccb_free_devices(devices, n);
        return NULL;
      }
    }
    ccb_str q;
    ccb_str_init(&q);
    ccb_str_appendf(&q, "Send it to %s instead?", devices[choice].serial);
    int send_it = ccb_prompt_yes(q.buf);
    ccb_str_free(&q);
    if (!send_it) {
      ccb_device_diag(diags, "CCB-E5001", "default device not available");
      ccb_free_devices(devices, n);
      return NULL;
    }
    char *picked = ccb_xstrdup(devices[choice].serial);
    if (ccb_prompt_yes("Make it your new default?")) {
      ccb_device_write_default(picked);
    } else {
      ccb_device_write_temp(picked, now);
    }
    ccb_free_devices(devices, n);
    return picked;
  }
  free(temp_serial);
  free(default_serial);
  if (n == 1) {
    char *picked = ccb_xstrdup(devices[0].serial);
    ccb_free_devices(devices, n);
    return picked;
  }
  if (!isatty(STDIN_FILENO)) {
    ccb_device_diag(diags, "CCB-E5001", "more than one device connected");
    ccb_free_devices(devices, n);
    return NULL;
  }
  int choice = read_device_choice(devices, n);
  if (choice < 0) {
    ccb_device_diag(diags, "CCB-E5001", "more than one device connected");
    ccb_free_devices(devices, n);
    return NULL;
  }
  char *picked = ccb_xstrdup(devices[choice].serial);
  if (ccb_prompt_yes("Make this your default device?")) {
    ccb_device_write_default(picked);
  }
  ccb_free_devices(devices, n);
  return picked;
}
// The CLI --variant override replaces the config variant in place.
static void apply_variant_override(ccb_args *a, ccb_config *cfg) {
  if (a->variant != NULL) {
    free(cfg->variant);
    cfg->variant = ccb_xstrdup(a->variant);
  }
}

// Output APK path for the current variant:
// build/outputs/<variant>/app.apk. Owned.
static char *variant_apk_path(ccb_config *cfg) {
  char *out = ccb_path_join3(cfg->build_dir, "outputs", cfg->variant);
  char *apk_path = ccb_path_join(out, "app.apk");
  free(out);
  return apk_path;
}

// Reports "adb not found" when adb resolution added no more specific
// diagnostic of its own.
static void adb_not_found_diag(ccb_diag_list *diags, size_t before) {
  if (diags->count == before) {
    ccb_diag d = ccb_diag_make("CCB-E2009", "install", "adb not found");
    d.suggestion = ccb_xstrdup("run `ccb setup` to install platform-tools, or put adb on PATH");
    ccb_diag_list_push(diags, &d);
  }
}

// Android names the installed package in its signature mismatch message.
static char *mismatched_package(const char *failure) {
  const char *prefix = "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package ";
  if (strncmp(failure, prefix, strlen(prefix)) != 0) {
    return NULL;
  }
  const char *start = failure + strlen(prefix);
  const char *suffix = " signatures do not match";
  const char *end = start + strspn(start,
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.");
  if (end == start || strncmp(end, suffix, strlen(suffix)) != 0) {
    return NULL;
  }
  return ccb_xstrndup(start, (size_t)(end - start));
}

static void signature_mismatch_diag(ccb_diag_list *diags, const char *adb,
    const char *serial, const char *package) {
  ccb_diag d = ccb_diag_make("CCB-E5001", "device",
    "the package is already installed on the device with a different signature");
  if (package == NULL) {
    d.suggestion = ccb_xstrdup(
      "verify the package name before uninstalling the old app and its data, then retry");
    ccb_diag_list_push(diags, &d);
    return;
  }
  if (serial == NULL) {
    serial = getenv("ANDROID_SERIAL");
  }
  char *argv[6];
  int i = 0;
  argv[i++] = (char *)adb;
  if (serial != NULL && serial[0] != '\0') {
    argv[i++] = "-s";
    argv[i++] = (char *)serial;
  }
  argv[i++] = "uninstall";
  argv[i++] = (char *)package;
  argv[i] = NULL;

  ccb_str suggestion;
  ccb_str_init(&suggestion);
  ccb_str_append(&suggestion, "to remove the old app and its data, run `");
  ccb_proc_render(argv, &suggestion);
  ccb_str_append(&suggestion, "`, then retry");
  d.suggestion = ccb_str_steal(&suggestion);
  ccb_diag_list_push(diags, &d);
}

static void adb_install_failure_diag(ccb_diag_list *diags, const char *adb,
    const char *serial, const ccb_proc_result *r) {
  const char *marker = "Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE";
  const char *err = strstr(r->err, marker);
  const char *out = strstr(r->out, marker);
  if (err == NULL && out == NULL) {
    ccb_device_diag(diags, "CCB-E5001", "adb install failed");
    return;
  }
  char *package = err == NULL ? NULL : mismatched_package(err);
  if (package == NULL && out != NULL) {
    package = mismatched_package(out);
  }
  signature_mismatch_diag(diags, adb, serial, package);
  free(package);
}

// Runs `adb install -r <apk>` (with `-s <serial>` when a device
// was picked); prints its output when verbose or on failure.
// Returns the exit code (-1 when adb could not spawn).
static int adb_install(ccb_args *a, const char *adb, const char *serial,
    const char *apk_path, ccb_diag_list *diags) {
  char *argv[8];
  int i = 0;
  argv[i++] = (char *)adb;
  if (serial != NULL) {
    argv[i++] = "-s";
    argv[i++] = (char *)serial;
  }
  argv[i++] = "install";
  argv[i++] = "-r";
  argv[i++] = (char *)apk_path;
  argv[i] = NULL;
  ccb_proc_result r;
  ccb_status prc = ccb_proc_run(argv, NULL, NULL, &r);
  int code = prc == CCB_OK ? r.exit_code : -1;
  if (a->verbose || code != 0) {
    fputs(r.out, stdout);
    fputs(r.err, stderr);
  }
  if (code != 0) {
    adb_install_failure_diag(diags, adb, serial, &r);
  }
  ccb_proc_result_free(&r);
  return code;
}

// Fully-qualified component name: package/activity, with a leading
// '.' on the activity expanding against the package.
static void component_name(ccb_str *out, const char *package,
    const char *activity) {
  ccb_str_append(out, package);
  ccb_str_append_c(out, '/');
  if (activity[0] == '.') {
    ccb_str_append(out, package);
  }
  ccb_str_append(out, activity);
}

int ccb_cmd_install(ccb_args *a) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = ccb_load_config_or_die(a, &diags);
  if (cfg == NULL) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  apply_variant_override(a, cfg);
  char *apk_path = variant_apk_path(cfg);
  size_t ndiags_before = diags.count;
  ccb_diag_list warnings;
  ccb_diag_list_init(&warnings);
  char *adb = ccb_find_adb(cfg, &diags, &warnings);
  if (adb != NULL) {
    ccb_print_warnings(a, &warnings);
  }
  ccb_diag_list_free(&warnings);
  if (a->dry_run) {
    printf("%s install -r %s\n", adb == NULL ? "adb" : adb, apk_path);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 0;
  }
  if (!ccb_path_exists(apk_path)) {
    ccb_diag d = ccb_diag_make("CCB-E5002", "install", "no APK to install");
    d.suggestion = ccb_xstrdup("run `ccb build` first, then `ccb install`");
    ccb_diag_list_push(&diags, &d);
    ccb_print_diags(a, &diags);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 1;
  }
  if (adb == NULL) {
    adb_not_found_diag(&diags, ndiags_before);
    ccb_print_diags(a, &diags);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 3;
  }
  size_t pick_before = diags.count;
  char *serial = ccb_pick_device(adb, &diags);
  if (serial == NULL && diags.count > pick_before) {
    ccb_print_diags(a, &diags);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 5;
  }
  int code = adb_install(a, adb, serial, apk_path, &diags);
  free(serial);
  free(adb);
  free(apk_path);
  ccb_config_free(cfg);
  if (code != 0) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 5;
  }
  ccb_diag_list_free(&diags);
  printf("installed\n");
  return 0;
}

// Find the MAIN/LAUNCHER activity android:name in a text manifest.
// Returns a malloc'd name (".MainActivity" style kept as-is) or NULL.
static char *ccb_manifest_launcher(const char *manifest_text) {
  const char *p = manifest_text;
  while ((p = strstr(p, "<activity")) != NULL) {
    const char *block_end = strstr(p, "</activity>");
    const char *next_activity = strstr(p + 1, "<activity");
    const char *end = block_end;
    if (end == NULL || (next_activity != NULL && next_activity < end)) {
      end = next_activity == NULL ? p + strlen(p) : next_activity;
    } else {
      end = block_end + strlen("</activity>");
    }
    size_t blen = (size_t)(end - p);
    char *block = ccb_xstrndup(p, blen);
    int is_launcher = strstr(block, "android.intent.action.MAIN") != NULL &&
      strstr(block, "android.intent.category.LAUNCHER") != NULL;
    char *name = NULL;
    if (is_launcher) {
      const char *n = strstr(block, "android:name=\"");
      if (n != NULL) {
        n += 14;
        const char *q = strchr(n, '"');
        if (q != NULL) {
          name = ccb_xstrndup(n, (size_t)(q - n));
        }
      }
    }
    free(block);
    if (name != NULL) {
      return name;
    }
    p = end;
  }
  return NULL;
}

int ccb_cmd_run(ccb_args *a) {
  // Step 1: build. `run` always builds first so install + launch act on
  // the current sources. In dry-run mode the build prints its commands
  // and nothing is executed.
  ccb_build_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.json = a->json;
  opts.verbose = a->verbose;
  opts.dry_run = a->dry_run || a->explain;
  opts.variant_override = a->variant;
  opts.kotlinc_daemon_on = a->kotlinc_daemon_on;
  opts.kotlinc_daemon_off = a->kotlinc_daemon_off;
  opts.config_path = a->config_path;
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_build_result result;
  ccb_status brc = ccb_pipeline_build(&opts, &result, &diags);
  if (brc != CCB_OK) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return ccb_exit_code(brc);
  }
  ccb_build_result_free(&result);
  // Steps 2-3: install + launch.
  ccb_config *cfg = ccb_load_config_or_die(a, &diags);
  if (cfg == NULL) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  apply_variant_override(a, cfg);
  char *apk_path = variant_apk_path(cfg);
  size_t ndiags_before = diags.count;
  ccb_diag_list warnings;
  ccb_diag_list_init(&warnings);
  char *adb = ccb_find_adb(cfg, &diags, &warnings);
  if (adb != NULL) {
    ccb_print_warnings(a, &warnings);
  }
  ccb_diag_list_free(&warnings);
  if (a->dry_run || a->explain) {
    printf("%s install -r %s\n", adb == NULL ? "adb" : adb, apk_path);
    char *mtext = NULL;
    size_t mlen = 0;
    if (ccb_read_file(cfg->manifest, &mtext, &mlen) == CCB_OK) {
      char *activity = ccb_manifest_launcher(mtext);
      free(mtext);
      if (activity != NULL) {
        ccb_str component;
        ccb_str_init(&component);
        component_name(&component, cfg->package, activity);
        free(activity);
        printf("%s shell am start -n %s\n", adb == NULL ? "adb" : adb, component.buf);
        ccb_str_free(&component);
      } else {
        printf("# no MAIN/LAUNCHER activity found in the manifest; launch step skipped\n");
      }
    }
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 0;
  }
  if (adb == NULL) {
    adb_not_found_diag(&diags, ndiags_before);
    ccb_print_diags(a, &diags);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 3;
  }
  size_t pick_before = diags.count;
  char *serial = ccb_pick_device(adb, &diags);
  if (serial == NULL && diags.count > pick_before) {
    ccb_print_diags(a, &diags);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 5;
  }
  int code = adb_install(a, adb, serial, apk_path, &diags);
  if (code != 0) {
    ccb_print_diags(a, &diags);
    free(serial);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 5;
  }
  char *mtext = NULL;
  size_t mlen = 0;
  if (ccb_read_file(cfg->manifest, &mtext, &mlen) != CCB_OK) {
    fprintf(stderr, "error: cannot read manifest\n");
    free(serial);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  char *activity = ccb_manifest_launcher(mtext);
  free(mtext);
  if (activity == NULL) {
    fprintf(stderr, "error: no MAIN/LAUNCHER activity found in the manifest\n");
    free(serial);
    free(adb);
    free(apk_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 1;
  }
  ccb_str component;
  ccb_str_init(&component);
  component_name(&component, cfg->package, activity);
  free(activity);
  char *launch_argv[9];
  int li = 0;
  launch_argv[li++] = adb;
  if (serial != NULL) {
    launch_argv[li++] = "-s";
    launch_argv[li++] = serial;
  }
  launch_argv[li++] = "shell";
  launch_argv[li++] = "am";
  launch_argv[li++] = "start";
  launch_argv[li++] = "-n";
  launch_argv[li++] = component.buf;
  launch_argv[li] = NULL;
  ccb_proc_result r;
  ccb_status prc = ccb_proc_run(launch_argv, NULL, NULL, &r);
  code = prc == CCB_OK ? r.exit_code : -1;
  if (a->verbose || code != 0) {
    fputs(r.out, stdout);
    fputs(r.err, stderr);
  }
  ccb_proc_result_free(&r);
  free(serial);
  free(adb);
  ccb_str_free(&component);
  free(apk_path);
  ccb_config_free(cfg);
  if (code != 0) {
    ccb_device_diag(&diags, "CCB-E5001", "adb launch failed");
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 5;
  }
  ccb_diag_list_free(&diags);
  printf("launched\n");
  return 0;
}

int ccb_cmd_logcat(ccb_args *a) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = ccb_load_config_or_die(a, &diags);
  // logcat works without a project too; only the config load may fail.
  ccb_diag_list_free(&diags);
  ccb_diag_list adiags;
  ccb_diag_list_init(&adiags);
  ccb_diag_list awarnings;
  ccb_diag_list_init(&awarnings);
  char *adb = ccb_find_adb(cfg, &adiags, &awarnings);
  if (cfg != NULL) {
    ccb_config_free(cfg);
  }
  if (adb == NULL) {
    if (adiags.count > 0) {
      ccb_print_diags(a, &adiags);
    } else {
      fprintf(stderr, "error: adb not found (install platform-tools or put adb on PATH)\n");
    }
    ccb_diag_list_free(&adiags);
    ccb_diag_list_free(&awarnings);
    return 3;
  }
  ccb_diag_list_free(&adiags);
  ccb_print_warnings(a, &awarnings);
  ccb_diag_list_free(&awarnings);
  // adb logcat blocks forever on "- waiting for device -" when nothing
  // is attached, so pick a device first: it fails fast with a real
  // diagnostic when nothing is attached, and offers a menu when
  // several are.
  ccb_diag_list pdiags;
  ccb_diag_list_init(&pdiags);
  char *serial = ccb_pick_device(adb, &pdiags);
  if (serial == NULL && pdiags.count > 0) {
    ccb_print_diags(a, &pdiags);
    ccb_diag_list_free(&pdiags);
    free(adb);
    return 5;
  }
  ccb_diag_list_free(&pdiags);
  char *argv[5];
  int ai = 0;
  argv[ai++] = adb;
  if (serial != NULL) {
    argv[ai++] = "-s";
    argv[ai++] = serial;
  }
  argv[ai++] = "logcat";
  argv[ai] = NULL;
  int code = ccb_proc_run_inherit(argv);
  free(serial);
  free(adb);
  if (code != 0) {
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_device_diag(&diags, "CCB-E5001", "adb logcat failed");
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 5;
  }
  return 0;
}

// `ccb device`: manage the default device (user-level, never in
// ccb.toml). No project needed. `list` shows attached devices and
// marks the default; `set <serial>` stores it; `clear` removes it
// (and any temporary choice). Bare `ccb device` lists.
int ccb_cmd_device(ccb_args *a) {
  const char *sub = a->positional == NULL ? "list" : a->positional;
  if (strcmp(sub, "set") == 0) {
    if (a->positional2 == NULL || a->positional2[0] == '\0') {
      fprintf(stderr, "error: device set needs a serial\n");
      return 2;
    }
    if (ccb_device_write_default(a->positional2) != 0) {
      fprintf(stderr, "error: could not store the default device\n");
      return 1;
    }
    printf("default device set to %s\n", a->positional2);
    return 0;
  }
  if (strcmp(sub, "clear") == 0) {
    if (ccb_device_clear_default() != 0) {
      fprintf(stderr, "error: could not clear the default device\n");
      return 1;
    }
    printf("default device cleared\n");
    return 0;
  }
  if (strcmp(sub, "list") != 0) {
    fprintf(stderr, "error: unknown device command '%s'\n", sub);
    fputs(CCB_USAGE, stderr);
    return 2;
  }
  char *adb = ccb_find_adb(NULL, NULL, NULL);
  if (adb == NULL) {
    fprintf(stderr, "error: adb not found (install platform-tools or put adb on PATH)\n");
    return 3;
  }
  char *argv[] = { adb, "devices", "-l", NULL };
  ccb_proc_result r;
  ccb_adb_device *devices = NULL;
  size_t n = 0;
  if (ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK) {
    n = ccb_parse_adb_devices(r.out, &devices);
  }
  ccb_proc_result_free(&r);
  free(adb);
  char *def = ccb_device_read_default();
  char *temp = NULL;
  long temp_time = 0;
  int have_temp = ccb_device_read_temp(&temp, &temp_time) == 0;
  const char *preferred = ccb_device_preferred(
    have_temp ? temp : NULL, temp_time, (long)time(NULL), def);
  if (n == 0) {
    printf("no devices connected\n");
  }
  int def_seen = 0;
  for (size_t i = 0; i < n; i++) {
    const char *mark = "";
    if (def != NULL && strcmp(devices[i].serial, def) == 0) {
      mark = " [default]";
      def_seen = 1;
    } else if (preferred != NULL && strcmp(devices[i].serial, preferred) == 0) {
      mark = " [temporary]";
    }
    printf("%s (%s)%s\n", devices[i].serial,
      devices[i].model != NULL ? devices[i].model : "unknown model", mark);
  }
  if (def != NULL && !def_seen) {
    printf("default device %s (not connected)\n", def);
  }
  ccb_free_devices(devices, n);
  free(temp);
  free(def);
  return 0;
}
