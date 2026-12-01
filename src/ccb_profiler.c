// ccb_profiler implementation: profile rendering, last-build
// record, explain evidence, step-key table, bench lookup.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_json.h"
#include "ccb_cache.h"
#include "ccb_profiler.h"
#include <sys/stat.h>
#include <unistd.h>

long ccb_profile_total_ms(const ccb_profile_row *rows, size_t n) {
  long total = 0;
  for (size_t i = 0; i < n; i++) {
    if (rows[i].duration_ms >= 0) {
      total += rows[i].duration_ms;
    }
  }
  return total;
}

// Share of total, or -1 when the row has no duration to share.
static double profile_share(const ccb_profile_row *r, long total) {
  if (r->duration_ms < 0 || total <= 0) {
    return -1;
  }
  return 100.0 * (double)r->duration_ms / (double)total;
}

static void fmt_bytes(long bytes, char *buf, size_t n) {
  if (bytes < 1024) {
    snprintf(buf, n, "%ld B", bytes);
  } else if (bytes < 1024L * 1024L) {
    snprintf(buf, n, "%.1f KiB", (double)bytes / 1024.0);
  } else if (bytes < 1024L * 1024L * 1024L) {
    snprintf(buf, n, "%.1f MiB", (double)bytes / 1048576.0);
  } else {
    snprintf(buf, n, "%.1f GiB", (double)bytes / 1073741824.0);
  }
}

// Stable insertion sort of indices by duration descending.
// Never-run (-1) sorts last; ties keep plan order.
static void profile_sort_desc(const ccb_profile_row *rows, size_t n,
    size_t *ord) {
  for (size_t i = 0; i < n; i++) {
    ord[i] = i;
  }
  for (size_t i = 1; i < n; i++) {
    size_t j = i;
    while (j > 0 &&
        rows[ord[j - 1]].duration_ms < rows[ord[j]].duration_ms) {
      size_t tmp = ord[j - 1];
      ord[j - 1] = ord[j];
      ord[j] = tmp;
      j--;
    }
  }
}

void ccb_profile_render_human(const ccb_profile_row *rows, size_t n,
    ccb_str *out) {
  long total = ccb_profile_total_ms(rows, n);
  ccb_str_appendf(out, "profile (total %ld ms, %zu task%s):\n", total,
    n, n == 1 ? "" : "s");
  size_t *ord = ccb_xmalloc((n == 0 ? 1 : n) * sizeof(*ord));
  profile_sort_desc(rows, n, ord);
  size_t width = 4; // strlen("task")
  for (size_t i = 0; i < n; i++) {
    size_t len = strlen(rows[i].id);
    if (len > width) {
      width = len;
    }
  }
  ccb_str_appendf(out, "  %-*s  %10s  %7s  %s\n", (int)width, "task",
    "time", "share", "classpath");
  for (size_t k = 0; k < n; k++) {
    const ccb_profile_row *r = &rows[ord[k]];
    char time_buf[32];
    char share_buf[16];
    char cp_buf[64];
    if (r->duration_ms < 0) {
      snprintf(time_buf, sizeof(time_buf), "-");
    } else {
      snprintf(time_buf, sizeof(time_buf), "%ld ms", r->duration_ms);
    }
    double share = profile_share(r, total);
    if (share < 0) {
      snprintf(share_buf, sizeof(share_buf), "-");
    } else {
      snprintf(share_buf, sizeof(share_buf), "%.1f%%", share);
    }
    if (r->classpath_bytes < 0) {
      snprintf(cp_buf, sizeof(cp_buf), "-");
    } else {
      char size_buf[24];
      fmt_bytes(r->classpath_bytes, size_buf, sizeof(size_buf));
      snprintf(cp_buf, sizeof(cp_buf), "%ld entries, %s",
        r->classpath_entries, size_buf);
    }
    ccb_str_appendf(out, "  %-*s  %10s  %7s  %s\n", (int)width, r->id,
      time_buf, share_buf, cp_buf);
  }
  free(ord);
}

void ccb_profile_render_json(const ccb_profile_row *rows, size_t n,
    ccb_str *out) {
  long total = ccb_profile_total_ms(rows, n);
  ccb_str_append(out, "[");
  for (size_t i = 0; i < n; i++) {
    const ccb_profile_row *r = &rows[i];
    double share = profile_share(r, total);
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_str_append(out, "{\"id\":");
    ccb_json_escape(out, r->id);
    ccb_str_appendf(out, ",\"duration_ms\":%ld,\"skipped\":%s",
      r->duration_ms, r->skipped ? "true" : "false");
    if (share < 0) {
      ccb_str_append(out, ",\"share_pct\":null");
    } else {
      ccb_str_appendf(out, ",\"share_pct\":%.1f", share);
    }
    if (r->classpath_bytes < 0) {
      ccb_str_append(out,
        ",\"classpath_bytes\":null,\"classpath_entries\":null");
    } else {
      ccb_str_appendf(out, ",\"classpath_bytes\":%ld,"
        "\"classpath_entries\":%ld", r->classpath_bytes,
        r->classpath_entries);
    }
    ccb_str_append(out, "}");
  }
  ccb_str_append(out, "]");
}

void ccb_classpath_size(const char *cp, long *bytes_out,
    long *entries_out) {
  long bytes = 0;
  long entries = 0;
  if (cp != NULL) {
    const char *p = cp;
    while (*p != '\0') {
      const char *colon = strchr(p, ':');
      size_t len = colon == NULL ? strlen(p) : (size_t)(colon - p);
      if (len > 0) {
        char *entry = ccb_xmalloc(len + 1);
        memcpy(entry, p, len);
        entry[len] = '\0';
        struct stat st;
        if (stat(entry, &st) == 0 && S_ISREG(st.st_mode)) {
          bytes += (long)st.st_size;
          entries++;
        }
        free(entry);
      }
      p = colon == NULL ? p + len : colon + 1;
    }
  }
  *bytes_out = bytes;
  *entries_out = entries;
}

// ---------- last-build record ----------

ccb_status ccb_last_build_save(const char *path,
    const char *task_summary_json, const char **changed_files,
    size_t n_changed, long steps_run, long steps_skipped,
    int up_to_date, int aab) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "{\"event\":\"build_summary\",\"tasks\":");
  ccb_str_append(&s, task_summary_json);
  ccb_str_append(&s, ",\"changed_files\":[");
  for (size_t i = 0; i < n_changed; i++) {
    if (i > 0) {
      ccb_str_append(&s, ",");
    }
    ccb_json_escape(&s, changed_files[i]);
  }
  ccb_str_appendf(&s, "],\"steps_run\":%ld,\"steps_skipped\":%ld,"
    "\"up_to_date\":%s,\"aab\":%s}\n", steps_run, steps_skipped,
    up_to_date ? "true" : "false", aab ? "true" : "false");
  ccb_status rc = ccb_write_file_atomic(path, s.buf, s.len);
  ccb_str_free(&s);
  return rc;
}

static const char *json_str_field(const ccb_json_value *o,
    const char *key) {
  const ccb_json_value *v = ccb_json_obj_get(o, key);
  return v != NULL && v->type == CCB_JSON_STR ? v->str : NULL;
}

static long json_num_field(const ccb_json_value *o, const char *key,
    long dflt) {
  const ccb_json_value *v = ccb_json_obj_get(o, key);
  return v != NULL && v->type == CCB_JSON_NUM ? (long)v->num : dflt;
}

static int json_bool_field(const ccb_json_value *o, const char *key,
    int dflt) {
  const ccb_json_value *v = ccb_json_obj_get(o, key);
  if (v == NULL || v->type != CCB_JSON_BOOL) {
    return dflt;
  }
  return v->boolean ? 1 : 0;
}

ccb_status ccb_last_build_load(const char *path,
    ccb_last_build **out) {
  *out = NULL;
  char *text = NULL;
  size_t len = 0;
  if (ccb_read_file(path, &text, &len) != CCB_OK) {
    return CCB_ERR_IO;
  }
  char *err = NULL;
  ccb_json_value *root = ccb_json_parse(ccb_slice_from(text), &err);
  free(text);
  free(err);
  if (root == NULL || root->type != CCB_JSON_OBJ) {
    ccb_json_free(root);
    return CCB_ERR_IO;
  }
  const char *event = json_str_field(root, "event");
  const ccb_json_value *tasks = ccb_json_obj_get(root, "tasks");
  if (event == NULL || strcmp(event, "build_summary") != 0 ||
      tasks == NULL || tasks->type != CCB_JSON_ARR) {
    ccb_json_free(root);
    return CCB_ERR_IO;
  }
  ccb_last_build *b = ccb_xcalloc(1, sizeof(*b));
  b->steps_run = json_num_field(root, "steps_run", 0);
  b->steps_skipped = json_num_field(root, "steps_skipped", 0);
  b->up_to_date = json_bool_field(root, "up_to_date", 0);
  b->aab = json_bool_field(root, "aab", 0);
  const ccb_json_value *changed =
    ccb_json_obj_get(root, "changed_files");
  if (changed != NULL && changed->type == CCB_JSON_ARR) {
    for (size_t i = 0; i < changed->count; i++) {
      if (changed->items[i]->type != CCB_JSON_STR) {
        goto fail;
      }
      b->changed_files = ccb_xrealloc(b->changed_files,
        (b->n_changed + 1) * sizeof(*b->changed_files));
      b->changed_files[b->n_changed++] =
        ccb_xstrdup(changed->items[i]->str);
    }
  }
  for (size_t i = 0; i < tasks->count; i++) {
    const ccb_json_value *t = tasks->items[i];
    const char *id = NULL;
    const char *state = NULL;
    const char *reason = NULL;
    if (t->type != CCB_JSON_OBJ) {
      goto fail;
    }
    id = json_str_field(t, "id");
    state = json_str_field(t, "state");
    if (id == NULL || state == NULL) {
      goto fail;
    }
    reason = json_str_field(t, "skip_reason");
    b->tasks = ccb_xrealloc(b->tasks,
      (b->ntasks + 1) * sizeof(*b->tasks));
    ccb_last_task *lt = &b->tasks[b->ntasks];
    memset(lt, 0, sizeof(*lt));
    lt->id = ccb_xstrdup(id);
    lt->state = ccb_xstrdup(state);
    lt->duration_ms = json_num_field(t, "duration_ms", -1);
    lt->skipped = json_bool_field(t, "skipped", 0);
    lt->skip_reason = reason == NULL ? NULL : ccb_xstrdup(reason);
    b->ntasks++;
  }
  ccb_json_free(root);
  *out = b;
  return CCB_OK;
fail:
  ccb_last_build_free(b);
  ccb_json_free(root);
  return CCB_ERR_IO;
}

void ccb_last_build_free(ccb_last_build *b) {
  if (b == NULL) {
    return;
  }
  for (size_t i = 0; i < b->ntasks; i++) {
    free(b->tasks[i].id);
    free(b->tasks[i].state);
    free(b->tasks[i].skip_reason);
  }
  free(b->tasks);
  ccb_free_str_array(b->changed_files, b->n_changed);
  free(b);
}

const ccb_last_task *ccb_last_build_find(const ccb_last_build *b,
    const char *id) {
  for (size_t i = 0; i < b->ntasks; i++) {
    if (strcmp(b->tasks[i].id, id) == 0) {
      return &b->tasks[i];
    }
  }
  return NULL;
}

// ---------- explain evidence ----------

// Absolute form of a path: already absolute, or joined to root.
static char *abs_of(const char *root, const char *p) {
  if (p[0] == '/') {
    return ccb_xstrdup(p);
  }
  return ccb_path_join(root, p);
}

// True when changed (absolute) equals input (absolute) or sits
// under the input directory.
static int input_matches(const char *input_abs,
    const char *changed_abs) {
  if (strcmp(input_abs, changed_abs) == 0) {
    return 1;
  }
  size_t len = strlen(input_abs);
  while (len > 1 && input_abs[len - 1] == '/') {
    len--;
  }
  return strncmp(changed_abs, input_abs, len) == 0 &&
    changed_abs[len] == '/';
}

static int task_input_matches(const ccb_task *t,
    const char *changed_abs, const char *root) {
  for (size_t i = 0; i < t->inputs_count; i++) {
    if (t->inputs[i].kind != CCB_TASK_INPUT_SOURCE) {
      continue;
    }
    char *input_abs = abs_of(root, t->inputs[i].name);
    int hit = input_matches(input_abs, changed_abs);
    free(input_abs);
    if (hit) {
      return 1;
    }
  }
  return 0;
}

static int already_listed(char **list, size_t n, const char *s) {
  for (size_t i = 0; i < n; i++) {
    if (strcmp(list[i], s) == 0) {
      return 1;
    }
  }
  return 0;
}

char **ccb_explain_changed_inputs(const ccb_task *t,
    const char *project_root, const char **changed,
    size_t n_changed, size_t *out_count) {
  char **hits = NULL;
  size_t nhits = 0;
  size_t cap = 0;
  for (size_t c = 0; c < n_changed; c++) {
    char *abs = abs_of(project_root, changed[c]);
    int hit = task_input_matches(t, abs, project_root);
    free(abs);
    if (!hit || already_listed(hits, nhits, changed[c])) {
      continue;
    }
    if (nhits == cap) {
      size_t ncap = cap == 0 ? 8 : cap * 2;
      hits = ccb_xrealloc(hits, ncap * sizeof(*hits));
      cap = ncap;
    }
    hits[nhits++] = ccb_xstrdup(changed[c]);
  }
  *out_count = nhits;
  return hits;
}

// ---------- step key ----------

const char *ccb_profiler_step_key(const char *task_id, int aab,
    char *buf, size_t n) {
  // Tasks with no single cache step: config is stage 0, dexcheck
  // always runs, libraries and native fan out to per-item keys
  // ("library-<name>", "native-<abi>").
  static const char *no_key[] = { "config", "dexcheck", "libraries",
    "native" };
  // Tasks whose AAB step key gains a "-aab" suffix while the task
  // id stays the same.
  static const char *aab_suffix[] = { "link", "sign", "verify" };
  for (size_t i = 0; i < sizeof(no_key) / sizeof(*no_key); i++) {
    if (strcmp(task_id, no_key[i]) == 0) {
      return NULL;
    }
  }
  for (size_t i = 0; i < sizeof(aab_suffix) / sizeof(*aab_suffix);
      i++) {
    if (strcmp(task_id, aab_suffix[i]) == 0 && aab) {
      snprintf(buf, n, "%s-aab", task_id);
      return buf;
    }
  }
  snprintf(buf, n, "%s", task_id);
  return buf;
}

// ---------- reverse lookup ----------

char **ccb_profiler_inputs_for_file(const ccb_graph *g,
    const char *file, size_t *out_count) {
  char **hits = NULL;
  size_t nhits = 0;
  size_t cap = 0;
  for (size_t ti = 0; ti < g->count; ti++) {
    ccb_task *t = g->tasks[ti];
    for (size_t i = 0; i < t->inputs_count; i++) {
      if (t->inputs[i].kind != CCB_TASK_INPUT_SOURCE) {
        continue;
      }
      if (!input_matches(t->inputs[i].name, file)) {
        continue;
      }
      if (already_listed(hits, nhits, t->inputs[i].name)) {
        continue;
      }
      if (nhits == cap) {
        size_t ncap = cap == 0 ? 8 : cap * 2;
        hits = ccb_xrealloc(hits, ncap * sizeof(*hits));
        cap = ncap;
      }
      hits[nhits++] = ccb_xstrdup(t->inputs[i].name);
    }
  }
  *out_count = nhits;
  return hits;
}

// ---------- bench ----------

// Parent directory of path (a copy). "/" stays "/".
static char *parent_dir(const char *path) {
  char *d = ccb_xstrdup(path);
  size_t len = strlen(d);
  while (len > 1 && d[len - 1] == '/') {
    d[--len] = '\0';
  }
  char *slash = strrchr(d, '/');
  if (slash == NULL) {
    free(d);
    return ccb_xstrdup(".");
  }
  if (slash == d) {
    d[1] = '\0';
    return d;
  }
  *slash = '\0';
  return d;
}

static char *try_script(const char *dir) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, dir);
  ccb_str_append(&s, "/benchmarks/bench-builds.sh");
  char *cand = ccb_str_steal(&s);
  if (access(cand, F_OK) != 0) {
    free(cand);
    return NULL;
  }
  char resolved[4096];
  if (realpath(cand, resolved) != NULL) {
    free(cand);
    return ccb_xstrdup(resolved);
  }
  return cand;
}

char *ccb_bench_script_path(const char *exe_path, const char *cwd) {
  if (exe_path != NULL) {
    char *dir = parent_dir(exe_path);
    char *up = parent_dir(dir);
    free(dir);
    char *found = try_script(up);
    free(up);
    if (found != NULL) {
      return found;
    }
  }
  char *dir = ccb_xstrdup(cwd);
  while (1) {
    char *found = try_script(dir);
    if (found != NULL) {
      free(dir);
      return found;
    }
    if (strcmp(dir, "/") == 0) {
      break;
    }
    char *up = parent_dir(dir);
    free(dir);
    dir = up;
  }
  free(dir);
  return NULL;
}
