// ccb_analyze_lsp_internal.h: shared internals for the ccb_lsp.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_ANALYZE_LSP_INTERNAL_H
#define CCB_ANALYZE_LSP_INTERNAL_H

#include "ccb_lsp.h"
#include "ccb_analyze_trace.h"
#include "ccb_watch.h"
#include "ccb_json.h"
#include "ccb_fs.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  char *path;
  char *text;
} ccb_lsp_doc;

typedef struct {
  char *path;
  long long mtime_sec;
  long mtime_nsec;
  long long size;
} ccb_lsp_stat;

struct ccb_lsp_server {
  char *toml_path; // malloc'd absolute
  char *config_dir; // malloc'd (dirname of toml_path)
  ccb_config *cfg; // owned
  an_trace *trace; // owned or NULL
  // XML inputs, rescanned fresh on every build (small files; the
  // scan's P1019 warnings regenerate in load order each build).
  ccb_arena *xml_arena;
  char **graph_keys;
  char **graph_vals;
  size_t ngraph;
  char **onclick_methods;
  char **onclick_labels;
  size_t nonclick;
  // Staging caches, sorted by path.
  ccb_lsp_flow_entry *flow;
  size_t nflow, capflow;
  // Open editor documents.
  ccb_lsp_doc *docs;
  size_t ndocs, capdocs;
  // Disk watching: the watch context (inotify wakeup) plus this
  // server's own snapshot for path-level diffs.
  ccb_watch_ctx *watch_ctx;
  ccb_watch_snapshot *watch_snap;
  ccb_watch_debounce deb;
  // Extra-file stats (nav/layout/resources), sorted by path.
  ccb_lsp_stat *extra;
  size_t nextra, capextra;
  // Served state.
  an_analysis *project; // owned, NULL before the first good build
  char *tree_json; // malloc'd an_project_json output, or NULL
  char *last_published; // malloc'd tree JSON of the last publish
  int shutdown; // shutdown request received
  int editor_dirty; // an editor update needs an immediate rebuild
  int config_dirty; // ccb.toml changed: reload config at rebuild
  int xml_dirty; // nav/layout changed: invalidate the flow cache
  int resources_dirty; // resources changed: rebuild (re-read in build)
  int real_dirty; // real Kotlin changed: rebuild (re-read in build)
  int first_build; // no build has run yet
};

typedef enum {
  CCB_LSP_IGNORE,
  CCB_LSP_FLOW,
  CCB_LSP_TOML,
  CCB_LSP_XML,
  CCB_LSP_RESOURCES,
  CCB_LSP_REAL
} ccb_lsp_kind;

typedef struct {
  int fd;
  char *buf;
  size_t len;
  size_t cap;
  size_t pos; // consumed offset
  int eof;
} lsp_reader;

ccb_lsp_kind lsp_classify(ccb_lsp_server *s, const char *path);
ccb_lsp_doc *lsp_doc_find(ccb_lsp_server *s, const char *path);
void lsp_doc_set(ccb_lsp_server *s, const char *path,
    const char *text);
void lsp_doc_drop(ccb_lsp_server *s, const char *path);
void lsp_flow_entry_free(ccb_lsp_flow_entry *e);
int lsp_flow_lookup(ccb_lsp_server *s, const char *path,
    size_t *idx_io);
ccb_lsp_flow_entry *lsp_flow_ensure(ccb_lsp_server *s,
    const char *path);
void lsp_flow_drop(ccb_lsp_server *s, size_t idx);
an_screen *lsp_copy_screen(ccb_arena *arena,
    const an_screen *src);
void lsp_diag_replay(ccb_diag_list *dl,
    const ccb_diag_list *src);
void lsp_str_array_add(char ***arr_io, size_t *n_io,
    size_t *cap_io, const char *path);
int lsp_str_cmp(const void *a, const void *b);
int ccb_lsp_rebuild(ccb_lsp_server *s);
const char *ccb_lsp_tree_json(ccb_lsp_server *s);
an_analysis *ccb_lsp_project(ccb_lsp_server *s);
void ccb_lsp_did_open(ccb_lsp_server *s, const char *path,
    const char *text);
void ccb_lsp_did_change(ccb_lsp_server *s, const char *path,
    const char *text);
void ccb_lsp_did_close(ccb_lsp_server *s, const char *path);
int ccb_lsp_scan_disk(ccb_lsp_server *s);
int lsp_reader_more(lsp_reader *r);
int lsp_reader_next(lsp_reader *r, char **body_io);
void lsp_send_result(int out_fd, const ccb_json_value *id,
    const char *result_json);
void lsp_send_error(int out_fd, const ccb_json_value *id,
    long code, const char *message);
void lsp_maybe_publish(ccb_lsp_server *s, int out_fd);
char *lsp_uri_to_path(const char *uri);
void lsp_reroot(ccb_lsp_server *s, const char *dir);
char *lsp_init_root(const ccb_json_value *params);
void lsp_json_diagnostics(ccb_str *out, an_analysis *p);
void lsp_json_incoming(ccb_str *out, an_analysis *p,
    const char *name);

#endif // CCB_ANALYZE_LSP_INTERNAL_H
