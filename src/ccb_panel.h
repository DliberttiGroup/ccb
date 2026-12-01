// ccb_panel: the Phase C interactive panel (`ccb tui`, no flags).
// A lazygit-style panel over the engine data: build tasks, diagnostics,
// modules, Maven dependencies, and the cache manifest. One event loop
// on ccb_tui_term + ccb_tui_input; each view is a pure function that
// builds a ccb_tui_screen frame from engine data (ccb_panel_render),
// so rendering is unit-testable headless via ccb_tui_screen_dump.
//
// The panel never runs a build itself: `b` suspends the terminal,
// calls the same ccb_pipeline_build the CLI calls, then reopens the
// terminal and applies the build summary to the task list. `c`
// re-runs the analysis in place. `q` quits and restores the terminal.
//
// What this module does NOT do: no mouse, no new keybinding system
// (ccb_tui_input already parses keys), no watch mode, no live
// progress during a build (the build runs on the restored terminal
// and the Tasks view updates when it finishes).
#ifndef CCB_PANEL_H
#define CCB_PANEL_H

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_cache.h"
#include "ccb_config.h"
#include "ccb_diag.h"
#include "ccb_graph.h"
#include "ccb_maven.h"
#include "ccb_tui_input.h"
#include "ccb_tui_screen.h"

typedef enum {
  CCB_PANEL_TASKS = 0,
  CCB_PANEL_DIAGS,
  CCB_PANEL_MODULES,
  CCB_PANEL_DEPS,
  CCB_PANEL_CACHE,
  CCB_PANEL_COUNT
} ccb_panel_view;

// What a key press asks the event loop to do.
typedef enum {
  CCB_PANEL_ACT_NONE = 0,
  CCB_PANEL_ACT_QUIT,
  CCB_PANEL_ACT_BUILD,
  CCB_PANEL_ACT_CHECK
} ccb_panel_action;

// Diagnostics filter (Diagnostics view, `f` cycles): all, project
// checks (CCB-P*), engine errors (CCB-E*).
#define CCB_PANEL_FILTER_ALL 0
#define CCB_PANEL_FILTER_PROJECT 1
#define CCB_PANEL_FILTER_ENGINE 2

// Everything a view renders from. All pointers are borrowed: the
// event loop owns the config, graph, analysis, Maven result, and
// cache, and refreshes them after a build or a check. A NULL list
// means "none" (no analysis for a project without [preview], no
// Maven result when cache-only resolution fails, no cache before
// the first build). cache_bytes/cache_mtime describe the manifest
// file itself; both are -1 when there is no manifest.
typedef struct {
  const ccb_config *cfg;
  ccb_task **tasks; // plan order, borrowed
  size_t tasks_count;
  const ccb_diag_list *diags; // analysis diagnostics, borrowed
  const ccb_diag_list *graph_diags; // graph validation diags, borrowed
  const ccb_maven_result *maven; // borrowed
  const ccb_cache *cache; // borrowed
  long cache_bytes;
  long cache_mtime;
  ccb_panel_view view;
  size_t sel[CCB_PANEL_COUNT]; // cursor per view
  int diag_filter;
  const char *status; // one-line status, borrowed (NULL = none)
} ccb_panel_data;

// Zero the struct: no data, Tasks view, no filter, no status.
void ccb_panel_data_init(ccb_panel_data *d);
const char *ccb_panel_view_name(ccb_panel_view v);
// Rows in the current view (the empty-state line counts as one).
size_t ccb_panel_row_count(const ccb_panel_data *d);
// Build one frame. Returns a fresh screen (caller frees), or NULL
// when w/h is below 1. Pure: reads only `d`.
ccb_tui_screen *ccb_panel_render(const ccb_panel_data *d, int w, int h);
// Handle one key event: move the cursor, switch views, cycle the
// diagnostics filter, or request quit/build/check. Ignores
// non-key events and unknown keys. Mutates only view/sel/filter.
ccb_panel_action ccb_panel_handle_key(ccb_panel_data *d,
  const ccb_tui_event *ev);
// Apply a build-summary JSON array (ccb_graph_summary_json shape:
// [{id, state, duration_ms, skipped, skip_reason}]) to the
// borrowed tasks. skip_reason strings are copied into arena and
// borrowed by the tasks after this returns. Returns the number of
// tasks updated, or -1 when the JSON does not parse.
int ccb_panel_apply_summary(ccb_panel_data *d, const char *summary_json,
  ccb_arena *arena);
// Run the panel for the project at root (config at config_path).
// Returns the process exit code: 0 on a clean quit, 1 when the
// terminal cannot be reopened after a build, 2 on usage/config
// errors and when stdin or stdout is not a TTY.
int ccb_panel_run(const char *root, const char *config_path);

#endif
