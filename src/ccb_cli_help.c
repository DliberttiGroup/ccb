// ccb_cli_help: top-level and per-command help text.
//
// Help is data, not logic: the top-level overview groups every
// command by workflow, and one table holds each command's usage
// line, description, options, and examples. `ccb help <command>`
// and `ccb <command> --help` print the same page. No colors: help
// must read the same piped, redirected, or on a bare terminal.
// Every command and flag the CLI accepts appears here: the overview
// lists the common syntax per command, the command page lists the
// full syntax and only the flags that command honors.

#include "ccb_common.h"
#include "ccb_cli.h"
#include "ccb_cli_internal.h"
#include <stdio.h>
#include <string.h>

// The top-level overview: what CCB is, the commands grouped by
// workflow, the global options, and examples. Bare `ccb` prints
// this to stderr (exit 2); `ccb help` and `ccb --help` print it
// to stdout (exit 0).
const char *CCB_USAGE =
  "CCB — a fast, headless build system for Android apps.\n"
  "\n"
  "usage: ccb [--json] [--verbose] [--config PATH] [--variant debug|release]\n"
  "           [--dry-run] [--explain] <command> [args]\n"
  "\n"
  "Start a project:\n"
  "  init [dir] [--package PKG] [--name NAME]      scaffold a new project\n"
  "  setup [--yes] [--upgrade] [--print-env]       install missing SDK components\n"
  "  doctor                                        report toolchain status\n"
  "\n"
  "Build:\n"
  "  build [--aab] [--profile] [--kotlinc-daemon]  build the APK (or .aab)\n"
  "  check [--warnings-as-errors]                  validate config, report warnings\n"
  "  graph [--aab] [--affected INPUT]              print the build plan\n"
  "  explain <task> [--why FILE]                   why a task ran or skipped\n"
  "  cache explain <task>                          why a task is cached, or not\n"
  "  deps [--why COORD]                            show the dependency tree\n"
  "  bench [all|hello|showcase|modules N] [FILE]   run the benchmark suite\n"
  "  clean                                         remove the build directory\n"
  "  daemon stop                                   stop the kotlinc daemon\n"
  "\n"
  "Device:\n"
  "  install                                       adb install the built APK\n"
  "  run                                           install + launch the app\n"
  "  logcat                                        stream device logs\n"
  "  device list|set|clear                         manage the default device\n"
  "\n"
  "Inspect:\n"
  "  apk <file> [--json]                           inspect an APK file\n"
  "\n"
  "Workflows:\n"
  "  tui [--trace FILE] [--screen NAME]            open the project panel\n"
  "  watch                                         rebuild on save\n"
  "  lsp [--trace FILE]                            logic-tree server (JSON-RPC)\n"
  "  mcp                                           MCP server for LLMs (JSON-RPC)\n"
  "\n"
  "Other:\n"
  "  newc                                          coming soon\n"
  "  version                                       print the version\n"
  "  help [command]                                print help for a command\n"
  "\n"
  "Global options:\n"
  "  --json                      print machine-readable JSON events instead of text\n"
  "  --verbose                   print extra detail\n"
  "  --config PATH               use this ccb.toml instead of the discovered one\n"
  "  --variant debug|release     use this variant (default: debug)\n"
  "  --dry-run                   print the commands without running them\n"
  "  --explain                   print why each task runs or is skipped\n"
  "\n"
  "Examples:\n"
  "  ccb init my-app\n"
  "  ccb build\n"
  "  ccb build --variant release\n"
  "  ccb run\n"
  "\n"
  "See `ccb help <command>` for per-command usage and options.\n";

// One command's help page. usage is the text after "ccb ";
// desc is the paragraph; opts and examples are whole sections
// (each ends with \n) or NULL when the command has none.
typedef struct {
  const char *name;
  const char *usage;
  const char *desc;
  const char *opts;
  const char *examples;
} ccb_help_entry;

static const ccb_help_entry ccb_help_entries[] = {
  {
    "apk",
    "apk <file> [--json]",
    "Report an APK's size, manifest, signature, alignment, and dex\n"
    "contents. Exits 1 when the APK has a defect, 0 otherwise.\n",
    "Options:\n"
    "  --json                      print machine-readable JSON events instead of text\n",
    "Examples:\n"
    "  ccb apk build/outputs/debug/app.apk\n"
    "  ccb apk --json build/outputs/debug/app.apk\n",
  },
  {
    "init",
    "init [dir] [--package PKG] [--name NAME]",
    "Scaffold a new project in dir (default: the current directory).\n"
    "\n"
    "Defaults: min_sdk 26, target_sdk 35, compile_sdk 35.\n"
    "The scaffold layout sets android:fitsSystemWindows=\"true\" on the\n"
    "root view, so content does not draw under the status bar.\n"
    "Existing files are left untouched; a directory with ccb.toml\n"
    "already in it fails instead of overwriting.\n",
    "Options:\n"
    "  --package PKG               application id (default: com.example.hello)\n"
    "  --name NAME                 display name (default: hello)\n"
    "  --json                      print one init JSON object, not created lines\n",
    "Examples:\n"
    "  ccb init\n"
    "  ccb init my-app --package com.example.myapp\n",
  },
  {
    "setup",
    "setup [--yes] [--upgrade] [--print-env]",
    "Install missing SDK components (platform, build-tools, NDK,\n"
    "kotlinc, r8) for this project, and accept their licenses.\n",
    "Options:\n"
    "  --yes                       answer yes to prompts (non-interactive)\n"
    "  --upgrade                   upgrade components that are already installed\n"
    "  --print-env                 print SDK exports (ANDROID_HOME, JAVA_HOME)\n"
    "  --verbose                   print extra detail\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb setup\n"
    "  ccb setup --yes\n",
  },
  {
    "check",
    "check [--warnings-as-errors]",
    "Validate the config and toolchain, and report project\n"
    "warnings. Exits 1 on errors, or on warnings with\n"
    "--warnings-as-errors; exits 3 when the toolchain cannot\n"
    "be resolved.\n",
    "Options:\n"
    "  --warnings-as-errors        treat any warning as an error\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --verbose                   print extra detail\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     check this variant (default: debug)\n",
    "Examples:\n"
    "  ccb check\n"
    "  ccb check --warnings-as-errors\n",
  },
  {
    "build",
    "build [--aab] [--profile] [--kotlinc-daemon] [--no-kotlinc-daemon]",
    "Build the APK (or .aab with --aab).\n",
    "Options:\n"
    "  --aab                       build an .aab instead of an .apk\n"
    "  --profile                   print per-task times (see docs/profiler.md)\n"
    "  --kotlinc-daemon            compile Kotlin through a persistent daemon\n"
    "  --no-kotlinc-daemon         compile Kotlin without a daemon\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --verbose                   print extra detail\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     build this variant (default: debug)\n"
    "  --dry-run                   print the commands without running them\n"
    "  --explain                   print why each task runs or is skipped\n",
    "Examples:\n"
    "  ccb build\n"
    "  ccb build --variant release\n"
    "  ccb build --aab\n"
    "  ccb build --profile\n",
  },
  {
    "graph",
    "graph [--aab] [--affected INPUT]",
    "Print the build plan (the task graph in execution order)\n"
    "without building. With --affected, list the tasks a changed\n"
    "input invalidates instead.\n",
    "Options:\n"
    "  --aab                       use the .aab task graph\n"
    "  --affected INPUT            show the tasks a changed input invalidates\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     show this variant's plan (default: debug)\n",
    "Examples:\n"
    "  ccb graph\n"
    "  ccb graph --affected src/main/kotlin/MainActivity.kt\n",
  },
  {
    "explain",
    "explain <task> [--why FILE]",
    "Explain why a task ran or skipped on the last build.\n"
    "With --why, list the tasks a file feeds instead.\n",
    "Options:\n"
    "  --why FILE                  list the tasks a file feeds (instead of a task)\n"
    "  --aab                       use the .aab task graph\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     explain this variant's last build (default: debug)\n",
    "Examples:\n"
    "  ccb explain dex\n"
    "  ccb explain --why src/main/kotlin/MainActivity.kt\n",
  },
  {
    "cache",
    "cache explain <task>",
    "Explain why a task is (or is not) cached: fingerprint,\n"
    "inputs, and toolchain. Tasks that always run (config,\n"
    "dexcheck) have no cache verdict to give.\n",
    "Options:\n"
    "  --aab                       use the .aab task graph\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     explain this variant's cache (default: debug)\n",
    "Examples:\n"
    "  ccb cache explain dex\n",
  },
  {
    "deps",
    "deps [--why COORD]",
    "Show the resolved dependency tree, conflicts, and the\n"
    "heaviest dependency. Cache-only: run `ccb setup` first to\n"
    "prefetch. --json is not supported yet.\n",
    "Options:\n"
    "  --why COORD                 show why a dependency is on the tree\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     show this variant's tree (default: debug)\n",
    "Examples:\n"
    "  ccb deps\n"
    "  ccb deps --why androidx.core:core-ktx:1.13.1\n",
  },
  {
    "bench",
    "bench [all|hello|showcase|modules N] [FILE]",
    "Run the benchmark suite (default target: all). `modules N`\n"
    "benches a synthetic project with N modules. FILE is the\n"
    "results file (default: benchmarks/results-<time>.txt).\n"
    "Runs inside the CCB source tree.\n",
    NULL,
    "Examples:\n"
    "  ccb bench\n"
    "  ccb bench hello\n"
    "  ccb bench modules 25\n",
  },
  {
    "clean",
    "clean",
    "Remove the build directory (and stop the kotlinc daemon).\n",
    "Options:\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb clean\n",
  },
  {
    "daemon",
    "daemon stop",
    "Stop the kotlinc daemon for this project. Exits 0 whether\n"
    "a daemon was stopped or none was running; exits 1 when the\n"
    "stop itself fails.\n",
    "Options:\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb daemon stop\n",
  },
  {
    "device",
    "device list | device set <serial> | device clear",
    "Manage the default device for install, run, and logcat.\n"
    "\n"
    "The default is stored per machine, never in ccb.toml: a serial\n"
    "is machine-specific and must not be committed. Device commands\n"
    "use the default silently when it is attached, even when other\n"
    "devices are paired. When it is not attached, they offer another\n"
    "attached device instead; saying no to making that the new\n"
    "default remembers it for 30 minutes only.\n",
    NULL,
    "Examples:\n"
    "  ccb device list\n"
    "  ccb device set 100.115.6.50:35773\n"
    "  ccb device clear\n",
  },
  {
    "doctor",
    "doctor",
    "Report toolchain status: project, SDK, build-tools, aapt2,\n"
    "zipalign, platform, kotlinc, java, and NDK when configured.\n"
    "Without a project, reports the environment toolchain only.\n",
    "Options:\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb doctor\n"
    "  ccb doctor --json\n",
  },
  {
    "install",
    "install",
    "Adb install the built APK. Fails when no APK exists yet\n"
    "(run `ccb build` first).\n",
    "Options:\n"
    "  --dry-run                   print the adb command without running it\n"
    "  --verbose                   print extra detail\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     install this variant's APK (default: debug)\n",
    "Examples:\n"
    "  ccb install\n"
    "  ccb install --variant release\n",
  },
  {
    "run",
    "run",
    "Build, install, and launch the app.\n",
    "Options:\n"
    "  --kotlinc-daemon            compile Kotlin through a persistent daemon\n"
    "  --no-kotlinc-daemon         compile Kotlin without a daemon\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --verbose                   print extra detail\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     run this variant (default: debug)\n"
    "  --dry-run                   print the commands without running them\n"
    "  --explain                   print why tasks run, without installing\n",
    "Examples:\n"
    "  ccb run\n"
    "  ccb run --variant release\n",
  },
  {
    "logcat",
    "logcat",
    "Stream device logs (adb logcat). Works without a project;\n"
    "with one, adb is found for that project.\n",
    "Options:\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb logcat\n",
  },
  {
    "lsp",
    "lsp [--trace FILE]",
    "Run the logic-tree server (JSON-RPC over stdio) for the\n"
    "project found by upward search.\n",
    "Options:\n"
    "  --trace FILE                write a trace of server traffic to FILE\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb lsp\n",
  },
  {
    "mcp",
    "mcp",
    "Run the MCP server for LLMs (JSON-RPC over stdio) for the\n"
    "project found by upward search.\n",
    "Options:\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb mcp\n",
  },
  {
    "tui",
    "tui [--trace FILE] [--screen NAME]",
    "Open the project panel (needs a terminal; q quits).\n"
    "With --trace or --screen, open the logic-tree view instead.\n",
    "Options:\n"
    "  --trace FILE                open the logic-tree view, tracing to FILE\n"
    "  --screen NAME               open the logic-tree view at screen NAME\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n",
    "Examples:\n"
    "  ccb tui\n"
    "  ccb tui --screen tasks\n",
  },
  {
    "watch",
    "watch",
    "Rebuild on save: watch the build inputs and rebuild the\n"
    "affected tasks on change. Ctrl-C stops.\n",
    "Options:\n"
    "  --aab                       rebuild the .aab task graph\n"
    "  --json                      print machine-readable JSON events instead of text\n"
    "  --verbose                   print extra detail (list the watched roots)\n"
    "  --config PATH               use this ccb.toml instead of the discovered one\n"
    "  --variant debug|release     rebuild this variant (default: debug)\n",
    "Examples:\n"
    "  ccb watch\n",
  },
  {
    "newc",
    "newc",
    "coming soon\n",
    NULL,
    "Examples:\n"
    "  ccb newc\n",
  },
  {
    "version",
    "version",
    "Print the version, config format, default compile SDK,\n"
    "and kotlinc version.\n",
    "Options:\n"
    "  --json                      print machine-readable JSON events instead of text\n",
    "Examples:\n"
    "  ccb version\n",
  },
  {
    "help",
    "help [command]",
    "Print help for a command, or the top-level overview when\n"
    "no command is given.\n",
    NULL,
    "Examples:\n"
    "  ccb help\n"
    "  ccb help build\n",
  },
};

// Print one command's page to stdout. Returns 1 when the command
// has a page, 0 when it does not (caller falls back to CCB_USAGE).
int ccb_print_help_for(const char *name) {
  if (name == NULL) {
    return 0;
  }
  for (size_t i = 0; i < sizeof(ccb_help_entries) / sizeof(*ccb_help_entries); i++) {
    if (strcmp(name, ccb_help_entries[i].name) != 0) {
      continue;
    }
    printf("usage: ccb %s\n\n", ccb_help_entries[i].usage);
    fputs(ccb_help_entries[i].desc, stdout);
    if (ccb_help_entries[i].opts != NULL) {
      fputs("\n", stdout);
      fputs(ccb_help_entries[i].opts, stdout);
    }
    if (ccb_help_entries[i].examples != NULL) {
      fputs("\n", stdout);
      fputs(ccb_help_entries[i].examples, stdout);
    }
    return 1;
  }
  return 0;
}
