// ccb_log: quiet-by-default logging. In JSON mode, phase/warning/cache
// events go to stdout as JSONL; in human mode they go to stderr as short
// lines. Human prose never appears on stdout in JSON mode.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_json.h"
#include "ccb_str.h"
#include "ccb_log.h"
#include <stdarg.h>

void ccb_log_init(ccb_log *log, int json, int verbose) {
  log->json = json;
  log->verbose = verbose;
  log->explain = 0;
  log->last_cache_reason = NULL;
}

// Start a JSONL event object: `{"event":"<event>"`.
static void log_json_start(ccb_str *out, const char *event) {
  ccb_str_init(out);
  ccb_str_append(out, "{\"event\":\"");
  ccb_str_append(out, event);
  ccb_str_append(out, "\"");
}

// Append `,"key":"escaped-value"` to a JSON object under construction.
static void log_json_field(ccb_str *out, const char *key, const char *value) {
  ccb_str_append(out, ",\"");
  ccb_str_append(out, key);
  ccb_str_append(out, "\":");
  ccb_json_escape(out, value);
}

// Same, but only when value is non-NULL.
static void log_json_field_opt(ccb_str *out, const char *key, const char *value) {
  if (value != NULL) {
    log_json_field(out, key, value);
  }
}

// Finish a JSONL event object and print it.
static void log_json_emit(ccb_str *out) {
  ccb_str_append(out, "}\n");
  fputs(out->buf != NULL ? out->buf : "", stdout);
  ccb_str_free(out);
}

void ccb_log_phase_start(ccb_log *log, const char *phase) {
  if (log->json) {
    ccb_str out;
    log_json_start(&out, "phase");
    log_json_field(&out, "phase", phase);
    ccb_str_append(&out, ",\"status\":\"started\"");
    log_json_emit(&out);
  } else {
    fprintf(stderr, "ccb: %s...\n", phase);
  }
}

void ccb_log_phase_done(ccb_log *log, const char *phase, long duration_ms) {
  if (log->json) {
    ccb_str out;
    log_json_start(&out, "phase");
    log_json_field(&out, "phase", phase);
    ccb_str_appendf(&out, ",\"status\":\"finished\",\"duration_ms\":%ld", duration_ms);
    log_json_emit(&out);
  } else {
    fprintf(stderr, "ccb: %s done (%ld ms)\n", phase, duration_ms);
  }
}

void ccb_log_warning(ccb_log *log, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char buf[1024];
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (log->json) {
    ccb_str out;
    log_json_start(&out, "warning");
    log_json_field(&out, "message", buf);
    log_json_emit(&out);
  } else {
    fprintf(stderr, "ccb: warning: %s\n", buf);
  }
}

void ccb_log_info(ccb_log *log, const char *fmt, ...) {
  if (log->json) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "ccb: ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
}

void ccb_log_cache(ccb_log *log, const char *stage, int hit, const char *reason) {
  // Record the reason for the executor's skip_reason, even in
  // explain mode (where the event itself is suppressed): the
  // reason is task-result data, not chatter.
  log->last_cache_reason = reason;
  // In explain mode the stdout step table is the product; cache chatter
  // on stderr would only be noise.
  if (log->explain) {
    return;
  }
  if (log->json) {
    ccb_str out;
    log_json_start(&out, "cache");
    log_json_field(&out, "stage", stage);
    ccb_str_append(&out, hit ? ",\"hit\":true" : ",\"hit\":false");
    log_json_field(&out, "reason", reason);
    log_json_emit(&out);
  } else {
    fprintf(stderr, "ccb: cache %s: %s (%s)\n", stage, hit ? "hit" : "miss", reason);
  }
}

void ccb_log_task_start(ccb_log *log, const char *task_id) {
  if (!log->json) {
    return;
  }
  ccb_str out;
  log_json_start(&out, "task");
  log_json_field(&out, "task", task_id);
  ccb_str_append(&out, ",\"status\":\"started\"");
  log_json_emit(&out);
}

void ccb_log_task_done(ccb_log *log, const char *task_id,
    long duration_ms, int skipped, const char *skip_reason) {
  if (!log->json) {
    return;
  }
  ccb_str out;
  log_json_start(&out, "task");
  log_json_field(&out, "task", task_id);
  ccb_str_appendf(&out, ",\"status\":\"finished\",\"duration_ms\":%ld,\"result\":\"%s\"",
    duration_ms, skipped ? "skipped" : "done");
  log_json_field_opt(&out, "reason", skip_reason);
  log_json_emit(&out);
}

void ccb_log_task_failed(ccb_log *log, const char *task_id,
    long duration_ms) {
  if (!log->json) {
    return;
  }
  ccb_str out;
  log_json_start(&out, "task");
  log_json_field(&out, "task", task_id);
  ccb_str_appendf(&out, ",\"status\":\"finished\",\"duration_ms\":%ld,\"result\":\"failed\"",
    duration_ms);
  log_json_emit(&out);
}

void ccb_log_tool_output(ccb_log *log, const char *phase, const char *out, const char *err) {
  if (!log->verbose) {
    return;
  }
  if (log->json) {
    ccb_str s;
    log_json_start(&s, "tool_output");
    log_json_field(&s, "phase", phase);
    log_json_field(&s, "stdout", out == NULL ? "" : out);
    log_json_field(&s, "stderr", err == NULL ? "" : err);
    log_json_emit(&s);
    return;
  }
  fprintf(stderr, "ccb: --- %s stdout ---\n%s", phase, out != NULL ? out : "");
  fprintf(stderr, "ccb: --- %s stderr ---\n%s", phase, err != NULL ? err : "");
}
