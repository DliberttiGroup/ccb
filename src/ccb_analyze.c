// ccb_analyze: the facade every consumer builds against (see
// docs/post-preview-plan.md §2). Thin by design: loading is
// an_project_load, checks are ccb_analyze_checks.c, queries are
// small lookups over the loaded analysis.
#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_analyze_internal.h"

ccb_status ccb_analyze_project(const ccb_config *cfg,
    ccb_diag_list *diags, an_analysis **out) {
  return an_project_load(cfg, diags, out);
}

ccb_status ccb_analyze_run_checks(const an_analysis *a,
    ccb_diag_list *diags) {
  size_t i = 0;
  if (a == NULL || diags == NULL) {
    return CCB_ERR_USAGE;
  }
  for (i = 0; i < a->nscreens; i++) {
    an_check_screen_boxes(a, a->screens[i], diags);
  }
  an_check_unused_strings(a, diags);
  an_check_unused_layouts(a, diags);
  an_check_unused_drawables(a, diags);
  an_check_unresolved_resources(a, diags);
  return CCB_OK;
}

const an_screen *ccb_analyze_find_screen(const an_analysis *a,
    const char *name) {
  if (a == NULL || name == NULL) {
    return NULL;
  }
  return an_screen_find((an_analysis *)a, name);
}

int ccb_analyze_screen_is_reachable(const an_analysis *a,
    const an_screen *screen) {
  (void)a;
  if (screen == NULL) {
    return 0;
  }
  return screen->reachable;
}
