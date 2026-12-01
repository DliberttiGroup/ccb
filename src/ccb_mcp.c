// ccb_mcp: `ccb mcp` — MCP server over stdio for LLMs.
// See ccb_mcp.h for the protocol and the tool list.

#include "ccb_common.h"
#include "ccb_mcp.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_json.h"
#include "ccb_diag.h"
#include "ccb_config.h"
#include "ccb_analyze.h"
#include "ccb_graph.h"
#include "ccb_pipeline_graph.h"
#include "ccb_maven.h"
#include "ccb_proc.h"
#include "ccb_analyze_lsp_internal.h"
#include <limits.h>
#include <signal.h>
#include <unistd.h>

struct ccb_mcp_server {
  char *toml_path; // malloc'd absolute
  char *config_dir; // malloc'd (dirname of toml_path)
  const char *ccb_path; // borrowed override, or NULL
  int shutdown;
};

// ---------- open / close ----------

ccb_mcp_server *ccb_mcp_open(const char *toml_path, char **err) {
  ccb_mcp_server *s = NULL;
  ccb_config *cfg = NULL;
  ccb_diag_list dl;
  if (err != NULL) {
    *err = NULL;
  }
  if (toml_path == NULL) {
    if (err != NULL) {
      *err = ccb_xstrdup("no ccb.toml path given");
    }
    return NULL;
  }
  s = ccb_xcalloc(1, sizeof(*s));
  s->toml_path = ccb_xstrdup(toml_path);
  s->config_dir = ccb_dirname(toml_path);
  ccb_diag_list_init(&dl);
  if (ccb_config_load(toml_path, NULL, &cfg, &dl) != CCB_OK ||
      cfg == NULL) {
    ccb_diag_list_free(&dl);
    if (err != NULL) {
      *err = ccb_xstrdup("cannot load ccb.toml");
    }
    free(s->toml_path);
    free(s->config_dir);
    free(s);
    return NULL;
  }
  ccb_diag_list_free(&dl);
  ccb_config_free(cfg);
  return s;
}

void ccb_mcp_close(ccb_mcp_server *s) {
  if (s == NULL) {
    return;
  }
  free(s->toml_path);
  free(s->config_dir);
  free(s);
}

void ccb_mcp_set_ccb_path(ccb_mcp_server *s, const char *path) {
  if (s == NULL) {
    return;
  }
  s->ccb_path = path;
}

// This executable's path: the test override, or /proc/self/exe.
// Returns a malloc'd path or NULL.
static char *mcp_resolve_exe(ccb_mcp_server *s) {
  char buf[PATH_MAX];
  ssize_t n = 0;
  if (s->ccb_path != NULL) {
    return ccb_xstrdup(s->ccb_path);
  }
  n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) {
    return NULL;
  }
  buf[n] = '\0';
  return ccb_xstrdup(buf);
}

// Re-root on initialize: a rootUri holding a loadable ccb.toml
// replaces the server's project; anything else keeps it.
static void mcp_reroot(ccb_mcp_server *s, const char *dir) {
  char *toml = NULL;
  ccb_config *probe = NULL;
  ccb_diag_list dl;
  if (s == NULL || dir == NULL) {
    return;
  }
  toml = ccb_path_join(dir, "ccb.toml");
  if (!ccb_path_exists(toml)) {
    free(toml);
    return;
  }
  ccb_diag_list_init(&dl);
  if (ccb_config_load(toml, NULL, &probe, &dl) != CCB_OK ||
      probe == NULL) {
    ccb_diag_list_free(&dl);
    if (probe != NULL) {
      ccb_config_free(probe);
    }
    free(toml);
    return;
  }
  ccb_diag_list_free(&dl);
  ccb_config_free(probe);
  free(s->toml_path);
  free(s->config_dir);
  s->toml_path = toml;
  s->config_dir = ccb_dirname(toml);
}

// ---------- JSON helpers ----------

// Object-field builders: each appends ,"key":value to an object
// under construction, tracking whether a comma is needed in *first
// (start it at 1 after writing '{'). A NULL string renders as null.
static void mcp_field_str(ccb_str *s, int *first, const char *key,
    const char *value) {
  if (!*first) {
    ccb_str_append_c(s, ',');
  }
  *first = 0;
  ccb_str_append_c(s, '"');
  ccb_str_append(s, key);
  ccb_str_append(s, "\":");
  if (value != NULL) {
    ccb_json_escape(s, value);
  } else {
    ccb_str_append(s, "null");
  }
}

static void mcp_field_int(ccb_str *s, int *first, const char *key,
    long value) {
  if (!*first) {
    ccb_str_append_c(s, ',');
  }
  *first = 0;
  ccb_str_appendf(s, "\"%s\":%ld", key, value);
}

static void mcp_field_bool(ccb_str *s, int *first, const char *key,
    int value) {
  if (!*first) {
    ccb_str_append_c(s, ',');
  }
  *first = 0;
  ccb_str_appendf(s, "\"%s\":%s", key, value ? "true" : "false");
}

// Diagnostics array, same objects as the LSP's diagnostics section
// (code/phase/message/file null when absent/line as-is).
static void mcp_diags_array(ccb_str *out, const ccb_diag_list *diags) {
  size_t i = 0;
  ccb_str_append(out, "[");
  if (diags != NULL) {
    for (i = 0; i < diags->count; i++) {
      ccb_diag *d = &diags->items[i];
      int first = 1;
      if (i > 0) {
        ccb_str_append(out, ",");
      }
      ccb_str_append(out, "{");
      mcp_field_str(out, &first, "code", d->code);
      mcp_field_str(out, &first, "phase", d->phase);
      mcp_field_str(out, &first, "message", d->message);
      mcp_field_str(out, &first, "file", d->file);
      mcp_field_int(out, &first, "line", d->line);
      ccb_str_append(out, "}");
    }
  }
  ccb_str_append(out, "]");
}

// Load the server's config fresh (edits land on the next call).
// Returns CCB_OK with *cfg_out owned, else an error status with
// diags filled.
static ccb_status mcp_load_config(ccb_mcp_server *s, ccb_config **cfg_out,
    ccb_diag_list *diags) {
  if (ccb_config_load(s->toml_path, NULL, cfg_out, diags) != CCB_OK ||
      *cfg_out == NULL) {
    return CCB_ERR_CONFIG;
  }
  return CCB_OK;
}

// Tool result envelope: {"content":[{"type":"text","text":...}],
// "isError":bool}. text is already-built JSON or plain text.
static void mcp_tool_result(ccb_str *out, const char *text, int is_error) {
  ccb_str_append(out, "{\"content\":[{\"type\":\"text\",\"text\":");
  ccb_json_escape(out, text != NULL ? text : "");
  ccb_str_appendf(out, "}],\"isError\":%s}", is_error ? "true" : "false");
}

// Optional boolean argument, false when absent. Returns 1 on a
// usable value, 0 when the key holds a non-boolean.
static int mcp_bool_arg(const ccb_json_value *args, const char *key,
    int *out) {
  const ccb_json_value *v = NULL;
  *out = 0;
  if (args == NULL || args->type != CCB_JSON_OBJ) {
    return 1;
  }
  v = ccb_json_obj_get(args, key);
  if (v == NULL) {
    return 1;
  }
  if (v->type != CCB_JSON_BOOL) {
    return 0;
  }
  *out = v->boolean;
  return 1;
}

// Optional string argument, NULL when absent. Returns 1 on a
// usable value, 0 when the key holds a non-string.
static int mcp_str_arg(const ccb_json_value *args, const char *key,
    const char **out) {
  const ccb_json_value *v = NULL;
  *out = NULL;
  if (args == NULL || args->type != CCB_JSON_OBJ) {
    return 1;
  }
  v = ccb_json_obj_get(args, key);
  if (v == NULL) {
    return 1;
  }
  if (v->type != CCB_JSON_STR) {
    return 0;
  }
  *out = v->str;
  return 1;
}

// ---------- pure helpers (tested directly) ----------

// The last JSONL line in text whose "event" is one of events
// (NULL-terminated list). Returns a malloc'd line without its
// newline, or NULL. Unparseable lines are skipped, never fatal.
static char *mcp_last_event_line(const char *text,
    const char **events) {
  char *best = NULL;
  const char *p = NULL;
  if (text == NULL) {
    return NULL;
  }
  p = text;
  while (*p != '\0') {
    const char *eol = strchr(p, '\n');
    size_t len = eol == NULL ? strlen(p) : (size_t)(eol - p);
    if (len > 0 && p[0] == '{') {
      char *line = ccb_xmalloc(len + 1);
      ccb_json_value *v = NULL;
      const ccb_json_value *ev = NULL;
      memcpy(line, p, len);
      line[len] = '\0';
      v = ccb_json_parse((ccb_slice){ line, len }, NULL);
      ev = v == NULL ? NULL : ccb_json_obj_get(v, "event");
      if (ev != NULL && ev->type == CCB_JSON_STR && ev->str != NULL) {
        size_t k = 0;
        for (k = 0; events[k] != NULL; k++) {
          if (strcmp(ev->str, events[k]) == 0) {
            free(best);
            best = line;
            line = NULL;
            break;
          }
        }
      }
      ccb_json_free(v);
      free(line);
    }
    if (eol == NULL) {
      break;
    }
    p = eol + 1;
  }
  return best;
}

char *ccb_mcp_last_build_result(const char *child_stdout) {
  static const char *events[] = { "build_done", "build_summary", NULL };
  return mcp_last_event_line(child_stdout, events);
}

// The tasks array inside a build_done/build_summary object, as a
// malloc'd "[...]" substring, or NULL. Bracket matching skips
// string literals, so a "}" inside a reason string cannot end it.
static char *mcp_tasks_array(const char *build_json) {
  const char *key = NULL;
  const char *p = NULL;
  const char *start = NULL;
  int depth = 0;
  int in_str = 0;
  int esc = 0;
  if (build_json == NULL) {
    return NULL;
  }
  key = strstr(build_json, "\"tasks\"");
  if (key == NULL) {
    return NULL;
  }
  p = strchr(key + 7, '[');
  if (p == NULL) {
    return NULL;
  }
  start = p;
  for (; *p != '\0'; p++) {
    if (in_str) {
      if (esc) {
        esc = 0;
      } else if (*p == '\\') {
        esc = 1;
      } else if (*p == '"') {
        in_str = 0;
      }
      continue;
    }
    if (*p == '"') {
      in_str = 1;
      continue;
    }
    if (*p == '[') {
      depth++;
      continue;
    }
    if (*p == ']') {
      depth--;
      if (depth == 0) {
        size_t len = (size_t)(p - start) + 1;
        char *out = ccb_xmalloc(len + 1);
        memcpy(out, start, len);
        out[len] = '\0';
        return out;
      }
    }
  }
  return NULL;
}

typedef struct {
  const ccb_json_value *obj;
  long duration_ms;
} mcp_task_row;

static int mcp_task_cmp(const void *a, const void *b) {
  const mcp_task_row *ra = a;
  const mcp_task_row *rb = b;
  const ccb_json_value *ia = NULL;
  const ccb_json_value *ib = NULL;
  if (ra->duration_ms != rb->duration_ms) {
    return ra->duration_ms > rb->duration_ms ? -1 : 1;
  }
  ia = ccb_json_obj_get(ra->obj, "id");
  ib = ccb_json_obj_get(rb->obj, "id");
  if (ia == NULL || ia->str == NULL) {
    return ib == NULL || ib->str == NULL ? 0 : -1;
  }
  if (ib == NULL || ib->str == NULL) {
    return 1;
  }
  return strcmp(ia->str, ib->str);
}

// One task object from a parsed tasks entry, with its share.
static void mcp_profile_task(ccb_str *out, const ccb_json_value *obj,
    long duration_ms, double share) {
  const ccb_json_value *v = NULL;
  int first = 1;
  ccb_str_append(out, "{");
  v = ccb_json_obj_get(obj, "id");
  mcp_field_str(out, &first, "id",
    v != NULL && v->type == CCB_JSON_STR ? v->str : NULL);
  v = ccb_json_obj_get(obj, "state");
  mcp_field_str(out, &first, "state",
    v != NULL && v->type == CCB_JSON_STR ? v->str : NULL);
  mcp_field_int(out, &first, "duration_ms", duration_ms);
  v = ccb_json_obj_get(obj, "skipped");
  mcp_field_bool(out, &first, "skipped",
    v != NULL && v->type == CCB_JSON_BOOL && v->boolean);
  v = ccb_json_obj_get(obj, "skip_reason");
  mcp_field_str(out, &first, "skip_reason",
    v != NULL && v->type == CCB_JSON_STR ? v->str : NULL);
  ccb_str_appendf(out, ",\"share\":%.4f", share);
  ccb_str_append(out, "}");
}

char *ccb_mcp_profile_json(const char *build_json, char **err) {
  char *tasks_text = NULL;
  ccb_json_value *tasks = NULL;
  mcp_task_row *rows = NULL;
  ccb_str out;
  long total_ms = 0;
  size_t i = 0;
  if (err != NULL) {
    *err = NULL;
  }
  tasks_text = mcp_tasks_array(build_json);
  if (tasks_text == NULL) {
    if (err != NULL) {
      *err = ccb_xstrdup("no tasks array in build result");
    }
    return NULL;
  }
  tasks = ccb_json_parse((ccb_slice){ tasks_text, strlen(tasks_text) },
    NULL);
  free(tasks_text);
  if (tasks == NULL || tasks->type != CCB_JSON_ARR ||
      tasks->count == 0) {
    ccb_json_free(tasks);
    if (err != NULL) {
      *err = ccb_xstrdup("no tasks array in build result");
    }
    return NULL;
  }
  rows = ccb_xcalloc(tasks->count, sizeof(*rows));
  for (i = 0; i < tasks->count; i++) {
    const ccb_json_value *d = ccb_json_obj_get(tasks->items[i],
      "duration_ms");
    rows[i].obj = tasks->items[i];
    rows[i].duration_ms = d != NULL && d->type == CCB_JSON_NUM ?
      (long)d->num : -1;
    if (rows[i].duration_ms > 0) {
      total_ms += rows[i].duration_ms;
    }
  }
  qsort(rows, tasks->count, sizeof(*rows), mcp_task_cmp);
  ccb_str_init(&out);
  ccb_str_append(&out, "{\"total_ms\":");
  ccb_str_appendf(&out, "%ld,\"tasks\":[", total_ms);
  for (i = 0; i < tasks->count; i++) {
    long d = rows[i].duration_ms > 0 ? rows[i].duration_ms : 0;
    double share = total_ms > 0 ? (double)d / (double)total_ms : 0;
    if (i > 0) {
      ccb_str_append(&out, ",");
    }
    mcp_profile_task(&out, rows[i].obj, rows[i].duration_ms, share);
  }
  ccb_str_append(&out, "]}");
  free(rows);
  ccb_json_free(tasks);
  return out.buf != NULL ? out.buf : ccb_xstrdup("{\"total_ms\":0,\"tasks\":[]}");
}

// ---------- tool handlers ----------

// Handler return: 0 ok, 1 tool error, -1 invalid params.
// text_io carries the result text; is_error_io the isError flag;
// err_io carries the -32602 message on -1.
typedef int (*mcp_tool_fn)(ccb_mcp_server *s,
  const ccb_json_value *args, ccb_str *text_io, int *is_error_io,
  ccb_str *err_io);

static int tool_check(ccb_mcp_server *s, const ccb_json_value *args,
    ccb_str *text_io, int *is_error_io, ccb_str *err_io) {
  ccb_config *cfg = NULL;
  ccb_diag_list dl;
  (void)args;
  (void)err_io;
  *is_error_io = 0;
  ccb_diag_list_init(&dl);
  if (mcp_load_config(s, &cfg, &dl) != CCB_OK) {
    mcp_diags_array(text_io, &dl);
    ccb_diag_list_free(&dl);
    *is_error_io = 1;
    return 1;
  }
  ccb_diag_list_free(&dl);
  if (!an_preview_applicable(cfg)) {
    ccb_str_append(text_io,
      "{\"ok\":true,\"applicable\":false,\"diagnostics\":[]}");
    ccb_config_free(cfg);
    return 0;
  }
  {
    ccb_diag_list adl;
    an_analysis *analysis = NULL;
    long errors = 0;
    ccb_diag_list_init(&adl);
    if (ccb_analyze_project(cfg, &adl, &analysis) != CCB_OK ||
        analysis == NULL) {
      mcp_diags_array(text_io, &adl);
      ccb_diag_list_free(&adl);
      ccb_config_free(cfg);
      *is_error_io = 1;
      return 1;
    }
    ccb_diag_list_free(&adl);
    errors = an_project_diagnose(analysis);
    ccb_str_append(text_io, "{\"ok\":");
    ccb_str_append(text_io, errors == 0 ? "true" : "false");
    ccb_str_append(text_io, ",\"applicable\":true,\"diagnostics\":");
    mcp_diags_array(text_io, &analysis->diags);
    ccb_str_append(text_io, "}");
    an_project_free(analysis);
  }
  ccb_config_free(cfg);
  return 0;
}

// One graph task object, plus the tasks that depend on it.
static void mcp_explain_task(ccb_str *out, ccb_graph *g,
    ccb_task *task) {
  size_t i = 0;
  size_t j = 0;
  int first = 1;
  ccb_str_append(out, "{\"id\":");
  ccb_json_escape(out, task->id);
  ccb_str_append(out, ",\"type\":");
  ccb_json_escape(out, task->type != NULL ? task->type : "");
  ccb_str_append(out, ",\"deps\":[");
  for (i = 0; i < task->deps_count; i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_json_escape(out, task->deps[i]);
  }
  ccb_str_append(out, "],\"inputs\":[");
  for (i = 0; i < task->inputs_count; i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_str_append(out, "{\"name\":");
    ccb_json_escape(out, task->inputs[i].name);
    ccb_str_append(out, ",\"kind\":");
    ccb_json_escape(out,
      ccb_task_input_kind_name(task->inputs[i].kind));
    ccb_str_appendf(out, ",\"required\":%s}",
      task->inputs[i].required ? "true" : "false");
  }
  ccb_str_append(out, "],\"outputs\":[");
  for (i = 0; i < task->outputs_count; i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_json_escape(out, task->outputs[i]);
  }
  ccb_str_append(out, "],\"dependents\":[");
  for (i = 0; i < g->count; i++) {
    ccb_task *other = g->tasks[i];
    for (j = 0; j < other->deps_count; j++) {
      if (strcmp(other->deps[j], task->id) != 0) {
        continue;
      }
      if (!first) {
        ccb_str_append(out, ",");
      }
      first = 0;
      ccb_json_escape(out, other->id);
    }
  }
  ccb_str_append(out, "]}");
}

// Capture one FILE*-emitting graph dump (plan/affected JSON) into a
// malloc'd string without its trailing newline, or NULL.
static char *mcp_capture_graph(ccb_graph *g, int affected,
    const char *changed) {
  char *buf = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&buf, &size);
  ccb_status rc = CCB_OK;
  if (f == NULL) {
    return NULL;
  }
  rc = affected ? ccb_graph_emit_affected_json(g, changed, f) :
    ccb_graph_emit_plan_json(g, f);
  fclose(f);
  if (rc != CCB_OK) {
    free(buf);
    return NULL;
  }
  if (buf == NULL) {
    return ccb_xstrdup("");
  }
  if (size > 0 && buf[size - 1] == '\n') {
    buf[size - 1] = '\0';
  }
  return buf;
}

static int tool_explain(ccb_mcp_server *s, const ccb_json_value *args,
    ccb_str *text_io, int *is_error_io, ccb_str *err_io) {
  const char *task_id = NULL;
  const char *file = NULL;
  ccb_config *cfg = NULL;
  ccb_diag_list dl;
  ccb_graph *g = NULL;
  int aab = 0;
  *is_error_io = 0;
  if (!mcp_bool_arg(args, "aab", &aab) ||
      !mcp_str_arg(args, "task", &task_id) ||
      !mcp_str_arg(args, "file", &file)) {
    ccb_str_append(err_io, "arguments must be {aab?, task?, file?}");
    return -1;
  }
  if (task_id != NULL && file != NULL) {
    ccb_str_append(err_io, "pass task or file, not both");
    return -1;
  }
  ccb_diag_list_init(&dl);
  if (mcp_load_config(s, &cfg, &dl) != CCB_OK) {
    mcp_diags_array(text_io, &dl);
    ccb_diag_list_free(&dl);
    *is_error_io = 1;
    return 1;
  }
  ccb_diag_list_free(&dl);
  g = ccb_pipeline_graph_build(cfg, aab, &dl);
  if (g == NULL) {
    mcp_diags_array(text_io, &dl);
    ccb_diag_list_free(&dl);
    ccb_config_free(cfg);
    *is_error_io = 1;
    return 1;
  }
  ccb_diag_list_free(&dl);
  if (task_id != NULL) {
    ccb_task *task = ccb_graph_find(g, task_id);
    if (task == NULL) {
      ccb_str_append(err_io, "unknown task: ");
      ccb_str_append(err_io, task_id);
      ccb_graph_free(g);
      ccb_config_free(cfg);
      return -1;
    }
    mcp_explain_task(text_io, g, task);
  } else if (file != NULL) {
    // A relative path resolves against the project root when it
    // names a declared input that way, as in `ccb graph`.
    const char *changed = file;
    char *resolved = NULL;
    char *captured = NULL;
    if (!ccb_graph_has_input(g, changed) && changed[0] != '/' &&
        cfg->project_root != NULL) {
      resolved = ccb_path_join(cfg->project_root, changed);
      if (ccb_graph_has_input(g, resolved)) {
        changed = resolved;
      }
    }
    captured = mcp_capture_graph(g, 1, changed);
    free(resolved);
    if (captured == NULL) {
      ccb_str_append(text_io, "cannot explain file");
      ccb_graph_free(g);
      ccb_config_free(cfg);
      *is_error_io = 1;
      return 1;
    }
    ccb_str_append(text_io, captured);
    free(captured);
  } else {
    char *captured = mcp_capture_graph(g, 0, NULL);
    if (captured == NULL) {
      ccb_str_append(text_io, "cannot explain plan");
      ccb_graph_free(g);
      ccb_config_free(cfg);
      *is_error_io = 1;
      return 1;
    }
    ccb_str_append(text_io, captured);
    free(captured);
  }
  ccb_graph_free(g);
  ccb_config_free(cfg);
  return 0;
}

static int tool_deps(ccb_mcp_server *s, const ccb_json_value *args,
    ccb_str *text_io, int *is_error_io, ccb_str *err_io) {
  ccb_config *cfg = NULL;
  ccb_diag_list dl;
  (void)args;
  (void)err_io;
  *is_error_io = 0;
  ccb_diag_list_init(&dl);
  if (mcp_load_config(s, &cfg, &dl) != CCB_OK) {
    mcp_diags_array(text_io, &dl);
    ccb_diag_list_free(&dl);
    *is_error_io = 1;
    return 1;
  }
  ccb_diag_list_free(&dl);
  if (cfg->maven_count == 0) {
    ccb_str_append(text_io,
      "{\"entries\":[],\"aars\":0,\"jars\":0}");
    ccb_config_free(cfg);
    return 0;
  }
  {
    ccb_maven_result mv;
    size_t i = 0;
    memset(&mv, 0, sizeof(mv));
    ccb_diag_list_init(&dl);
    if (ccb_maven_resolve(cfg, 0, 0, 1, &mv, &dl) != CCB_OK) {
      mcp_diags_array(text_io, &dl);
      ccb_diag_list_free(&dl);
      ccb_config_free(cfg);
      *is_error_io = 1;
      return 1;
    }
    ccb_diag_list_free(&dl);
    ccb_str_append(text_io, "{\"entries\":[");
    for (i = 0; i < mv.entries_count; i++) {
      ccb_maven_entry *e = &mv.entries[i];
      int first = 1;
      ccb_str coord;
      if (i > 0) {
        ccb_str_append(text_io, ",");
      }
      ccb_str_init(&coord);
      ccb_str_appendf(&coord, "%s:%s:%s", e->group, e->artifact,
        e->version);
      ccb_str_append(text_io, "{");
      mcp_field_str(text_io, &first, "coordinate", coord.buf);
      mcp_field_str(text_io, &first, "packaging", e->packaging);
      mcp_field_str(text_io, &first, "path", e->path);
      mcp_field_str(text_io, &first, "sha256", e->sha256);
      ccb_str_append(text_io, "}");
      ccb_str_free(&coord);
    }
    ccb_str_appendf(text_io, "],\"aars\":%zu,\"jars\":%zu}",
      mv.aars_count, mv.jars_count);
    ccb_maven_result_free(&mv);
  }
  ccb_config_free(cfg);
  return 0;
}

// ---------- build / profile child ----------

typedef enum {
  MCP_BUILD_REAL,
  MCP_BUILD_DRY,
  MCP_BUILD_EXPLAIN
} mcp_build_mode;

// Spawn `ccb build` (this executable) in the project dir and
// capture its output. Returns 1 when the child ran (check
// r->exit_code), 0 when spawning itself failed.
static int mcp_spawn_build(ccb_mcp_server *s, int aab,
    mcp_build_mode mode, ccb_proc_result *r) {
  char *exe = mcp_resolve_exe(s);
  char *argv[8];
  int n = 0;
  if (exe == NULL) {
    return 0;
  }
  argv[n++] = exe;
  if (mode == MCP_BUILD_REAL || mode == MCP_BUILD_EXPLAIN) {
    argv[n++] = "--json";
  }
  if (mode == MCP_BUILD_EXPLAIN) {
    argv[n++] = "--explain";
  }
  if (mode == MCP_BUILD_DRY) {
    argv[n++] = "--dry-run";
  }
  if (aab) {
    argv[n++] = "--aab";
  }
  argv[n++] = "build";
  argv[n] = NULL;
  if (ccb_proc_run(argv, s->config_dir, NULL, r) != CCB_OK) {
    free(exe);
    return 0;
  }
  free(exe);
  return 1;
}

// Dry-run stdout (one command per line) as a JSON object.
static void mcp_dry_run_json(ccb_str *out, const char *text) {
  const char *p = NULL;
  int first = 1;
  ccb_str_append(out, "{\"dry_run\":true,\"commands\":[");
  if (text != NULL) {
    p = text;
    while (*p != '\0') {
      const char *eol = strchr(p, '\n');
      size_t len = eol == NULL ? strlen(p) : (size_t)(eol - p);
      if (len > 0) {
        char *line = ccb_xmalloc(len + 1);
        memcpy(line, p, len);
        line[len] = '\0';
        if (!first) {
          ccb_str_append(out, ",");
        }
        first = 0;
        ccb_json_escape(out, line);
        free(line);
      }
      if (eol == NULL) {
        break;
      }
      p = eol + 1;
    }
  }
  ccb_str_append(out, "]}");
}

static int tool_build(ccb_mcp_server *s, const ccb_json_value *args,
    ccb_str *text_io, int *is_error_io, ccb_str *err_io) {
  int aab = 0;
  int dry_run = 0;
  int explain = 0;
  ccb_proc_result r;
  mcp_build_mode mode = MCP_BUILD_REAL;
  (void)err_io;
  *is_error_io = 0;
  if (!mcp_bool_arg(args, "aab", &aab) ||
      !mcp_bool_arg(args, "dry_run", &dry_run) ||
      !mcp_bool_arg(args, "explain", &explain)) {
    ccb_str_append(err_io, "arguments must be {aab?, dry_run?, explain?}");
    return -1;
  }
  if (dry_run && explain) {
    ccb_str_append(err_io, "pass dry_run or explain, not both");
    return -1;
  }
  if (dry_run) {
    mode = MCP_BUILD_DRY;
  } else if (explain) {
    mode = MCP_BUILD_EXPLAIN;
  }
  memset(&r, 0, sizeof(r));
  if (!mcp_spawn_build(s, aab, mode, &r)) {
    ccb_str_append(text_io, "cannot locate the ccb executable");
    *is_error_io = 1;
    return 1;
  }
  if (mode == MCP_BUILD_DRY) {
    if (r.exit_code != 0) {
      ccb_str_append(text_io,
        r.err != NULL && r.err[0] != '\0' ? r.err :
        r.out != NULL ? r.out : "dry-run build failed");
      ccb_proc_result_free(&r);
      *is_error_io = 1;
      return 1;
    }
    mcp_dry_run_json(text_io, r.out);
    ccb_proc_result_free(&r);
    return 0;
  }
  if (mode == MCP_BUILD_EXPLAIN) {
    static const char *events[] = { "build_plan", NULL };
    char *plan = mcp_last_event_line(r.out, events);
    if (r.exit_code != 0 || plan == NULL) {
      ccb_str_append(text_io,
        r.err != NULL && r.err[0] != '\0' ? r.err :
        r.out != NULL ? r.out : "explain build failed");
      free(plan);
      ccb_proc_result_free(&r);
      *is_error_io = 1;
      return 1;
    }
    ccb_str_append(text_io, plan);
    free(plan);
    ccb_proc_result_free(&r);
    return 0;
  }
  {
    char *result = ccb_mcp_last_build_result(r.out);
    if (result == NULL) {
      ccb_str_append(text_io,
        r.err != NULL && r.err[0] != '\0' ? r.err :
        r.out != NULL && r.out[0] != '\0' ? r.out :
        "build produced no result");
      ccb_proc_result_free(&r);
      *is_error_io = 1;
      return 1;
    }
    ccb_str_append(text_io, result);
    free(result);
    if (r.exit_code != 0) {
      *is_error_io = 1;
    }
    ccb_proc_result_free(&r);
    return *is_error_io ? 1 : 0;
  }
}

static int tool_profile(ccb_mcp_server *s, const ccb_json_value *args,
    ccb_str *text_io, int *is_error_io, ccb_str *err_io) {
  int aab = 0;
  ccb_proc_result r;
  char *result = NULL;
  char *profile = NULL;
  char *perr = NULL;
  (void)err_io;
  *is_error_io = 0;
  if (!mcp_bool_arg(args, "aab", &aab)) {
    ccb_str_append(err_io, "arguments must be {aab?}");
    return -1;
  }
  memset(&r, 0, sizeof(r));
  if (!mcp_spawn_build(s, aab, MCP_BUILD_REAL, &r)) {
    ccb_str_append(text_io, "cannot locate the ccb executable");
    *is_error_io = 1;
    return 1;
  }
  result = ccb_mcp_last_build_result(r.out);
  if (r.exit_code != 0 || result == NULL) {
    ccb_str_append(text_io,
      r.err != NULL && r.err[0] != '\0' ? r.err :
      r.out != NULL && r.out[0] != '\0' ? r.out :
      "build produced no result");
    free(result);
    ccb_proc_result_free(&r);
    *is_error_io = 1;
    return 1;
  }
  ccb_proc_result_free(&r);
  profile = ccb_mcp_profile_json(result, &perr);
  free(result);
  if (profile == NULL) {
    ccb_str_append(text_io, perr != NULL ? perr : "no profile");
    free(perr);
    *is_error_io = 1;
    return 1;
  }
  ccb_str_append(text_io, profile);
  free(profile);
  return 0;
}

// ---------- tools table ----------

static const struct {
  const char *name;
  const char *description;
  const char *schema; // inputSchema JSON (properties only, literal)
  mcp_tool_fn fn;
} mcp_tools[] = {
  { "build",
    "Build the project APK (or .aab with aab). Returns the build_done object; on failure the build_summary object.",
    "{\"type\":\"object\",\"properties\":{\"aab\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"},\"explain\":{\"type\":\"boolean\"}}}",
    tool_build },
  { "check",
    "Report project warnings from the static analysis core. Returns ok, applicable, and the diagnostics array.",
    "{\"type\":\"object\",\"properties\":{}}",
    tool_check },
  { "explain",
    "Explain the build plan: no arguments returns the plan; task returns one task with its dependents; file returns the tasks a changed input invalidates.",
    "{\"type\":\"object\",\"properties\":{\"aab\":{\"type\":\"boolean\"},\"task\":{\"type\":\"string\"},\"file\":{\"type\":\"string\"}}}",
    tool_explain },
  { "deps",
    "List the resolved Maven dependencies (cache-only) with coordinates, packaging, cache paths, and hashes.",
    "{\"type\":\"object\",\"properties\":{}}",
    tool_deps },
  { "profile",
    "Build the project and return per-task durations with shares of total time, slowest first.",
    "{\"type\":\"object\",\"properties\":{\"aab\":{\"type\":\"boolean\"}}}",
    tool_profile },
};

static void mcp_tools_list(ccb_str *out) {
  size_t i = 0;
  ccb_str_append(out, "{\"tools\":[");
  for (i = 0; i < sizeof(mcp_tools) / sizeof(*mcp_tools); i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_str_append(out, "{\"name\":");
    ccb_json_escape(out, mcp_tools[i].name);
    ccb_str_append(out, ",\"description\":");
    ccb_json_escape(out, mcp_tools[i].description);
    ccb_str_append(out, ",\"inputSchema\":");
    ccb_str_append(out, mcp_tools[i].schema);
    ccb_str_append(out, "}");
  }
  ccb_str_append(out, "]}");
}

// ---------- dispatch ----------

static int mcp_handle(ccb_mcp_server *s, const char *body, int out_fd) {
  ccb_json_value *msg = NULL;
  char *err = NULL;
  const ccb_json_value *method_v = NULL;
  const ccb_json_value *id_v = NULL;
  const ccb_json_value *params = NULL;
  const char *method = NULL;
  int is_request = 0;
  msg = ccb_json_parse((ccb_slice){ body, strlen(body) }, &err);
  if (msg == NULL) {
    free(err);
    lsp_send_error(out_fd, NULL, -32700, "Parse error");
    return 0;
  }
  if (msg->type != CCB_JSON_OBJ) {
    ccb_json_free(msg);
    return 0;
  }
  method_v = ccb_json_obj_get(msg, "method");
  if (method_v == NULL || method_v->type != CCB_JSON_STR ||
      method_v->str == NULL) {
    ccb_json_free(msg);
    return 0;
  }
  method = method_v->str;
  id_v = ccb_json_obj_get(msg, "id");
  is_request = id_v != NULL;
  params = ccb_json_obj_get(msg, "params");
  if (s->shutdown && is_request) {
    lsp_send_error(out_fd, id_v, -32600, "server shut down");
    ccb_json_free(msg);
    return 0;
  }
  if (s->shutdown && !is_request) {
    if (strcmp(method, "exit") == 0) {
      ccb_json_free(msg);
      return 1;
    }
    ccb_json_free(msg);
    return 0;
  }
  if (!is_request) {
    if (strcmp(method, "exit") == 0) {
      ccb_json_free(msg);
      return 1;
    }
    ccb_json_free(msg);
    return 0;
  }
  if (strcmp(method, "initialize") == 0) {
    char *root = lsp_init_root(params);
    ccb_str result;
    if (root != NULL) {
      mcp_reroot(s, root);
      free(root);
    }
    ccb_str_init(&result);
    ccb_str_append(&result,
      "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},"
      "\"serverInfo\":{\"name\":\"ccb mcp\",\"version\":\"");
    ccb_str_append(&result, CCB_VERSION);
    ccb_str_append(&result, "\"}}");
    lsp_send_result(out_fd, id_v,
      result.buf != NULL ? result.buf : "{}");
    ccb_str_free(&result);
    ccb_json_free(msg);
    return 0;
  }
  if (strcmp(method, "shutdown") == 0) {
    s->shutdown = 1;
    lsp_send_result(out_fd, id_v, "null");
    ccb_json_free(msg);
    return 0;
  }
  if (strcmp(method, "tools/list") == 0) {
    ccb_str result;
    ccb_str_init(&result);
    mcp_tools_list(&result);
    lsp_send_result(out_fd, id_v,
      result.buf != NULL ? result.buf : "{}");
    ccb_str_free(&result);
    ccb_json_free(msg);
    return 0;
  }
  if (strcmp(method, "tools/call") == 0) {
    const ccb_json_value *name_v = NULL;
    const ccb_json_value *args = NULL;
    size_t i = 0;
    if (params == NULL || params->type != CCB_JSON_OBJ) {
      lsp_send_error(out_fd, id_v, -32602,
        "tools/call needs {name, arguments?}");
      ccb_json_free(msg);
      return 0;
    }
    name_v = ccb_json_obj_get(params, "name");
    if (name_v == NULL || name_v->type != CCB_JSON_STR ||
        name_v->str == NULL) {
      lsp_send_error(out_fd, id_v, -32602,
        "tools/call needs a tool name");
      ccb_json_free(msg);
      return 0;
    }
    args = ccb_json_obj_get(params, "arguments");
    if (args != NULL && args->type != CCB_JSON_OBJ) {
      lsp_send_error(out_fd, id_v, -32602,
        "arguments must be an object");
      ccb_json_free(msg);
      return 0;
    }
    for (i = 0; i < sizeof(mcp_tools) / sizeof(*mcp_tools); i++) {
      if (strcmp(name_v->str, mcp_tools[i].name) != 0) {
        continue;
      }
      {
        ccb_str text;
        ccb_str errmsg;
        ccb_str result;
        int is_error = 0;
        int rc = 0;
        ccb_str_init(&text);
        ccb_str_init(&errmsg);
        rc = mcp_tools[i].fn(s, args, &text, &is_error, &errmsg);
        if (rc < 0) {
          lsp_send_error(out_fd, id_v, -32602,
            errmsg.buf != NULL ? errmsg.buf : "invalid params");
        } else {
          ccb_str_init(&result);
          mcp_tool_result(&result,
            text.buf != NULL ? text.buf : "", is_error);
          lsp_send_result(out_fd, id_v,
            result.buf != NULL ? result.buf : "{}");
          ccb_str_free(&result);
        }
        ccb_str_free(&text);
        ccb_str_free(&errmsg);
      }
      ccb_json_free(msg);
      return 0;
    }
    lsp_send_error(out_fd, id_v, -32602, "unknown tool");
    ccb_json_free(msg);
    return 0;
  }
  lsp_send_error(out_fd, id_v, -32601, "Method not found");
  ccb_json_free(msg);
  return 0;
}

// ---------- run loop ----------

int ccb_mcp_run(ccb_mcp_server *s, int in_fd, int out_fd) {
  lsp_reader rd;
  int exit_requested = 0;
  if (s == NULL) {
    return 1;
  }
  memset(&rd, 0, sizeof(rd));
  rd.fd = in_fd;
  signal(SIGPIPE, SIG_IGN);
  for (;;) {
    for (;;) {
      char *body = NULL;
      int pr = lsp_reader_next(&rd, &body);
      if (pr == 0) {
        break;
      }
      if (pr == 2) {
        continue;
      }
      if (mcp_handle(s, body, out_fd)) {
        free(body);
        exit_requested = 1;
        break;
      }
      free(body);
    }
    if (exit_requested || rd.eof) {
      break;
    }
    if (!lsp_reader_more(&rd) && rd.eof) {
      break;
    }
  }
  free(rd.buf);
  return s->shutdown ? 0 : 1;
}
