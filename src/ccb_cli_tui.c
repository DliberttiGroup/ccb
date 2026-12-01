// ccb_cli_tui: `ccb tui` command handler. Split from ccb_cli.c.
// The panel itself lives in ccb_analyze_tree.c (an_tree_run); this
// file is only the CLI caller: argument checks, project discovery,
// and the root directory the server initializes at.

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
#include "ccb_panel.h"
#include "ccb_analyze_tree.h"
#include "ccb_zip.h"
#include "ccb_cli.h"
#include <unistd.h>
#include <sys/stat.h>
#include "ccb_cli_internal.h"

// `ccb tui [--trace FILE] [--screen NAME]`: open the panel for
// the project found by upward search. With no flags it opens the
// five-view panel (tasks, diagnostics, modules, dependencies,
// cache); with --trace or --screen it opens the live logic-tree
// panel instead, which spawns `ccb lsp` as a child and renders
// the tree it publishes. `q` quits and restores the terminal.
// Exit 0 on a clean quit, 1 when the start screen names no screen
// or the server ends without publishing, 2 on usage/config errors
// and when stdin or stdout is not a TTY.
int ccb_cmd_tui(ccb_args *a) {
  char cwd[4096];
  char *path = NULL;
  char *root = NULL;
  int rc = 0;
  if (a->positional != NULL) {
    fprintf(stderr, "error: tui takes only --trace and --screen\n");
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
  root = ccb_dirname(path);
  if (a->trace == NULL && a->tui_screen == NULL) {
    rc = ccb_panel_run(root, path);
  } else {
    rc = an_tree_run(NULL, root, a->trace, a->tui_screen);
  }
  free(path);
  free(root);
  return rc;
}
