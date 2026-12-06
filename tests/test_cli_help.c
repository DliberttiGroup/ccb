// CLI-level tests for `ccb help`: every command has a page, `ccb help
// <cmd>` prints the same page as `ccb <cmd> --help`, and the top-level
// overview groups the commands with a usage line, global options, and
// examples. No toolchain, no build: fast.
// Takes the ccb binary as argv[1] (CTest passes $<TARGET_FILE:ccb>).
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int str_contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

static int str_starts(const char *hay, const char *prefix) {
  return hay != NULL && prefix != NULL &&
    strncmp(hay, prefix, strlen(prefix)) == 0;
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

// One entry per help page: the word `ccb help` takes, the usage line
// the page must start with, whether the page lists options, and the
// usage fragment the overview lists (NULL when it matches the page:
// only build trims its overview fragment).
static const struct {
  const char *word;
  const char *usage;
  int has_opts;
  const char *overview;
} pages[] = {
  { "apk", "usage: ccb apk <file> [--json]", 1, NULL },
  { "init", "usage: ccb init [dir] [--package PKG] [--name NAME]", 1, NULL },
  { "setup", "usage: ccb setup [--yes] [--upgrade] [--print-env]", 1, NULL },
  { "check", "usage: ccb check [--warnings-as-errors]", 1, NULL },
  { "build", "usage: ccb build [--aab] [--profile]", 1,
    "build [--aab] [--profile] [--kotlinc-daemon]" },
  { "graph", "usage: ccb graph [--aab] [--affected INPUT]", 1, NULL },
  { "explain", "usage: ccb explain <task> [--why FILE]", 1, NULL },
  { "cache", "usage: ccb cache explain <task>", 1, NULL },
  { "deps", "usage: ccb deps [--why COORD]", 1, NULL },
  { "bench", "usage: ccb bench [all|hello|showcase|modules N] [FILE]", 0, NULL },
  { "clean", "usage: ccb clean", 1, NULL },
  { "daemon", "usage: ccb daemon stop", 1, NULL },
  { "doctor", "usage: ccb doctor", 1, NULL },
  { "install", "usage: ccb install", 1, NULL },
  { "run", "usage: ccb run", 1, NULL },
  { "logcat", "usage: ccb logcat", 1, NULL },
  { "lsp", "usage: ccb lsp [--trace FILE]", 1, NULL },
  { "mcp", "usage: ccb mcp", 1, NULL },
  { "tui", "usage: ccb tui [--trace FILE] [--screen NAME]", 1, NULL },
  { "watch", "usage: ccb watch", 1, NULL },
  { "newc", "usage: ccb newc", 0, NULL },
  { "version", "usage: ccb version", 1, NULL },
  { "help", "usage: ccb help [command]", 0, NULL },
};

int main(int argc, char **argv) {
  char *bin = find_binary(argc, argv);
  ccb_proc_result r;
  ccb_proc_result r2;
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping cli help tests\n");
    TEST_MAIN_END();
  }
  // The overview: grouped, with global options and examples.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "help", NULL };
    CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
  }
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "usage: ccb "));
  CHECK(str_contains(r.out, "Start a project:"));
  CHECK(str_contains(r.out, "Build:"));
  CHECK(str_contains(r.out, "Device:"));
  CHECK(str_contains(r.out, "Inspect:"));
  CHECK(str_contains(r.out, "Workflows:"));
  CHECK(str_contains(r.out, "Other:"));
  CHECK(str_contains(r.out, "Global options:"));
  CHECK(str_contains(r.out, "Examples:"));
  CHECK(str_contains(r.out, "See `ccb help <command>`"));
  // The overview still carries the usage fragment of every
  // command, so `ccb help` alone shows the syntax.
  for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++) {
    const char *frag = pages[i].overview != NULL ? pages[i].overview
      : pages[i].usage + strlen("usage: ccb ");
    CHECK(str_contains(r.out, frag));
  }
  ccb_proc_result_free(&r);
  // Every command has a page, and `help <cmd>` matches `<cmd> --help`.
  for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++) {
    memset(&r, 0, sizeof(r));
    {
      char *args[] = { bin, "help", (char *)pages[i].word, NULL };
      CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
    }
    CHECK(r.exit_code == 0);
    CHECK(str_starts(r.out, pages[i].usage));
    CHECK(str_contains(r.out, "Examples:"));
    if (pages[i].has_opts) {
      CHECK(str_contains(r.out, "Options:"));
    }
    memset(&r2, 0, sizeof(r2));
    {
      char *args[] = { bin, (char *)pages[i].word, "--help", NULL };
      CHECK(ccb_proc_run(args, NULL, NULL, &r2) == CCB_OK);
    }
    CHECK(r2.exit_code == 0);
    CHECK(r2.out != NULL && r.out != NULL &&
      strcmp(r.out, r2.out) == 0);
    ccb_proc_result_free(&r);
    ccb_proc_result_free(&r2);
  }
  // `help cache explain` and `help daemon stop` show the same pages.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "help", "cache", "explain", NULL };
    CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
  }
  CHECK(r.exit_code == 0);
  CHECK(str_starts(r.out, "usage: ccb cache explain <task>"));
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "help", "daemon", "stop", NULL };
    CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
  }
  CHECK(r.exit_code == 0);
  CHECK(str_starts(r.out, "usage: ccb daemon stop"));
  ccb_proc_result_free(&r);
  // Unknown command: the overview, exit 0 (unchanged fallback).
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "help", "bogus", NULL };
    CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
  }
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "usage: ccb "));
  ccb_proc_result_free(&r);
  {
    char *args[] = { bin, "newc", NULL };
    CHECK(ccb_proc_run(args, NULL, NULL, &r) == CCB_OK);
    CHECK(r.exit_code == 0);
    CHECK_STR_EQ(r.out, "coming soon\n");
    CHECK_STR_EQ(r.err, "");
    ccb_proc_result_free(&r);
  }
  free(bin);
  TEST_MAIN_END();
}
