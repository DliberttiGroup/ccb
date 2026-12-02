// ccb_diag: structured diagnostics. Every error carries a stable code
// (see docs/diagnostics.md), the phase that failed, a message, optional
// source position, the exact command that failed, and one concrete
// suggestion. Ownership: all string fields are malloc'd; free with
// ccb_diag_clear. A diag moved into a list must not be cleared by the
// caller afterwards.
#ifndef CCB_DIAG_H
#define CCB_DIAG_H

#include "ccb_common.h"

typedef struct {
  char *code;
  char *phase;
  char *message;
  char *file;
  long line;
  long col;
  char *command;
  char *workdir;
  char *suggestion;
  // Task that produced this diagnostic, when known (Phase 1 graph
  // execution stamps it on diags a failed task adds). NULL when the
  // diagnostic is not tied to a task.
  char *task_id;
} ccb_diag;

void ccb_diag_init(ccb_diag *d);
void ccb_diag_clear(ccb_diag *d);
// Build a diagnostic from scratch (all fields owned by the result).
ccb_diag ccb_diag_make(const char *code, const char *phase, const char *message);
void ccb_diag_set(ccb_diag *d, const char *code, const char *phase, const char *message);
void ccb_diag_set_full(ccb_diag *d, const char *code, const char *phase,
  const char *message, const char *file, long line, long col,
  const char *command, const char *workdir, const char *suggestion);
void ccb_diag_emit_human(const ccb_diag *d, FILE *f);
void ccb_diag_emit_json(const ccb_diag *d, FILE *f);
// Warning form of one diagnostic: human `warning: CODE: message` +
// suggestion, JSON `{"event":"warning",...}`. Warnings are never
// errors: they must go through these emitters, never
// ccb_diag_emit_human / ccb_print_diags, which both say "error".
void ccb_diag_emit_warning_human(const ccb_diag *d, FILE *f);
void ccb_diag_emit_warning_json(const ccb_diag *d, FILE *f);

typedef struct {
  ccb_diag *items;
  size_t count;
  size_t cap;
} ccb_diag_list;

void ccb_diag_list_init(ccb_diag_list *l);
void ccb_diag_list_free(ccb_diag_list *l);
// Moves ownership of *d into the list; the caller must not clear *d after.
// A diagnostic pushed while a task runs (see below) is stamped
// with that task's ID when it has none.
void ccb_diag_list_push(ccb_diag_list *l, ccb_diag *d);
// The task currently running on this thread, for diag stamping
// (stage 6 (d)). Both executors set it around a task's run
// function and clear it after, so a diagnostic pushed from inside
// the run — from any worker thread — carries its task's ID. NULL
// outside a task run (driver thread, validation): those diags stay
// unstamped, and the sequential executor's range stamp still
// covers them on failure.
void ccb_diag_set_current_task(const char *task_id);
const char *ccb_diag_current_task(void);
void ccb_diag_list_emit_human(const ccb_diag_list *l, FILE *f);
void ccb_diag_list_emit_json(const ccb_diag_list *l, FILE *f);
// Print each diagnostic as a warning (never as an error), human or
// JSON, on the given stream. CLI use passes stderr: in JSON mode
// stdout must stay a single parseable object for `check --json` /
// `doctor --json`, so warning events never go there.
void ccb_diag_list_emit_warnings(const ccb_diag_list *l, FILE *f, int json);

#endif
