// ccb_deps: `ccb deps` — resolved dependency tree inspector (plan Phase H).
//
// Reads the resolved graph through the Maven resolver's public API only
// (ccb_maven_resolve, cache-only, never downloads). The public result
// carries no edges, so the tree is rebuilt by re-reading each resolved
// artifact's POM from the cache: <dependencies> in compile/runtime
// scope, non-optional, with property substitution, parent merging,
// dependencyManagement defaults, and active profiles — the same inputs
// the resolver used, so the tree agrees with the resolved set. The
// resolved set stays the source of truth: anything the parser cannot
// determine (unresolvable property, range/snapshot parent) degrades to
// a missing edge or annotation, never to an invented version.
#ifndef CCB_DEPS_H
#define CCB_DEPS_H

#include "ccb_common.h"
#include "ccb_config.h"
#include "ccb_diag.h"

// Print the resolved dependency tree for cfg's [deps] maven
// coordinates to out (cache-only). why == NULL prints the whole tree,
// the nearest-wins conflicts, and the heaviest dependency; why != NULL
// prints only the chain that brought in that coordinate
// ("group:artifact" or "group:artifact:version"). On resolution
// failure returns the resolver status with diags filled; on an
// unknown --why coordinate returns CCB_ERR_USAGE.
ccb_status ccb_deps_run(const ccb_config *cfg, const char *why, FILE *out,
  ccb_diag_list *diags);

#endif
