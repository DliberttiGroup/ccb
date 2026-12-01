// ccb_cli_watch: `ccb watch`, rebuild on save (post-preview plan
// Phase D). The command loop lives in ccb_cli_watch.c; this header
// holds the pure, testable core: the watched roots, the changed-path
// to declared-input mapping, and the affected-task calculation. All
// three build only on the public graph API (ccb_graph.h) — the graph
// internals are never touched, and the change-detection loop
// (ccb_watch.h) supplies the changed paths.
//
// The graph is the single source of truth for what to watch: every
// SOURCE input a task declares is a project file or directory, so
// the watched roots are exactly the graph's distinct SOURCE inputs.
// A changed file matches an input when it is that input or lives
// under it (a directory input covers its whole tree). The matched
// input names then go to ccb_graph_affected, which adds every
// transitive dependent.
#ifndef CCB_CLI_WATCH_H
#define CCB_CLI_WATCH_H

#include "ccb_common.h"
#include "ccb_graph.h"

// Distinct SOURCE input paths of the graph, first-seen order.
// *roots_out is a malloc'd array of strdup'd paths; free it with
// ccb_free_str_array. Returns CCB_OK, or CCB_ERR_USAGE when an
// output pointer is NULL.
ccb_status ccb_watch_roots(ccb_graph *g, char ***roots_out,
  size_t *nroots_out);

// Changed file paths -> matched declared SOURCE input names, in
// changed order, deduplicated. A path matches an input when it
// equals the input or lives under it (input + '/'). Paths that
// match nothing contribute nothing: a file outside every declared
// input cannot affect a task. *inputs_out is a malloc'd array of
// strdup'd names; free it with ccb_free_str_array. Returns CCB_OK,
// or CCB_ERR_USAGE when an output pointer is NULL.
ccb_status ccb_watch_map_inputs(ccb_graph *g, const char **changed,
  size_t n_changed, char ***inputs_out, size_t *ninputs_out);

// Changed file paths -> affected task ids, in plan order: map the
// paths to declared inputs, then ccb_graph_affected. *ids_out is a
// malloc'd array of strdup'd ids; free it with ccb_free_str_array.
// Returns CCB_OK, or CCB_ERR_USAGE when an output pointer is NULL.
ccb_status ccb_watch_affected(ccb_graph *g, const char **changed,
  size_t n_changed, char ***ids_out, size_t *nids_out);

#endif
