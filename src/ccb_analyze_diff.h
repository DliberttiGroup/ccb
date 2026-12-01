// ccb_analyze_diff: compare a live analysis dump against a snapshot
// directory holding snapshot files (one <Screen>.txt box-tree file
// per screen, logic-tree.txt, analyze.json). The current dump is
// produced with exactly the same calls snapshot generation uses
// (box-tree dump, an_render_logic_tree, an_project_json), so a
// snapshot created by the panel diffs identical under --diff.
//
// Return codes (stable):
//   0 = snapshot identical to the current dump
//   1 = differences found (different, missing, or stale files)
//   2 = usage/config error: unreadable snapshot directory, a project
//       with no flow sketches and no Kotlin sources (a diff needs
//       something to compare against, so not-applicable is exit 2
//       here), or an unknown --screen name. Diagnostics for exit 2 go
//       to err_out; warnings about individual unreadable snapshot
//       files go to err_out too but keep the result at 1, never a
//       crash.
// Ownership: out and err_out are caller-initialized ccb_str values
// (fresh/empty); this function appends to them and never frees them.
// out carries the report: the human report, or, when json is nonzero,
// exactly one JSON object with no trailing newline:
//   {"event":"analyze-diff","identical":bool,
//    "files":[{"name":...,"status":"identical|different|missing|stale",
//              "diff":string-or-null}]}
// The diff string is present only for "different" files, and holds
// that file's unified diff. The caller decides where out goes
// (stdout, or a --output file); this module never writes files or
// stdout itself, and never shells out to an external diff binary:
// the line-based LCS diff is implemented in this module.
#ifndef CCB_ANALYZE_DIFF_H
#define CCB_ANALYZE_DIFF_H

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
#include "ccb_str.h"

// Compare the current analysis dump against snapshot_dir. With
// screen_or_null set, compare ONLY that screen's <Screen>.txt file
// (logic-tree.txt and analyze.json are not compared, and other
// snapshot files are not reported stale). json nonzero selects the
// JSON report.
int an_diff_run(const ccb_config *cfg, const char *snapshot_dir,
  const char *screen_or_null, int json, ccb_str *out, ccb_str *err_out);

// Render one screen's box tree + edges as text: the structural dump
// snapshot generation writes as <Screen>.txt. Shared with tests so
// a snapshot built here diffs identical.
void an_diff_dump_screen(ccb_str *out, an_analysis *p,
  an_screen *screen);

#endif
