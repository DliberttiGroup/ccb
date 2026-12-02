// ccb_cli_internal.h: shared internals for the ccb_cli.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_CLI_INTERNAL_H
#define CCB_CLI_INTERNAL_H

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
#include "ccb_graph.h"
#include "ccb_pipeline_graph.h"
#include "ccb_zip.h"
#include "ccb_lsp.h"
#include "ccb_mcp.h"
#include "ccb_cli.h"
#include <unistd.h>
#include <sys/stat.h>

#define CCB_CMDLINE_SHA256 "2d2d50857e4eb553af5a6dc3ad507a17adf43d115264b1afc116f95c92e5e258"

#define CCB_KOTLIN_VERSION "2.4.21"

// Default SDK for `ccb init` scaffolds and `ccb version` output.
// Single source of truth; the setup default (ccb_cli_setup_run.c)
// carries its own copy until the setup path shares this header.
#define CCB_DEFAULT_COMPILE_SDK 35

// Config format written by `ccb init` and reported by `ccb version`.
#define CCB_CONFIG_FORMAT 1

#define CCB_KOTLIN_URL "https://github.com/JetBrains/kotlin/releases/download/v2.4.21/kotlin-compiler-2.4.21.zip"

#define CCB_KOTLIN_SHA256 "7cc140e76daf416a0424a5557f99afd7ca89ebd463ea1101261e3e01c33e75cd"

#define CCB_R8_VERSION "9.5.28"

#define CCB_R8_URL "https://dl.google.com/dl/android/maven2/com/android/tools/r8/9.5.28/r8-9.5.28.jar"

#define CCB_R8_SHA256 "38a9ffaaebbd17d1514e3ecbff5a85b989bb13c551b9e224c7409514eea84ff5"

typedef struct {
  int json;
  int verbose;
  int dry_run;
  int explain;
  int profile; // --profile (build only: print the per-task table)
  int yes;
  int upgrade;
  int print_env;
  int aab;
  int warnings_as_errors; // --warnings-as-errors (check only)
  const char *config_path;
  const char *variant;
  const char *graph_affected; // --affected INPUT: list tasks affected by it
  const char *explain_why; // --why FILE (explain only: tasks fed by it)
  const char *deps_why; // --why COORD (deps only: chain that brought it in)
  const char *command;
  const char *positional;
  const char *positional2; // second positional (cache explain task, bench arg)
  const char *init_package;
  const char *init_name;
  // --trace FILE (lsp only: apply the trace overlay).
  const char *trace;
  // --screen NAME (tui only: the screen selected at open).
  const char *tui_screen;
  int kotlinc_daemon_on;
  int kotlinc_daemon_off;
  int help;
} ccb_args;

typedef struct {
  const char *rel;
  const char *content;
} ccb_scaffold_file;

typedef enum {
  CCB_JDKINST_NONE,
  CCB_JDKINST_TERMUX,
  CCB_JDKINST_APT,
  CCB_JDKINST_DNF,
  CCB_JDKINST_YUM,
  CCB_JDKINST_PACMAN,
  CCB_JDKINST_ZYPPER,
  CCB_JDKINST_APK
} ccb_jdkinst;

typedef struct {
  ccb_jdkinst kind;
  const char *display;  // "pkg", "apt-get", ... (string literal, not owned)
  char *path;           // resolved installer binary (owned)
  char *sudo_path;      // resolved sudo (owned, NULL unless needs_sudo)
  int needs_sudo;       // distro installer, not running as root
} ccb_jdkinst_info;

#define CCB_RENDIIX_LIST "etc/apt/sources.list.d/rendiix.list"

#define CCB_RENDIIX_LINE "deb https://rendiix.github.io android-tools termux"

#define CCB_RENDIIX_KEY_URL "https://rendiix.github.io/rendiix.gpg"

typedef struct {
  ccb_args *a;
  ccb_config *cfg;
  const char *sdk_home;
  char *default_home;
  char *sdkmanager;
  long compile_sdk;
  const char *build_tools;
  ccb_str platform;
  ccb_str bt;
} ccb_setup_ctx;

typedef struct {
  const char *tool;
  const char *pkg;
  const char *arg;
  int needs_repo;
  int needed;
} ccb_host_tool;

typedef struct {
  int exists;
  int has_classes;
  size_t res_files;
  size_t r_symbols;
  size_t assets;
} ccb_aar_summary;

extern const char *CCB_USAGE;

// Print one command's help page to stdout (ccb_cli_help.c).
// Returns 1 when the command has a page, 0 when it does not.
int ccb_print_help_for(const char *name);

void ccb_print_diags_human(ccb_diag_list *diags);
void ccb_print_diags(ccb_args *a, ccb_diag_list *diags);
void ccb_print_warnings(ccb_args *a, ccb_diag_list *warnings);
ccb_config *ccb_load_config_or_die(ccb_args *a, ccb_diag_list *diags);
char *ccb_find_sdkmanager(const char *sdk_home);
int ccb_setup_missing_components(const char *sdk_home, long compile_sdk,
    const char *build_tools, const char **names);
int ccb_download_cached(const char *url, const char *dest, const char *expected_sha);
void ccb_detect_jdkinst(ccb_jdkinst_info *out);
int ccb_run_jdkinst_cmd(const ccb_jdkinst_info *inst, char *const cmd[]);
int ccb_install_jdk(const ccb_jdkinst_info *inst);
int ccb_prompt_yes(const char *question);
char *ccb_derive_java_home(const char *java_path);
void ccb_configure_java_home(const char *java_path);
int ccb_setup_probe_kotlinc(const ccb_config *cfg, const char *sdk_home,
    char **path_out, char **version_out);
int ccb_setup_install_kotlinc(const char *sdk_home);
int ccb_setup_install_r8(const char *sdk_home);
int ccb_setup_install_ndk(const char *sdk_home, const char *sdkmanager, const char *version);
int ccb_env_nonempty(const char *name);
int ccb_tool_runs(const char *path, const char *arg);
int ccb_path_tool_runs(const char *name, const char *arg);
int ccb_termux_repo_present(void);
int ccb_setup_install_system_tool(const ccb_jdkinst_info *inst, const char *pkg_name, int needs_repo);
int ccb_cmd_setup(ccb_args *a);
int ccb_cmd_apk(ccb_args *a);
int ccb_cmd_check(ccb_args *a);
int ccb_cmd_build(ccb_args *a);
int ccb_cmd_graph(ccb_args *a);
int ccb_cmd_explain(ccb_args *a);
int ccb_cmd_cache(ccb_args *a);
int ccb_cmd_bench(ccb_args *a);
int ccb_cmd_deps(ccb_args *a);
int ccb_cmd_daemon(ccb_args *a);
int ccb_cmd_clean(ccb_args *a);
int ccb_cmd_doctor(ccb_args *a);
char *ccb_find_adb(ccb_config *cfg, ccb_diag_list *diags, ccb_diag_list *warnings);
// One attached device: serial plus model when `adb devices -l`
// reports one. Parsed by ccb_parse_adb_devices, freed with
// ccb_free_devices.
typedef struct {
  char *serial;
  char *model;
} ccb_adb_device;
size_t ccb_parse_adb_devices(const char *text, ccb_adb_device **out);
void ccb_free_devices(ccb_adb_device *devices, size_t n);
int ccb_parse_device_choice(const char *line, size_t count);
char *ccb_pick_device(const char *adb, ccb_diag_list *diags);
// Preferred device for this run: the temporary choice while fresh,
// else the stored default. Returns a pointer into one of the
// inputs, or NULL. `now` is seconds since the epoch.
const char *ccb_device_preferred(const char *temp_serial, long temp_time,
  long now, const char *default_serial);
char *ccb_device_read_default(void);
int ccb_device_write_default(const char *serial);
int ccb_device_clear_default(void);
int ccb_device_read_temp(char **serial, long *when);
int ccb_device_write_temp(const char *serial, long when);
int ccb_device_clear_temp(void);
int ccb_cmd_install(ccb_args *a);
int ccb_cmd_run(ccb_args *a);
int ccb_cmd_logcat(ccb_args *a);
int ccb_cmd_device(ccb_args *a);
int ccb_cmd_tui(ccb_args *a);
int ccb_cmd_watch(ccb_args *a);

// Runs argv, printing its stderr on failure. Returns 1 on success.
int ccb_run_quiet(char *const argv[]);
// Runs <path> -version and parses the kotlinc version from stderr.
// Returns the version (owned) or NULL when it cannot be determined.
char *ccb_kotlinc_version_of(const char *path);
// Runs `unzip -q zip -d dir`. Returns 1 on success.
int ccb_unzip_to(const char *zip, const char *dir);
// Frees the owned paths of a detected installer.
void ccb_jdkinst_free(ccb_jdkinst_info *inst);
// Downloads url to dest (cached + checksum-verified); on failure
// prints the error and returns the ccb_download_cached code
// (0, -1 download failure, -2 checksum failure). what names the
// download in the checksum message ("kotlinc archive", "r8 jar").
int ccb_download_checked(const char *url, const char *dest,
  const char *sha, const char *what);

// JSON object-field builders. Each appends ,"key":value to an object
// under construction, tracking whether a comma is needed in *first
// (start it at 1 after writing '{'). String values are escaped; a
// NULL string renders as null. _raw takes pre-built JSON.
static inline void ccb_json_comma(ccb_str *s, int *first) {
  if (!*first) {
    ccb_str_append_c(s, ',');
  }
  *first = 0;
}

static inline void ccb_json_field_str(ccb_str *s, int *first,
    const char *key, const char *value) {
  ccb_json_comma(s, first);
  ccb_str_append_c(s, '"');
  ccb_str_append(s, key);
  ccb_str_append(s, "\":");
  if (value != NULL) {
    ccb_json_escape(s, value);
  } else {
    ccb_str_append(s, "null");
  }
}

static inline void ccb_json_field_int(ccb_str *s, int *first,
    const char *key, long value) {
  ccb_json_comma(s, first);
  ccb_str_appendf(s, "\"%s\":%ld", key, value);
}

static inline void ccb_json_field_bool(ccb_str *s, int *first,
    const char *key, int value) {
  ccb_json_comma(s, first);
  ccb_str_appendf(s, "\"%s\":%s", key, value ? "true" : "false");
}

static inline void ccb_json_field_raw(ccb_str *s, int *first,
    const char *key, const char *value) {
  ccb_json_comma(s, first);
  ccb_str_appendf(s, "\"%s\":%s", key, value);
}

#endif // CCB_CLI_INTERNAL_H
