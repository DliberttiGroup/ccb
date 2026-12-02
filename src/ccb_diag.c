// ccb_diag: structured diagnostics (code + phase + message, with
// optional position, command, and suggestion) and lists of them.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_json.h"
#include "ccb_str.h"
#include "ccb_diag.h"
#include <pthread.h>

// Guards ccb_diag_list_push: two module tasks failing at once push
// onto the shared list, whose grow reallocates it (stage 6 (d)).
// A process-wide lock is enough — pushes are rare next to compile
// time — and it needs no lifecycle: static init, never destroyed.
static pthread_mutex_t ccb_diag_mu = PTHREAD_MUTEX_INITIALIZER;

// Task running on this thread (stage 6 (d), see the header).
static _Thread_local const char *ccb_diag_task = NULL;

void ccb_diag_set_current_task(const char *task_id) {
  ccb_diag_task = task_id;
}

const char *ccb_diag_current_task(void) {
  return ccb_diag_task;
}

void ccb_diag_init(ccb_diag *d) {
  memset(d, 0, sizeof(*d));
  d->line = -1;
  d->col = -1;
}

void ccb_diag_clear(ccb_diag *d) {
  char **fields[] = { &d->code, &d->phase, &d->message, &d->file,
    &d->command, &d->workdir, &d->suggestion, &d->task_id };
  for (size_t i = 0; i < CCB_ARRAY_LEN(fields); i++) {
    free(*fields[i]);
  }
  ccb_diag_init(d);
}

static char *ccb_dup_or_null(const char *s) {
  return s == NULL ? NULL : ccb_xstrdup(s);
}

// Shared setter: clear, then take owned copies of every field.
static void ccb_diag_set_all(ccb_diag *d, const char *code,
    const char *phase, const char *message, const char *file,
    long line, long col, const char *command, const char *workdir,
    const char *suggestion) {
  ccb_diag_clear(d);
  d->code = ccb_dup_or_null(code);
  d->phase = ccb_dup_or_null(phase);
  d->message = ccb_dup_or_null(message);
  d->file = ccb_dup_or_null(file);
  d->line = line;
  d->col = col;
  d->command = ccb_dup_or_null(command);
  d->workdir = ccb_dup_or_null(workdir);
  d->suggestion = ccb_dup_or_null(suggestion);
}

ccb_diag ccb_diag_make(const char *code, const char *phase, const char *message) {
  ccb_diag d;
  memset(&d, 0, sizeof(d));
  ccb_diag_set(&d, code, phase, message);
  return d;
}

void ccb_diag_set(ccb_diag *d, const char *code, const char *phase, const char *message) {
  ccb_diag_set_all(d, code, phase, message, NULL, -1, -1, NULL, NULL, NULL);
}

void ccb_diag_set_full(ccb_diag *d, const char *code, const char *phase,
    const char *message, const char *file, long line, long col,
    const char *command, const char *workdir, const char *suggestion) {
  ccb_diag_set_all(d, code, phase, message, file, line, col, command,
    workdir, suggestion);
}

void ccb_diag_emit_human(const ccb_diag *d, FILE *f) {
  fprintf(f, "error[%s] (%s)", d->code != NULL ? d->code : "CCB-E0000",
    d->phase != NULL ? d->phase : "?");
  if (d->task_id != NULL) {
    fprintf(f, " [task %s]", d->task_id);
  }
  fprintf(f, ": %s\n", d->message != NULL ? d->message : "unknown error");
  if (d->file != NULL) {
    fprintf(f, "  at %s:%ld:%ld\n", d->file, d->line, d->col);
  }
  if (d->command != NULL) {
    fprintf(f, "  command: %s\n", d->command);
  }
  if (d->workdir != NULL) {
    fprintf(f, "  workdir: %s\n", d->workdir);
  }
  if (d->suggestion != NULL) {
    fprintf(f, "  suggestion: %s\n", d->suggestion);
  }
}

// Append `,"key":"escaped-value"` to a JSON object under construction.
static void diag_json_field(ccb_str *out, const char *key, const char *value) {
  ccb_str_append(out, ",\"");
  ccb_str_append(out, key);
  ccb_str_append(out, "\":");
  ccb_json_escape(out, value);
}

// Same, but only when value is non-NULL.
static void diag_json_field_opt(ccb_str *out, const char *key, const char *value) {
  if (value != NULL) {
    diag_json_field(out, key, value);
  }
}

void ccb_diag_emit_json(const ccb_diag *d, FILE *f) {
  ccb_str out;
  ccb_str_init(&out);
  ccb_str_append(&out, "{\"event\":\"error\"");
  diag_json_field(&out, "code", d->code != NULL ? d->code : "CCB-E0000");
  diag_json_field(&out, "phase", d->phase != NULL ? d->phase : "");
  diag_json_field(&out, "message", d->message != NULL ? d->message : "");
  diag_json_field_opt(&out, "file", d->file);
  if (d->file != NULL) {
    ccb_str_appendf(&out, ",\"line\":%ld,\"col\":%ld", d->line, d->col);
  }
  diag_json_field_opt(&out, "command", d->command);
  diag_json_field_opt(&out, "workdir", d->workdir);
  diag_json_field_opt(&out, "suggestion", d->suggestion);
  diag_json_field_opt(&out, "task", d->task_id);
  ccb_str_append(&out, "}\n");
  fputs(out.buf != NULL ? out.buf : "", f);
  ccb_str_free(&out);
}

void ccb_diag_list_init(ccb_diag_list *l) {
  l->items = NULL;
  l->count = 0;
  l->cap = 0;
}

void ccb_diag_list_free(ccb_diag_list *l) {
  for (size_t i = 0; i < l->count; i++) {
    ccb_diag_clear(&l->items[i]);
  }
  free(l->items);
  l->items = NULL;
  l->count = 0;
  l->cap = 0;
}

void ccb_diag_list_push(ccb_diag_list *l, ccb_diag *d) {
  pthread_mutex_lock(&ccb_diag_mu);
  if (l->count == l->cap) {
    l->items = ccb_xgrow(l->items, &l->cap, sizeof(*l->items), 8);
  }
  l->items[l->count] = *d;
  // Stamp from the running task (stage 6 (d)): a push-time stamp
  // is the only correct one under concurrency — a post-run range
  // stamp cannot tell two failing tasks' diags apart.
  if (l->items[l->count].task_id == NULL && ccb_diag_task != NULL) {
    l->items[l->count].task_id = ccb_xstrdup(ccb_diag_task);
  }
  l->count++;
  pthread_mutex_unlock(&ccb_diag_mu);
  memset(d, 0, sizeof(*d));
  d->line = -1;
  d->col = -1;
}

void ccb_diag_emit_warning_human(const ccb_diag *d, FILE *f) {
  fprintf(f, "warning: %s: %s\n", d->code != NULL ? d->code : "CCB-W0000",
    d->message != NULL ? d->message : "unknown warning");
  if (d->suggestion != NULL) {
    fprintf(f, "  suggestion: %s\n", d->suggestion);
  }
}

void ccb_diag_emit_warning_json(const ccb_diag *d, FILE *f) {
  ccb_str out;
  ccb_str_init(&out);
  ccb_str_append(&out, "{\"event\":\"warning\"");
  diag_json_field(&out, "code", d->code != NULL ? d->code : "CCB-W0000");
  diag_json_field(&out, "phase", d->phase != NULL ? d->phase : "");
  diag_json_field(&out, "message", d->message != NULL ? d->message : "");
  diag_json_field_opt(&out, "suggestion", d->suggestion);
  ccb_str_append(&out, "}\n");
  fputs(out.buf != NULL ? out.buf : "", f);
  ccb_str_free(&out);
}

void ccb_diag_list_emit_warnings(const ccb_diag_list *l, FILE *f, int json) {
  for (size_t i = 0; i < l->count; i++) {
    if (json) {
      ccb_diag_emit_warning_json(&l->items[i], f);
    } else {
      ccb_diag_emit_warning_human(&l->items[i], f);
    }
  }
}

void ccb_diag_list_emit_human(const ccb_diag_list *l, FILE *f) {
  for (size_t i = 0; i < l->count; i++) {
    ccb_diag_emit_human(&l->items[i], f);
  }
}

void ccb_diag_list_emit_json(const ccb_diag_list *l, FILE *f) {
  for (size_t i = 0; i < l->count; i++) {
    ccb_diag_emit_json(&l->items[i], f);
  }
}
