// ccb_cli_watch: `ccb watch`, rebuild on save (post-preview plan
// Phase D). Loop: wait for a change on the graph's SOURCE inputs,
// map the changed paths to affected tasks with ccb_graph_affected,
// rebuild with the pipeline (its fingerprints skip the unaffected
// tasks), print one line per rebuild. No TUI: plain line output.
// The change detection is ccb_watch's loop (inotify wakeup, snapshot
// diff as truth); the debounce is its shared 200 ms quiet window.
// Implements ccb_cli_watch.h.
#include "ccb_cli_internal.h"
#include "ccb_cli_watch.h"
#include "ccb_watch.h"
#include "ccb_json.h"
#include "ccb_slice.h"
#include <sys/stat.h>
#include <unistd.h>

// ---------- shared helpers ----------

// Append s to a strdup'd string array unless already present.
static void watch_str_push_unique(char ***arr, size_t *n, size_t *cap,
    const char *s) {
  size_t i = 0;
  for (i = 0; i < *n; i++) {
    if (strcmp((*arr)[i], s) == 0) {
      return;
    }
  }
  if (*n == *cap) {
    size_t ncap = *cap == 0 ? 8 : *cap * 2;
    *arr = ccb_xrealloc(*arr, ncap * sizeof(**arr));
    *cap = ncap;
  }
  (*arr)[(*n)++] = ccb_xstrdup(s);
}

// True when path is input itself or lives under it as a directory
// entry. A bare prefix is not a match: /proj/res2 is not under
// /proj/res.
static int watch_path_matches(const char *input, const char *path) {
  size_t len = strlen(input);
  if (strncmp(path, input, len) != 0) {
    return 0;
  }
  return path[len] == '\0' || path[len] == '/';
}

ccb_status ccb_watch_roots(ccb_graph *g, char ***roots_out,
    size_t *nroots_out) {
  char **roots = NULL;
  size_t nroots = 0;
  size_t cap = 0;
  size_t i = 0;
  size_t j = 0;
  if (g == NULL || roots_out == NULL || nroots_out == NULL) {
    return CCB_ERR_USAGE;
  }
  *roots_out = NULL;
  *nroots_out = 0;
  for (i = 0; i < g->count; i++) {
    ccb_task *t = g->tasks[i];
    for (j = 0; j < t->inputs_count; j++) {
      ccb_task_input *in = &t->inputs[j];
      if (in->kind != CCB_TASK_INPUT_SOURCE || in->name == NULL) {
        continue;
      }
      watch_str_push_unique(&roots, &nroots, &cap, in->name);
    }
  }
  *roots_out = roots;
  *nroots_out = nroots;
  return CCB_OK;
}

ccb_status ccb_watch_map_inputs(ccb_graph *g, const char **changed,
    size_t n_changed, char ***inputs_out, size_t *ninputs_out) {
  char **inputs = NULL;
  size_t ninputs = 0;
  size_t cap = 0;
  size_t i = 0;
  size_t j = 0;
  size_t k = 0;
  if (g == NULL || inputs_out == NULL || ninputs_out == NULL) {
    return CCB_ERR_USAGE;
  }
  *inputs_out = NULL;
  *ninputs_out = 0;
  for (i = 0; i < n_changed; i++) {
    if (changed[i] == NULL) {
      continue;
    }
    for (j = 0; j < g->count; j++) {
      ccb_task *t = g->tasks[j];
      for (k = 0; k < t->inputs_count; k++) {
        ccb_task_input *in = &t->inputs[k];
        if (in->kind != CCB_TASK_INPUT_SOURCE || in->name == NULL) {
          continue;
        }
        if (!watch_path_matches(in->name, changed[i])) {
          continue;
        }
        watch_str_push_unique(&inputs, &ninputs, &cap, in->name);
      }
    }
  }
  *inputs_out = inputs;
  *ninputs_out = ninputs;
  return CCB_OK;
}

ccb_status ccb_watch_affected(ccb_graph *g, const char **changed,
    size_t n_changed, char ***ids_out, size_t *nids_out) {
  char **inputs = NULL;
  size_t ninputs = 0;
  const char **names = NULL;
  ccb_status rc = CCB_OK;
  if (g == NULL || ids_out == NULL || nids_out == NULL) {
    return CCB_ERR_USAGE;
  }
  *ids_out = NULL;
  *nids_out = 0;
  rc = ccb_watch_map_inputs(g, changed, n_changed, &inputs, &ninputs);
  if (rc != CCB_OK) {
    return rc;
  }
  // ccb_graph_affected takes const char **; the mapped names are
  // already strdup'd, so only the pointer array is borrowed here.
  names = (const char **)inputs;
  rc = ccb_graph_affected(g, names, ninputs, ids_out, nids_out);
  ccb_free_str_array(inputs, ninputs);
  return rc;
}

// ---------- JSON + line output ----------

// Append a JSON array of strings: ["a","b"].
static void watch_json_str_list(ccb_str *out, char **items,
    size_t count) {
  size_t i = 0;
  ccb_str_append(out, "[");
  for (i = 0; i < count; i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_json_escape(out, items[i]);
  }
  ccb_str_append(out, "]");
}

// Append ids joined with ", ", or "none" when the list is empty.
static void watch_join_ids(ccb_str *out, char **ids, size_t n) {
  size_t i = 0;
  if (n == 0) {
    ccb_str_append(out, "none");
    return;
  }
  for (i = 0; i < n; i++) {
    if (i > 0) {
      ccb_str_append(out, ", ");
    }
    ccb_str_append(out, ids[i]);
  }
}

// Ran tasks from a build summary: state "done" and not skipped.
// failed_out is the first "failed" task id, or NULL. A missing or
// unparsable summary means an empty ran list: the build never
// reached the graph.
static void watch_ran_tasks(const char *summary, char ***ran_out,
    size_t *nran_out, char **failed_out) {
  ccb_json_value *root = NULL;
  char *err = NULL;
  size_t cap = 0;
  size_t i = 0;
  *ran_out = NULL;
  *nran_out = 0;
  *failed_out = NULL;
  if (summary == NULL) {
    return;
  }
  root = ccb_json_parse(ccb_slice_from(summary), &err);
  free(err);
  if (root == NULL || root->type != CCB_JSON_ARR) {
    ccb_json_free(root);
    return;
  }
  for (i = 0; i < root->count; i++) {
    const ccb_json_value *t = root->items[i];
    const ccb_json_value *id = NULL;
    const ccb_json_value *state = NULL;
    const ccb_json_value *skipped = NULL;
    if (t == NULL || t->type != CCB_JSON_OBJ) {
      continue;
    }
    id = ccb_json_obj_get(t, "id");
    state = ccb_json_obj_get(t, "state");
    skipped = ccb_json_obj_get(t, "skipped");
    if (id == NULL || id->type != CCB_JSON_STR ||
        state == NULL || state->type != CCB_JSON_STR) {
      continue;
    }
    if (strcmp(state->str, "failed") == 0 && *failed_out == NULL) {
      *failed_out = ccb_xstrdup(id->str);
    }
    if (strcmp(state->str, "done") != 0) {
      continue;
    }
    if (skipped != NULL && skipped->type == CCB_JSON_BOOL &&
        skipped->boolean) {
      continue;
    }
    watch_str_push_unique(ran_out, nran_out, &cap, id->str);
  }
  ccb_json_free(root);
}

// ---------- watch session ----------

// One watched root: a declared SOURCE input. Directories watch
// recursively (flow_dir), single files watch as one entry
// (toml_path). root is borrowed from the session's roots array.
typedef struct {
  const char *root;
  int is_dir;
  ccb_watch_ctx *ctx;
  ccb_watch_snapshot *snap;
} watch_root_state;

// Everything one watch cycle needs: config, graph, roots, and the
// per-root watch state. Reloading swaps a fresh session in.
typedef struct {
  char *toml_path;
  char *config_dir;
  ccb_config *cfg;
  ccb_graph *g;
  char **roots;
  size_t nroots;
  watch_root_state *states;
  size_t nstates;
} watch_session;

static void watch_session_free(watch_session *s) {
  size_t i = 0;
  if (s == NULL) {
    return;
  }
  for (i = 0; i < s->nstates; i++) {
    ccb_watch_end(s->states[i].ctx);
    ccb_watch_snapshot_free(s->states[i].snap);
  }
  free(s->states);
  ccb_free_str_array(s->roots, s->nroots);
  ccb_graph_free(s->g);
  ccb_config_free(s->cfg);
  free(s->toml_path);
  free(s->config_dir);
  memset(s, 0, sizeof(*s));
}

// Take this root's snapshot: a directory root enumerates the tree,
// a file root stats the one file. Roots are absolute (config
// resolves them), so config_dir only matters for relative ones.
static ccb_status watch_take(const char *config_dir,
    watch_root_state *st, ccb_watch_snapshot **out) {
  const char *flow = st->is_dir ? st->root : NULL;
  const char *toml = st->is_dir ? NULL : st->root;
  return ccb_watch_snapshot_take(config_dir, flow, toml, out);
}

// Begin the watch contexts and take the baseline snapshots.
static ccb_status watch_begin_states(const char *config_dir,
    char **roots, size_t nroots, watch_root_state **states_out,
    size_t *nstates_out) {
  watch_root_state *states = NULL;
  size_t i = 0;
  *states_out = NULL;
  *nstates_out = 0;
  states = ccb_xcalloc(nroots == 0 ? 1 : nroots, sizeof(*states));
  for (i = 0; i < nroots; i++) {
    struct stat st;
    const char *flow = NULL;
    const char *toml = NULL;
    int used = 0;
    states[i].root = roots[i];
    states[i].is_dir = stat(roots[i], &st) == 0 &&
      S_ISDIR(st.st_mode);
    flow = states[i].is_dir ? roots[i] : NULL;
    toml = states[i].is_dir ? NULL : roots[i];
    if (ccb_watch_begin(config_dir, flow, toml, &states[i].ctx,
        &used) != CCB_OK) {
      goto fail;
    }
    if (watch_take(config_dir, &states[i],
        &states[i].snap) != CCB_OK) {
      goto fail;
    }
  }
  *states_out = states;
  *nstates_out = nroots;
  return CCB_OK;
fail:
  for (i = 0; i < nroots; i++) {
    ccb_watch_end(states[i].ctx);
    ccb_watch_snapshot_free(states[i].snap);
  }
  free(states);
  return CCB_ERR_IO;
}

// Discover the config, load it, build the graph, derive the roots,
// and begin watching. Diags filled on failure.
static ccb_status watch_session_open(ccb_args *a, watch_session *s,
    ccb_diag_list *diags) {
  char cwd[4096];
  char *toml = NULL;
  ccb_config *cfg = NULL;
  ccb_graph *g = NULL;
  char **roots = NULL;
  size_t nroots = 0;
  watch_root_state *states = NULL;
  size_t nstates = 0;
  char *dir = NULL;
  ccb_status rc = CCB_OK;
  memset(s, 0, sizeof(*s));
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    ccb_diag d = ccb_diag_make("CCB-E1009", "config",
      "cannot determine working directory");
    ccb_diag_list_push(diags, &d);
    return CCB_ERR_IO;
  }
  if (ccb_config_discover(cwd, a->config_path, &toml) != CCB_OK) {
    ccb_diag d = ccb_diag_make("CCB-E1009", "config",
      a->config_path != NULL ? "config file not found" :
      "no ccb.toml found in this directory or any parent");
    ccb_diag_list_push(diags, &d);
    return CCB_ERR_IO;
  }
  rc = ccb_config_load(toml, a->variant, &cfg, diags);
  if (rc != CCB_OK || cfg == NULL) {
    free(toml);
    return rc != CCB_OK ? rc : CCB_ERR_CONFIG;
  }
  g = ccb_pipeline_graph_build(cfg, a->aab, diags);
  if (g == NULL) {
    ccb_config_free(cfg);
    free(toml);
    return CCB_ERR_CONFIG;
  }
  rc = ccb_watch_roots(g, &roots, &nroots);
  if (rc != CCB_OK) {
    ccb_graph_free(g);
    ccb_config_free(cfg);
    free(toml);
    return rc;
  }
  dir = ccb_dirname(toml);
  rc = watch_begin_states(dir, roots, nroots, &states,
    &nstates);
  if (rc != CCB_OK) {
    free(dir);
    ccb_free_str_array(roots, nroots);
    ccb_graph_free(g);
    ccb_config_free(cfg);
    free(toml);
    return rc;
  }
  s->toml_path = toml;
  s->config_dir = dir;
  s->cfg = cfg;
  s->g = g;
  s->roots = roots;
  s->nroots = nroots;
  s->states = states;
  s->nstates = nstates;
  return CCB_OK;
}

// Diff one old snapshot against a new one, appending changed paths.
static void watch_diff_into(ccb_watch_snapshot *old_snap,
    ccb_watch_snapshot *new_snap, char ***arr, size_t *n,
    size_t *cap) {
  char **paths = NULL;
  size_t npaths = 0;
  size_t k = 0;
  if (ccb_watch_snapshot_diff(old_snap, new_snap, &paths,
      &npaths) != CCB_OK) {
    return;
  }
  for (k = 0; k < npaths; k++) {
    watch_str_push_unique(arr, n, cap, paths[k]);
  }
  ccb_free_str_array(paths, npaths);
}

static watch_root_state *watch_find_root(watch_root_state *states,
    size_t n, const char *root) {
  size_t j = 0;
  for (j = 0; j < n; j++) {
    if (strcmp(states[j].root, root) == 0) {
      return &states[j];
    }
  }
  return NULL;
}

// Reload config + graph + roots into a fresh session and swap it in.
// Changes saved during the last rebuild surface as pending paths:
// the fresh snapshots are diffed against the old ones per matching
// root, so a save mid-rebuild is rebuilt next, never swallowed. A
// reload failure keeps the old session (diags filled) and returns
// empty pending: the next change retries the reload.
static ccb_status watch_session_refresh(ccb_args *a, watch_session *s,
    char ***pending_out, size_t *npending_out,
    ccb_diag_list *diags) {
  watch_session fresh;
  char **pending = NULL;
  size_t npending = 0;
  size_t cap = 0;
  size_t i = 0;
  *pending_out = NULL;
  *npending_out = 0;
  if (watch_session_open(a, &fresh, diags) != CCB_OK) {
    return CCB_ERR_CONFIG;
  }
  for (i = 0; i < fresh.nstates; i++) {
    watch_root_state *old = watch_find_root(s->states, s->nstates,
      fresh.states[i].root);
    if (old == NULL) {
      continue;
    }
    watch_diff_into(old->snap, fresh.states[i].snap, &pending,
      &npending, &cap);
  }
  watch_session_free(s);
  *s = fresh;
  *pending_out = pending;
  *npending_out = npending;
  return CCB_OK;
}

// ---------- wait + rebuild ----------

// Wait for a change on any root, debounced: 1 when the quiet window
// elapsed with a change pending, 0 when stop was requested, -1 on a
// wait error. Polls the roots in 50 ms slices; a hit on any root
// restarts the shared debounce window.
static int watch_wait_change(watch_root_state *states, size_t nstates,
    ccb_watch_debounce *deb) {
  for (;;) {
    size_t i = 0;
    if (ccb_watch_stop) {
      return 0;
    }
    for (i = 0; i < nstates; i++) {
      int rc = ccb_watch_wait(states[i].ctx, 50);
      if (rc < 0) {
        return -1;
      }
      if (rc == 1) {
        ccb_watch_debounce_event(deb, ccb_watch_now_ms());
      }
    }
    if (ccb_watch_debounce_due(deb, ccb_watch_now_ms())) {
      return 1;
    }
  }
}

// Diff every root against its stored snapshot; the stored snapshots
// move to the fresh state. Returns the changed paths, sorted by
// root order, deduplicated.
static ccb_status watch_collect_changed(watch_session *s,
    char ***changed_out, size_t *nchanged_out) {
  char **changed = NULL;
  size_t nchanged = 0;
  size_t cap = 0;
  size_t i = 0;
  *changed_out = NULL;
  *nchanged_out = 0;
  for (i = 0; i < s->nstates; i++) {
    ccb_watch_snapshot *fresh = NULL;
    if (watch_take(s->config_dir, &s->states[i], &fresh) != CCB_OK) {
      ccb_free_str_array(changed, nchanged);
      return CCB_ERR_IO;
    }
    watch_diff_into(s->states[i].snap, fresh, &changed, &nchanged,
      &cap);
    ccb_watch_snapshot_free(s->states[i].snap);
    s->states[i].snap = fresh;
  }
  *changed_out = changed;
  *nchanged_out = nchanged;
  return CCB_OK;
}

typedef struct {
  int ok;
  char **ran;
  size_t nran;
  long skipped;
  char *failed; // first failed task id, NULL when none failed
} watch_rebuild_result;

static void watch_rebuild_result_free(watch_rebuild_result *r) {
  ccb_free_str_array(r->ran, r->nran);
  free(r->failed);
  r->ran = NULL;
  r->nran = 0;
  r->failed = NULL;
}

// One rebuild through the pipeline, exactly like `ccb build`: its
// fingerprints skip every task whose inputs did not change, so only
// the affected tasks run. Diags filled on failure.
static ccb_status watch_rebuild(ccb_args *a, watch_rebuild_result *r,
    ccb_diag_list *diags) {
  ccb_build_opts opts;
  ccb_build_result result;
  ccb_status rc = CCB_OK;
  memset(r, 0, sizeof(*r));
  memset(&opts, 0, sizeof(opts));
  opts.json = a->json;
  opts.verbose = a->verbose;
  opts.aab = a->aab;
  opts.variant_override = a->variant;
  opts.config_path = a->config_path;
  memset(&result, 0, sizeof(result));
  rc = ccb_pipeline_build(&opts, &result, diags);
  r->ok = rc == CCB_OK;
  r->skipped = result.steps_skipped;
  watch_ran_tasks(result.task_summary, &r->ran, &r->nran, &r->failed);
  ccb_build_result_free(&result);
  return rc;
}

// ---------- output: one line per rebuild ----------

static void watch_print_watching(ccb_args *a, watch_session *s) {
  size_t i = 0;
  if (a->json) {
    ccb_str out;
    ccb_str_init(&out);
    ccb_str_append_c(&out, '{');
    int first = 1;
    ccb_json_field_str(&out, &first, "event", "watching");
    ccb_json_field_str(&out, &first, "root", s->cfg->project_root);
    ccb_str_append(&out, ",\"roots\":");
    watch_json_str_list(&out, s->roots, s->nroots);
    ccb_str_append(&out, "}\n");
    fputs(out.buf, stdout);
    ccb_str_free(&out);
    fflush(stdout);
    return;
  }
  printf("watching %s (Ctrl-C to stop)\n", s->cfg->project_root);
  if (a->verbose) {
    for (i = 0; i < s->nroots; i++) {
      printf("  root: %s\n", s->roots[i]);
    }
  }
  fflush(stdout);
}

// Human only: the change and the affected tasks, one line each.
// JSON folds both into the rebuild object.
static void watch_print_change(ccb_args *a, char **changed,
    size_t nchanged, char **affected, size_t naffected) {
  ccb_str out;
  if (a->json) {
    return;
  }
  ccb_str_init(&out);
  ccb_str_append(&out, "changed: ");
  watch_join_ids(&out, changed, nchanged);
  ccb_str_append(&out, "\naffected: ");
  watch_join_ids(&out, affected, naffected);
  ccb_str_append(&out, "\n");
  fputs(out.buf, stdout);
  ccb_str_free(&out);
  fflush(stdout);
}

static void watch_print_noop(ccb_args *a, char **changed,
    size_t nchanged) {
  ccb_str out;
  if (!a->json) {
    printf("affected: none\n");
    fflush(stdout);
    return;
  }
  ccb_str_init(&out);
  ccb_str_append_c(&out, '{');
  int first = 1;
  ccb_json_field_str(&out, &first, "event", "watch_noop");
  ccb_str_append(&out, ",\"changed\":");
  watch_json_str_list(&out, changed, nchanged);
  ccb_str_append(&out, ",\"affected\":[]}\n");
  fputs(out.buf, stdout);
  ccb_str_free(&out);
  fflush(stdout);
}

// The one line per rebuild: what ran, what was skipped, pass/fail.
static void watch_print_rebuild(ccb_args *a, char **changed,
    size_t nchanged, char **affected, size_t naffected,
    watch_rebuild_result *r) {
  ccb_str out;
  ccb_str_init(&out);
  if (a->json) {
    ccb_str_append_c(&out, '{');
    int first = 1;
    ccb_json_field_str(&out, &first, "event", "watch_rebuild");
    ccb_json_field_bool(&out, &first, "ok", r->ok);
    ccb_str_append(&out, ",\"changed\":");
    watch_json_str_list(&out, changed, nchanged);
    ccb_str_append(&out, ",\"affected\":");
    watch_json_str_list(&out, affected, naffected);
    ccb_str_append(&out, ",\"ran\":");
    watch_json_str_list(&out, r->ran, r->nran);
    ccb_json_field_int(&out, &first, "skipped", r->skipped);
    if (!r->ok) {
      ccb_json_field_str(&out, &first, "failed", r->failed);
    }
    ccb_str_append(&out, "}\n");
    fputs(out.buf, stdout);
    ccb_str_free(&out);
    fflush(stdout);
    return;
  }
  if (r->ok) {
    ccb_str_append(&out, "rebuild ok: ran ");
  } else {
    ccb_str_append(&out, "rebuild failed: ");
    ccb_str_append(&out, r->failed != NULL ? r->failed : "build");
    ccb_str_append(&out, "; ran ");
  }
  watch_join_ids(&out, r->ran, r->nran);
  ccb_str_appendf(&out, "; skipped %ld\n", r->skipped);
  fputs(out.buf, stdout);
  ccb_str_free(&out);
  fflush(stdout);
}

// ---------- command ----------

// `ccb watch`: rebuild on save. No initial build: the first build
// is the user's `ccb build`; watch only reacts to saves after it
// starts. Exit 0 on Ctrl-C / SIGTERM, 2 on usage, config, graph,
// or watch errors. A failed rebuild prints its diagnostics and
// keeps watching: the next save retries.
int ccb_cmd_watch(ccb_args *a) {
  ccb_diag_list diags;
  watch_session s;
  ccb_watch_debounce deb;
  char **pending = NULL;
  size_t npending = 0;
  int rc = 0;
  if (a->positional != NULL) {
    fprintf(stderr, "error: watch takes no arguments\n");
    return 2;
  }
  ccb_watch_install_signals();
  ccb_diag_list_init(&diags);
  memset(&deb, 0, sizeof(deb));
  if (watch_session_open(a, &s, &diags) != CCB_OK) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  if (s.nroots == 0) {
    fprintf(stderr, "error: nothing to watch\n");
    watch_session_free(&s);
    ccb_diag_list_free(&diags);
    return 2;
  }
  watch_print_watching(a, &s);
  for (;;) {
    char **changed = pending;
    size_t nchanged = npending;
    char **affected = NULL;
    size_t naffected = 0;
    ccb_diag_list rdiags;
    watch_rebuild_result res;
    pending = NULL;
    npending = 0;
    if (nchanged == 0) {
      int wrc = watch_wait_change(s.states, s.nstates, &deb);
      if (wrc == 0) {
        break;
      }
      if (wrc < 0) {
        fprintf(stderr, "error: watch failed\n");
        rc = 2;
        break;
      }
      if (watch_collect_changed(&s, &changed,
          &nchanged) != CCB_OK) {
        rc = 2;
        break;
      }
      if (nchanged == 0) {
        continue;
      }
    }
    // The change is consumed: clear the debounce so the next wait
    // starts clean instead of firing on the stale pending flag.
    ccb_watch_debounce_reset(&deb);
    if (ccb_watch_affected(s.g, (const char **)changed, nchanged,
        &affected, &naffected) != CCB_OK) {
      ccb_free_str_array(changed, nchanged);
      rc = 2;
      break;
    }
    if (naffected == 0) {
      watch_print_noop(a, changed, nchanged);
      ccb_free_str_array(changed, nchanged);
      ccb_free_str_array(affected, naffected);
      continue;
    }
    watch_print_change(a, changed, nchanged, affected, naffected);
    ccb_diag_list_init(&rdiags);
    memset(&res, 0, sizeof(res));
    (void)watch_rebuild(a, &res, &rdiags);
    watch_print_rebuild(a, changed, nchanged, affected, naffected,
      &res);
    if (!res.ok) {
      ccb_print_diags(a, &rdiags);
    }
    ccb_diag_list_free(&rdiags);
    watch_rebuild_result_free(&res);
    ccb_free_str_array(changed, nchanged);
    ccb_free_str_array(affected, naffected);
    // A save during the rebuild is pending input for the next
    // round, never swallowed. A reload failure keeps the old
    // session; the next change retries the reload.
    if (watch_session_refresh(a, &s, &pending, &npending,
        &diags) != CCB_OK) {
      ccb_print_diags(a, &diags);
      ccb_diag_list_free(&diags);
      ccb_diag_list_init(&diags);
    }
    if (ccb_watch_stop) {
      break;
    }
  }
  ccb_free_str_array(pending, npending);
  watch_session_free(&s);
  ccb_diag_list_free(&diags);
  return rc;
}
