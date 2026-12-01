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
#include "ccb_cli_internal.h"

// ccb_cli implementation, part 1: arg parsing, diag output, init, setup.

// SHA-256 of the official cmdline-tools Linux zip used by `ccb setup`
// to bootstrap an SDK. Verified against the complete download
// (commandlinetools-linux-11076708_latest.zip, 153607504 bytes).

const char *CCB_USAGE =
  "usage: ccb [--json] [--verbose] [--config PATH] [--variant debug|release]\n"
  "           [--dry-run] [--explain] <command> [args]\n"
  "\n"
  "commands:\n"
  "  apk <file> [--json]                        report size, manifest,\n"
  "                                            signature, alignment, dex\n"
  "  init [dir] [--package PKG] [--name NAME]  scaffold a new project\n"
  "  setup [--yes] [--upgrade] [--print-env]  install missing SDK components\n"
  "  check [--warnings-as-errors]              validate config + toolchain\n"
  "                                            and report project warnings\n"
  "  build [--aab] [--profile]\n"
  "        [--kotlinc-daemon] [--no-kotlinc-daemon]\n"
  "                                            build the APK (or .aab with --aab);\n"
  "                                            with --profile, print the per-task\n"
  "                                            time table (see profiler.md)\n"
  "  graph [--aab] [--affected INPUT]          print the build plan (task graph\n"
  "                                            in execution order) without building;\n"
  "                                            with --affected, list the tasks a\n"
  "                                            changed input invalidates instead\n"
  "  explain <task> [--why FILE]               why a task ran or skipped on the\n"
  "                                            last build; with --why, list the\n"
  "                                            tasks a file feeds instead\n"
  "  cache explain <task>                      why a task is (or is not) cached:\n"
  "                                            fingerprint, inputs, toolchain\n"
  "  bench [all|hello|showcase|modules N] [FILE]\n"
  "                                            run the benchmark suite\n"
  "  deps [--why COORD]                        show the resolved dependency tree,\n"
  "                                            conflicts, and heaviest dependency\n"
  "  clean                                     remove the build directory\n"
  "                                            (and stop the kotlinc daemon)\n"
  "  daemon stop                               stop the kotlinc daemon\n"
  "  doctor                                    report toolchain status\n"
  "  install                                   adb install the built APK\n"
  "  run                                       install + launch the app\n"
  "  logcat                                    stream device logs\n"
  "  lsp [--trace FILE]                      logic-tree server\n"
  "                                            (JSON-RPC over stdio)\n"
  "  mcp                                       MCP server for LLMs\n"
  "                                            (JSON-RPC over stdio)\n"
  "  tui [--trace FILE] [--screen NAME]      open the project panel\n"
  "                                            (needs a terminal; q quits;\n"
  "                                            --trace/--screen open the\n"
  "                                            logic-tree view instead)\n"
  "  watch                                     rebuild on save: watch the\n"
  "                                            build inputs and rebuild the\n"
  "                                            affected tasks on change\n"
  "  version                                   print the version\n"
  "  help [command]                            print help for a command\n";

const char *CCB_INIT_USAGE =
  "usage: ccb init [dir] [--package PKG] [--name NAME]\n"
  "\n"
  "Scaffold a new project in dir (default: the current directory).\n"
  "\n"
  "  --package PKG  application id (default: com.example.hello)\n"
  "  --name NAME    display name (default: hello)\n"
  "  --json         print one init JSON object instead of created lines\n"
  "\n"
  "Defaults: min_sdk 26, target_sdk 35, compile_sdk 35.\n"
  "The scaffold layout sets android:fitsSystemWindows=\"true\" on the\n"
  "root view, so content does not draw under the status bar.\n"
  "Existing files are left untouched; a directory with ccb.toml\n"
  "already in it fails instead of overwriting.\n";

void ccb_print_diags_human(ccb_diag_list *diags) {
  for (size_t i = 0; i < diags->count; i++) {
    ccb_diag *d = &diags->items[i];
    fprintf(stderr, "error %s [%s]", d->code, d->phase);
    if (d->task_id != NULL) {
      fprintf(stderr, " [task %s]", d->task_id);
    }
    fprintf(stderr, ": %s\n", d->message);
    if (d->file != NULL) {
      fprintf(stderr, "  at %s", d->file);
      if (d->line > 0) {
        fprintf(stderr, ":%ld", d->line);
      }
      fprintf(stderr, "\n");
    }
    if (d->command != NULL) {
      fprintf(stderr, "  command: %s\n", d->command);
    }
    if (d->suggestion != NULL) {
      fprintf(stderr, "  suggestion: %s\n", d->suggestion);
    }
  }
}

static void ccb_print_diags_json(ccb_diag_list *diags) {
  for (size_t i = 0; i < diags->count; i++) {
    ccb_diag *d = &diags->items[i];
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append_c(&s, '{');
    int first = 1;
    ccb_json_field_str(&s, &first, "event", "diagnostic");
    ccb_json_field_str(&s, &first, "code", d->code);
    ccb_json_field_str(&s, &first, "phase", d->phase);
    ccb_json_field_str(&s, &first, "message", d->message);
    if (d->file != NULL) {
      ccb_json_field_str(&s, &first, "file", d->file);
      ccb_json_field_int(&s, &first, "line", d->line);
    }
    if (d->command != NULL) {
      ccb_json_field_str(&s, &first, "command", d->command);
    }
    if (d->suggestion != NULL) {
      ccb_json_field_str(&s, &first, "suggestion", d->suggestion);
    }
    if (d->task_id != NULL) {
      ccb_json_field_str(&s, &first, "task", d->task_id);
    }
    ccb_str_append(&s, "}\n");
    fputs(s.buf, stdout);
    ccb_str_free(&s);
  }
}

void ccb_print_diags(ccb_args *a, ccb_diag_list *diags) {
  if (a->json) {
    ccb_print_diags_json(diags);
  } else {
    ccb_print_diags_human(diags);
  }
}

// Load config for commands that need it. Prints diags, returns NULL on
// failure (caller maps to exit code 2).
ccb_config *ccb_load_config_or_die(ccb_args *a, ccb_diag_list *diags) {
  char cwd[4096];
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    ccb_diag d = ccb_diag_make("CCB-E1009", "config", "cannot determine working directory");
    ccb_diag_list_push(diags, &d);
    return NULL;
  }
  char *path = NULL;
  if (ccb_config_discover(cwd, a->config_path, &path) != CCB_OK) {
    ccb_diag d = ccb_diag_make("CCB-E1009", "config",
      a->config_path != NULL ? "config file not found" : "no ccb.toml found in this directory or any parent");
    ccb_diag_list_push(diags, &d);
    return NULL;
  }
  ccb_config *cfg = NULL;
  if (ccb_config_load(path, a->variant, &cfg, diags) != CCB_OK) {
    free(path);
    return NULL;
  }
  free(path);
  return cfg;
}

// ---------- init ----------

static int ccb_write_scaffold_file(const char *dir, const char *rel, const char *content, int *created) {
  char *path = ccb_path_join(dir, rel);
  if (ccb_path_exists(path)) {
    free(path);
    return 0;
  }
  char *parent = ccb_dirname(path);
  if (ccb_mkdir_p(parent) != CCB_OK) {
    free(parent);
    free(path);
    return -1;
  }
  free(parent);
  if (ccb_write_file(path, content, strlen(content)) != CCB_OK) {
    free(path);
    return -1;
  }
  free(path);
  *created = 1;
  return 0;
}

// Scaffold file contents that interpolate the package or name.
typedef struct {
  ccb_str pkg_path;
  ccb_str toml;
  ccb_str manifest;
  ccb_str activity;
  ccb_str kt_path;
  ccb_str strings;
  ccb_str readme;
} scaffold_texts;

static void free_scaffold_texts(scaffold_texts *t) {
  ccb_str_free(&t->pkg_path);
  ccb_str_free(&t->toml);
  ccb_str_free(&t->manifest);
  ccb_str_free(&t->activity);
  ccb_str_free(&t->kt_path);
  ccb_str_free(&t->strings);
  ccb_str_free(&t->readme);
}

static void build_scaffold_texts(scaffold_texts *t, const char *package, const char *name) {
  memset(t, 0, sizeof(*t));
  ccb_str_init(&t->pkg_path);
  for (const char *c = package; *c != '\0'; c++) {
    ccb_str_append_c(&t->pkg_path, *c == '.' ? '/' : *c);
  }
  ccb_str_init(&t->toml);
  ccb_str_append(&t->toml, "ccb_version = 1\n\n[project]\nname = \"");
  ccb_str_append(&t->toml, name);
  ccb_str_append(&t->toml, "\"\npackage = \"");
  ccb_str_append(&t->toml, package);
  ccb_str_append(&t->toml, "\"\nversion = \"1.0\"\nversion_code = 1\nmin_sdk = 26\n");
  ccb_str_appendf(&t->toml, "target_sdk = %d\ncompile_sdk = %d\n",
    CCB_DEFAULT_COMPILE_SDK, CCB_DEFAULT_COMPILE_SDK);
  ccb_str_append(&t->toml, "\n[paths]\nmanifest = \"src/main/AndroidManifest.xml\"\n"
    "res = \"src/main/res\"\nkotlin = \"src/main/kotlin\"\n");
  ccb_str_init(&t->manifest);
  ccb_str_append(&t->manifest, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
    "  package=\"");
  ccb_str_append(&t->manifest, package);
  ccb_str_append(&t->manifest, "\">\n"
    "  <application android:label=\"@string/app_name\" android:theme=\"@style/AppTheme\">\n"
    "    <activity android:name=\".MainActivity\" android:exported=\"true\">\n"
    "      <intent-filter>\n"
    "        <action android:name=\"android.intent.action.MAIN\" />\n"
    "        <category android:name=\"android.intent.category.LAUNCHER\" />\n"
    "      </intent-filter>\n"
    "    </activity>\n"
    "  </application>\n"
    "</manifest>\n");
  ccb_str_init(&t->activity);
  ccb_str_append(&t->activity, "package ");
  ccb_str_append(&t->activity, package);
  ccb_str_append(&t->activity, "\n\nimport android.app.Activity\nimport android.os.Bundle\n\n"
    "class MainActivity : Activity() {\n"
    "  override fun onCreate(savedInstanceState: Bundle?) {\n"
    "    super.onCreate(savedInstanceState)\n"
    "    setContentView(R.layout.activity_main)\n"
    "  }\n"
    "}\n");
  ccb_str_init(&t->kt_path);
  ccb_str_append(&t->kt_path, "src/main/kotlin/");
  ccb_str_append(&t->kt_path, t->pkg_path.buf);
  ccb_str_append(&t->kt_path, "/MainActivity.kt");
  ccb_str_init(&t->strings);
  ccb_str_append(&t->strings, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n"
    "  <string name=\"app_name\">");
  ccb_str_append(&t->strings, name);
  ccb_str_append(&t->strings, "</string>\n"
    "  <string name=\"hello\">Hello from CCB!</string>\n</resources>\n");
  ccb_str_init(&t->readme);
  ccb_str_append(&t->readme, "# ");
  ccb_str_append(&t->readme, name);
  ccb_str_append(&t->readme, "\n\nBuilt with CCB. Build the debug APK with:\n\n```\nccb build\n```\n");
}

static int ccb_cmd_init(ccb_args *a) {
  const char *dir = a->positional == NULL ? "." : a->positional;
  const char *package = a->init_package == NULL ? "com.example.hello" : a->init_package;
  const char *name = a->init_name == NULL ? "hello" : a->init_name;
  if (strcmp(dir, ".") != 0 && ccb_mkdir_p(dir) != CCB_OK) {
    fprintf(stderr, "error: cannot create directory %s\n", dir);
    return 2;
  }
  char *toml_path = ccb_path_join(dir, "ccb.toml");
  if (ccb_path_exists(toml_path)) {
    fprintf(stderr, "error: %s is already a CCB project (ccb.toml exists)\n", dir);
    free(toml_path);
    return 2;
  }
  free(toml_path);
  scaffold_texts t;
  build_scaffold_texts(&t, package, name);
  static const char *layout =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:fitsSystemWindows=\"true\"\n"
    "  android:gravity=\"center\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"@string/hello\" />\n"
    "</LinearLayout>\n";
  static const char *themes =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n"
    "  <style name=\"AppTheme\" parent=\"@android:style/Theme.Material.Light.NoActionBar\" />\n"
    "</resources>\n";
  static const char *gitignore = "/build/\n";
  // One entry per scaffold file; a NULL rel means the MainActivity
  // path, which depends on the package.
  const struct {
    const char *rel;
    const char *content;
  } files[] = {
    { "ccb.toml", t.toml.buf },
    { "src/main/AndroidManifest.xml", t.manifest.buf },
    { NULL, t.activity.buf },
    { "src/main/res/layout/activity_main.xml", layout },
    { "src/main/res/values/strings.xml", t.strings.buf },
    { "src/main/res/values/themes.xml", themes },
    { ".gitignore", gitignore },
    { "README.md", t.readme.buf },
  };
  int created_count = 0;
  int skipped_count = 0;
  int rc = 0;
  for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
    const char *rel = files[i].rel == NULL ? t.kt_path.buf : files[i].rel;
    int created = 0;
    if (ccb_write_scaffold_file(dir, rel, files[i].content, &created) != 0) {
      fprintf(stderr, "error: cannot write %s/%s\n", dir, rel);
      rc = 2;
      break;
    }
    if (created) {
      created_count++;
      if (!a->json) {
        printf("created %s/%s\n", dir, rel);
      }
    } else {
      skipped_count++;
    }
  }
  if (rc == 0) {
    if (a->json) {
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_append_c(&s, '{');
      int first = 1;
      ccb_json_field_str(&s, &first, "event", "init");
      ccb_json_field_str(&s, &first, "dir", dir);
      ccb_json_field_int(&s, &first, "created", created_count);
      ccb_json_field_int(&s, &first, "skipped", skipped_count);
      ccb_str_append(&s, "}\n");
      fputs(s.buf, stdout);
      ccb_str_free(&s);
    } else if (skipped_count > 0) {
      printf("%d files already existed and were left untouched\n", skipped_count);
    }
    if (!a->json) {
      printf("run `ccb build` in %s to build the app\n", dir);
    }
  }
  free_scaffold_texts(&t);
  return rc;
}

// ---------- dispatch ----------

static int ccb_parse_args(int argc, char **argv, ccb_args *a) {
  memset(a, 0, sizeof(*a));
  const struct {
    const char *flag;
    int *slot;
  } bools[] = {
    { "--json", &a->json },
    { "--verbose", &a->verbose },
    { "--dry-run", &a->dry_run },
    { "--explain", &a->explain },
    { "--profile", &a->profile },
    { "--yes", &a->yes },
    { "--upgrade", &a->upgrade },
    { "--print-env", &a->print_env },
    { "--aab", &a->aab },
    { "--warnings-as-errors", &a->warnings_as_errors },
    { "--kotlinc-daemon", &a->kotlinc_daemon_on },
    { "--no-kotlinc-daemon", &a->kotlinc_daemon_off },
    { "--help", &a->help },
  };
  const struct {
    const char *flag;
    const char **slot;
  } values[] = {
    { "--affected", &a->graph_affected },
    { "--why", &a->explain_why },
    { "--config", &a->config_path },
    { "--variant", &a->variant },
    { "--package", &a->init_package },
    { "--name", &a->init_name },
    { "--trace", &a->trace },
    { "--screen", &a->tui_screen },
    { "--why", &a->deps_why },
  };
  for (int i = 1; i < argc; i++) {
    const char *arg = argv[i];
    if (strncmp(arg, "--", 2) == 0) {
      const char *eq = strchr(arg, '=');
      size_t flen = eq == NULL ? strlen(arg) : (size_t)(eq - arg);
      if (flen >= 64) {
        return -1;
      }
      char flag[64];
      memcpy(flag, arg, flen);
      flag[flen] = '\0';
      const char *value = eq == NULL ? NULL : eq + 1;
      int matched = 0;
      for (size_t j = 0; j < sizeof(bools) / sizeof(*bools); j++) {
        if (strcmp(flag, bools[j].flag) == 0) {
          *bools[j].slot = 1;
          matched = 1;
          break;
        }
      }
      if (!matched) {
        // No break: --why is shared by explain (FILE) and deps
        // (COORD), so both slots take the value; each command reads
        // its own, and only one command runs per invocation.
        for (size_t j = 0; j < sizeof(values) / sizeof(*values); j++) {
          if (strcmp(flag, values[j].flag) == 0) {
            if (value == NULL) {
              if (i + 1 >= argc) {
                return -1;
              }
              value = argv[++i];
            }
            *values[j].slot = value;
            matched = 1;
          }
        }
      }
      if (!matched) {
        return -1;
      }
    } else if (a->command == NULL) {
      a->command = arg;
    } else if (a->positional == NULL) {
      a->positional = arg;
    } else if (a->positional2 == NULL) {
      a->positional2 = arg;
    } else {
      return -1;
    }
  }
  return 0;
}

// ---------- lsp ----------

// `ccb lsp [--trace FILE]`: run the analysis LSP server on stdio
// for the project found by upward search. Exit 0 on shutdown+exit,
// 1 on exit/EOF without shutdown, 2 on usage/config errors
// (unreadable trace, no ccb.toml, analysis not applicable).
static int ccb_cmd_lsp(ccb_args *a) {
  char cwd[4096];
  char *path = NULL;
  char *err = NULL;
  ccb_lsp_server *s = NULL;
  int rc = 0;
  if (a->positional != NULL) {
    fprintf(stderr, "error: lsp takes only --trace\n");
    return 2;
  }
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    fprintf(stderr, "error: cannot determine working directory\n");
    return 2;
  }
  if (ccb_config_discover(cwd, a->config_path, &path) != CCB_OK) {
    fprintf(stderr,
      "error: no ccb.toml found in this directory or any parent\n");
    return 2;
  }
  s = ccb_lsp_open(path, a->trace, &err);
  free(path);
  if (s == NULL) {
    fprintf(stderr, "error: %s\n",
      err != NULL ? err : "cannot start lsp server");
    free(err);
    return 2;
  }
  rc = ccb_lsp_run(s, STDIN_FILENO, STDOUT_FILENO);
  ccb_lsp_close(s);
  return rc;
}

// `ccb mcp`: run the MCP server on stdio for the project found by
// upward search. Exit 0 on shutdown+exit, 1 on exit/EOF without
// shutdown, 2 on usage/config errors (no ccb.toml, unreadable
// config).
static int ccb_cmd_mcp(ccb_args *a) {
  char cwd[4096];
  char *path = NULL;
  char *err = NULL;
  ccb_mcp_server *s = NULL;
  int rc = 0;
  if (a->positional != NULL) {
    fprintf(stderr, "error: mcp takes no arguments\n");
    return 2;
  }
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    fprintf(stderr, "error: cannot determine working directory\n");
    return 2;
  }
  if (ccb_config_discover(cwd, a->config_path, &path) != CCB_OK) {
    fprintf(stderr,
      "error: no ccb.toml found in this directory or any parent\n");
    return 2;
  }
  s = ccb_mcp_open(path, &err);
  free(path);
  if (s == NULL) {
    fprintf(stderr, "error: %s\n",
      err != NULL ? err : "cannot start mcp server");
    free(err);
    return 2;
  }
  rc = ccb_mcp_run(s, STDIN_FILENO, STDOUT_FILENO);
  ccb_mcp_close(s);
  return rc;
}

static int ccb_cmd_version(ccb_args *a) {
  if (a->json) {
    printf("{\"event\":\"version\",\"version\":\"%s\",\"config_format\":%d,"
      "\"default_compile_sdk\":%d,\"kotlinc\":\"%s\"}\n", CCB_VERSION,
      CCB_CONFIG_FORMAT, CCB_DEFAULT_COMPILE_SDK, CCB_KOTLIN_VERSION);
  } else {
    printf("ccb %s\n", CCB_VERSION);
    printf("config format: ccb_version %d\n", CCB_CONFIG_FORMAT);
    printf("default compile SDK: android-%d\n", CCB_DEFAULT_COMPILE_SDK);
    printf("kotlinc: %s\n", CCB_KOTLIN_VERSION);
  }
  return 0;
}

static int ccb_cmd_help(ccb_args *a) {
  if (a->positional != NULL && strcmp(a->positional, "init") == 0) {
    fputs(CCB_INIT_USAGE, stdout);
    return 0;
  }
  fputs(CCB_USAGE, stdout);
  return 0;
}

int ccb_cli_main(int argc, char **argv) {
  ccb_args a;
  if (ccb_parse_args(argc, argv, &a) != 0) {
    fputs(CCB_USAGE, stderr);
    return 2;
  }
  if (a.help) {
    if (a.command != NULL && strcmp(a.command, "init") == 0) {
      fputs(CCB_INIT_USAGE, stdout);
    } else {
      fputs(CCB_USAGE, stdout);
    }
    return 0;
  }
  if (a.command == NULL) {
    fputs(CCB_USAGE, stderr);
    return 2;
  }
  static const struct {
    const char *name;
    int (*fn)(ccb_args *a);
  } commands[] = {
    { "apk", ccb_cmd_apk },
    { "init", ccb_cmd_init },
    { "setup", ccb_cmd_setup },
    { "check", ccb_cmd_check },
    { "bench", ccb_cmd_bench },
    { "build", ccb_cmd_build },
    { "cache", ccb_cmd_cache },
    { "graph", ccb_cmd_graph },
    { "deps", ccb_cmd_deps },
    { "clean", ccb_cmd_clean },
    { "daemon", ccb_cmd_daemon },
    { "doctor", ccb_cmd_doctor },
    { "explain", ccb_cmd_explain },
    { "install", ccb_cmd_install },
    { "run", ccb_cmd_run },
    { "logcat", ccb_cmd_logcat },
    { "lsp", ccb_cmd_lsp },
    { "mcp", ccb_cmd_mcp },
    { "tui", ccb_cmd_tui },
    { "watch", ccb_cmd_watch },
    { "version", ccb_cmd_version },
    { "help", ccb_cmd_help },
  };
  for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
    if (strcmp(a.command, commands[i].name) == 0) {
      return commands[i].fn(&a);
    }
  }
  fprintf(stderr, "error: unknown command '%s'\n", a.command);
  fputs(CCB_USAGE, stderr);
  return 2;
}
