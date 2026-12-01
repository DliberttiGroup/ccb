// Tests for the MCP server (ccb mcp).
//
// Unit tests cover the pure helpers: profile shaping from a canned
// build_done object, and build-result extraction from canned JSONL.
// Socket tests drive the real server over a socketpair: scripted
// JSON-RPC sessions for initialize, tools/list, tools/call check
// (diagnostics match the load path exactly), explain (plan, one
// task, affected file, errors), deps (empty, unprefetched), unknown
// tool/method, parse errors, shutdown/exit codes, and EOF without
// shutdown. The build tool's dry-run/explain calls run only when a
// ccb binary is passed (argv[1], CTest passes $<TARGET_FILE:ccb>)
// and the toolchain answers `ccb check` on hello; the VM has no
// java/kotlinc, so it skips there with a note. No threads: the
// child runs ccb_mcp_run and _exits; the parent drives it with
// select() timeouts so a hung child fails the test instead of
// hanging ctest. Profile over the socket needs a real build, so it
// is covered by the unit tests only; see docs/mcp.md.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_config.h"
#include "ccb_diag.h"
#include "ccb_fs.h"
#include "ccb_json.h"
#include "ccb_analyze.h"
#include "ccb_mcp.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

// ---------- path + file helpers ----------

static void test_dir(ccb_str *out) {
  const char *file = __FILE__;
  const char *slash = strrchr(file, '/');
  if (slash != NULL && slash != file) {
    ccb_str_append_n(out, file, (size_t)(slash - file));
  } else {
    ccb_str_append(out, ".");
  }
}

static int write_all(const char *path, const char *data, size_t n) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    return -1;
  }
  if (n > 0 && fwrite(data, 1, n, f) != n) {
    fclose(f);
    return -1;
  }
  return fclose(f) == 0 ? 0 : -1;
}

static char *join2(const char *a, const char *b) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, a);
  if (s.len == 0 || s.buf[s.len - 1] != '/') {
    ccb_str_append(&s, "/");
  }
  ccb_str_append(&s, b);
  return s.buf;
}

static char *find_binary(int argc, char **argv) {
  if (argc > 1 && argv[1] != NULL && access(argv[1], X_OK) == 0) {
    char resolved[4096];
    if (realpath(argv[1], resolved) != NULL) {
      return ccb_xstrdup(resolved);
    }
    return ccb_xstrdup(argv[1]);
  }
  return NULL;
}

// Resolve a project dir: __FILE__-relative first, then the
// repo-relative fallback. Returns a malloc'd path, or NULL.
static char *proj_dir(const char *rel, const char *fallback) {
  ccb_str dir;
  ccb_str path;
  struct stat st;
  ccb_str_init(&dir);
  test_dir(&dir);
  ccb_str_init(&path);
  ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
  ccb_str_append(&path, rel);
  if (stat(path.buf != NULL ? path.buf : "", &st) == 0) {
    char *out = ccb_xstrdup(path.buf);
    ccb_str_free(&path);
    ccb_str_free(&dir);
    return out;
  }
  ccb_str_free(&path);
  ccb_str_free(&dir);
  if (stat(fallback, &st) == 0) {
    return ccb_xstrdup(fallback);
  }
  return NULL;
}

static int copy_tree(const char *src, const char *dst) {
  DIR *d = opendir(src);
  struct dirent *e = NULL;
  if (d == NULL) {
    return -1;
  }
  mkdir(dst, 0777);
  while ((e = readdir(d)) != NULL) {
    char *sp = NULL;
    char *dp = NULL;
    struct stat st;
    int rc = 0;
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
      continue;
    }
    sp = join2(src, e->d_name);
    dp = join2(dst, e->d_name);
    if (stat(sp, &st) != 0) {
      free(sp);
      free(dp);
      closedir(d);
      return -1;
    }
    if (S_ISDIR(st.st_mode)) {
      rc = copy_tree(sp, dp);
    } else {
      char *data = ccb_test_try_read(sp);
      rc = data == NULL ? -1 : write_all(dp, data, strlen(data));
      free(data);
    }
    free(sp);
    free(dp);
    if (rc != 0) {
      closedir(d);
      return -1;
    }
  }
  closedir(d);
  return 0;
}

// Scratch copy of a repo project. Returns the project dir (caller
// frees); the parent scratch dir is left for the OS temp cleanup.
static char *scratch_copy(const char *rel, const char *fallback,
    const char *tag) {
  char scratch[64];
  char *sdir = NULL;
  char *proj = NULL;
  ccb_test_tmpdir(scratch, sizeof scratch, tag);
  sdir = proj_dir(rel, fallback);
  if (sdir == NULL) {
    return NULL;
  }
  proj = join2(scratch, "proj");
  if (copy_tree(sdir, proj) != 0) {
    free(sdir);
    free(proj);
    return NULL;
  }
  free(sdir);
  return proj;
}

static size_t count_occurrences(const char *hay, const char *needle) {
  size_t n = 0;
  const char *p = NULL;
  if (hay == NULL || needle == NULL || needle[0] == '\0') {
    return 0;
  }
  p = hay;
  while ((p = strstr(p, needle)) != NULL) {
    n++;
    p += strlen(needle);
  }
  return n;
}

// ---------- unit tests ----------

static void test_profile_json(void) {
  static const char *done =
    "{\"event\":\"build_done\",\"apk\":\"build/app.apk\",\"steps_run\":2,"
    "\"steps_skipped\":1,\"up_to_date\":false,\"tasks\":["
    "{\"id\":\"config\",\"state\":\"done\",\"duration_ms\":41,\"skipped\":false,\"skip_reason\":null},"
    "{\"id\":\"compile-code\",\"state\":\"done\",\"duration_ms\":5211,\"skipped\":false,\"skip_reason\":null},"
    "{\"id\":\"link\",\"state\":\"done\",\"duration_ms\":-1,\"skipped\":false,\"skip_reason\":null},"
    "{\"id\":\"compile-res\",\"state\":\"done\",\"duration_ms\":12,\"skipped\":true,\"skip_reason\":\"resource inputs unchanged\"}]}";
  char *err = NULL;
  char *profile = ccb_mcp_profile_json(done, &err);
  CHECK(profile != NULL);
  CHECK(err == NULL);
  if (profile != NULL) {
    CHECK(ccb_test_contains(profile, "\"total_ms\":5264"));
    // Slowest first, never-run last, ties by id.
    {
      const char *compile = strstr(profile, "compile-code");
      const char *config = strstr(profile, "\"config\"");
      const char *link = strstr(profile, "\"link\"");
      CHECK(compile != NULL && config != NULL && link != NULL);
      if (compile != NULL && config != NULL && link != NULL) {
        CHECK(compile < config);
        CHECK(config < link);
      }
    }
    CHECK(ccb_test_contains(profile, "\"share\":0.9899"));
    CHECK(ccb_test_contains(profile, "\"share\":0.0078"));
    CHECK(ccb_test_contains(profile,
      "\"id\":\"compile-res\",\"state\":\"done\",\"duration_ms\":12,"
      "\"skipped\":true,\"skip_reason\":\"resource inputs unchanged\""));
    CHECK(ccb_test_contains(profile,
      "\"id\":\"link\",\"state\":\"done\",\"duration_ms\":-1,"
      "\"skipped\":false,\"skip_reason\":null,\"share\":0.0000"));
  }
  free(profile);
  free(err);
  // No tasks array: NULL + error.
  err = NULL;
  profile = ccb_mcp_profile_json("{\"event\":\"build_done\"}", &err);
  CHECK(profile == NULL);
  CHECK(err != NULL);
  free(profile);
  free(err);
  // Empty tasks array: NULL + error.
  err = NULL;
  profile = ccb_mcp_profile_json(
    "{\"event\":\"build_done\",\"tasks\":[]}", &err);
  CHECK(profile == NULL);
  CHECK(err != NULL);
  free(profile);
  free(err);
}

static void test_last_build_result(void) {
  static const char *jsonl =
    "{\"event\":\"task\",\"task\":\"compile-code\",\"status\":\"finished\",\"duration_ms\":5211,\"result\":\"done\"}\n"
    "{\"event\":\"build_done\",\"apk\":\"build/app.apk\",\"steps_run\":2,\"steps_skipped\":8,\"up_to_date\":false,\"tasks\":[]}\n"
    "{\"event\":\"diagnostic\",\"code\":\"CCB-E1001\",\"phase\":\"config\",\"message\":\"x\"}\n";
  char *r = ccb_mcp_last_build_result(jsonl);
  CHECK(r != NULL);
  if (r != NULL) {
    CHECK(ccb_test_contains(r, "\"event\":\"build_done\""));
    CHECK(!ccb_test_contains(r, "diagnostic"));
  }
  free(r);
  // Failure shape: build_summary wins over an earlier build_done.
  r = ccb_mcp_last_build_result(
    "{\"event\":\"build_done\",\"tasks\":[]}\n"
    "{\"event\":\"build_summary\",\"tasks\":[]}\n");
  CHECK(r != NULL);
  if (r != NULL) {
    CHECK(ccb_test_contains(r, "\"event\":\"build_summary\""));
  }
  free(r);
  // No result at all.
  r = ccb_mcp_last_build_result(
    "{\"event\":\"task\",\"task\":\"x\",\"status\":\"started\"}\n");
  CHECK(r == NULL);
  free(r);
  r = ccb_mcp_last_build_result(NULL);
  CHECK(r == NULL);
  free(r);
}

// ---------- socket test harness ----------

typedef struct {
  int fd;
  char buf[65536];
  size_t len;
  int eof;
} sock_reader;

static int write_fd_all(int fd, const char *data, size_t n) {
  size_t off = 0;
  while (off < n) {
    ssize_t w = write(fd, data + off, n - off);
    if (w < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (w == 0) {
      return -1;
    }
    off += (size_t)w;
  }
  return 0;
}

// One framed message (body only, malloc'd, NUL-terminated), or NULL on
// timeout/EOF/oversize. Frames already buffered are returned without
// waiting, so a burst of messages reads back one by one.
static char *sock_next(sock_reader *r, int timeout_ms) {
  for (;;) {
    size_t i = 0;
    size_t hdr_end = 0;
    long n = -1;
    for (i = 0; i + 3 < r->len; i++) {
      if (r->buf[i] == '\r' && r->buf[i + 1] == '\n' &&
          r->buf[i + 2] == '\r' && r->buf[i + 3] == '\n') {
        hdr_end = i + 4;
        break;
      }
    }
    if (hdr_end > 0) {
      char hdr[4096];
      size_t hlen = hdr_end < sizeof(hdr) - 1 ? hdr_end :
        sizeof(hdr) - 1;
      size_t j = 0;
      memcpy(hdr, r->buf, hlen);
      hdr[hlen] = '\0';
      for (j = 0; j + 15 < hlen; j++) {
        if (strncasecmp(hdr + j, "content-length:", 15) == 0) {
          n = strtol(hdr + j + 15, NULL, 10);
          break;
        }
      }
      if (n < 0) {
        memmove(r->buf, r->buf + hdr_end, r->len - hdr_end);
        r->len -= hdr_end;
        continue;
      }
      if (r->len >= hdr_end + (size_t)n) {
        char *body = ccb_xmalloc((size_t)n + 1);
        memcpy(body, r->buf + hdr_end, (size_t)n);
        body[n] = '\0';
        memmove(r->buf, r->buf + hdr_end + (size_t)n,
          r->len - hdr_end - (size_t)n);
        r->len -= hdr_end + (size_t)n;
        return body;
      }
    }
    if (r->eof) {
      return NULL;
    }
    {
      fd_set rfds;
      struct timeval tv;
      int sel = 0;
      FD_ZERO(&rfds);
      FD_SET(r->fd, &rfds);
      tv.tv_sec = timeout_ms / 1000;
      tv.tv_usec = (timeout_ms % 1000) * 1000;
      sel = select(r->fd + 1, &rfds, NULL, NULL, &tv);
      if (sel <= 0) {
        return NULL;
      }
      if (r->len < sizeof(r->buf)) {
        ssize_t rd = read(r->fd, r->buf + r->len,
          sizeof(r->buf) - r->len);
        if (rd < 0) {
          if (errno == EINTR) {
            continue;
          }
          return NULL;
        }
        if (rd == 0) {
          r->eof = 1;
          continue;
        }
        r->len += (size_t)rd;
      } else {
        return NULL;
      }
    }
  }
}

static void send_frame(int fd, const char *json) {
  ccb_str frame;
  ccb_str_init(&frame);
  ccb_str_appendf(&frame, "Content-Length: %zu\r\n\r\n", strlen(json));
  ccb_str_append(&frame, json);
  (void)write_fd_all(fd, frame.buf, frame.len);
  ccb_str_free(&frame);
}

static char *json_msg_id(long id, const char *method,
    const char *params) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "{\"jsonrpc\":\"2.0\",\"id\":%ld,\"method\":%s,",
    id, method);
  ccb_str_append(&s, "\"params\":");
  ccb_str_append(&s, params);
  ccb_str_append(&s, "}");
  return s.buf;
}

static char *json_notif(const char *method, const char *params) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "{\"jsonrpc\":\"2.0\",\"method\":");
  ccb_str_append(&s, method);
  ccb_str_append(&s, ",\"params\":");
  ccb_str_append(&s, params);
  ccb_str_append(&s, "}");
  return s.buf;
}

// Wait for the child and report its exit code, or -1 when it did not
// exit normally. Bounded: after ~5s the child is killed and reaped,
// so a wedged child fails the test instead of hanging ctest.
static int child_exit(pid_t pid) {
  int i = 0;
  int status = 0;
  for (i = 0; i < 50; i++) {
    pid_t w = waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
      }
      return -1;
    }
    if (w < 0) {
      return -1;
    }
    usleep(100000);
  }
  kill(pid, SIGKILL);
  if (waitpid(pid, &status, 0) < 0) {
    return -1;
  }
  if (WIFEXITED(status)) {
    return WEXITSTATUS(status);
  }
  return -1;
}

// Fork a server child on a socketpair. Returns the parent fd, or -1.
// bin is the ccb binary for the build/profile tools (NULL means the
// server default, /proc/self/exe).
static int spawn_server(const char *toml, const char *bin, pid_t *pid_out) {
  int sv[2];
  pid_t pid = 0;
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
    return -1;
  }
  pid = fork();
  if (pid < 0) {
    close(sv[0]);
    close(sv[1]);
    return -1;
  }
  if (pid == 0) {
    char *err = NULL;
    ccb_mcp_server *s = NULL;
    int rc = 0;
    close(sv[0]);
    signal(SIGPIPE, SIG_IGN);
    s = ccb_mcp_open(toml, &err);
    if (s == NULL) {
      _exit(2);
    }
    if (bin != NULL) {
      ccb_mcp_set_ccb_path(s, bin);
    }
    rc = ccb_mcp_run(s, sv[1], sv[1]);
    ccb_mcp_close(s);
    _exit(rc);
  }
  close(sv[1]);
  *pid_out = pid;
  return sv[0];
}

// Call one tool and return the response body (caller frees), or NULL.
static char *call_tool(int fd, sock_reader *r, long id,
    const char *name, const char *args_json) {
  ccb_str params;
  char *m = NULL;
  char *resp = NULL;
  ccb_str_init(&params);
  ccb_str_append(&params, "{\"name\":");
  ccb_json_escape(&params, name);
  ccb_str_append(&params, ",\"arguments\":");
  ccb_str_append(&params, args_json);
  ccb_str_append(&params, "}");
  m = json_msg_id(id, "\"tools/call\"", params.buf);
  ccb_str_free(&params);
  send_frame(fd, m);
  free(m);
  resp = sock_next(r, 5000);
  return resp;
}

static void test_socket_session(const char *bin) {
  char *proj = scratch_copy("/../examples/preview-sample",
    "examples/preview-sample", "mcp-test");
  char *demo = proj_dir("/fixtures/preview/check-demo",
    "tests/fixtures/preview/check-demo");
  char *toml = NULL;
  pid_t pid = 0;
  int fd = -1;
  sock_reader r;
  ccb_str init;
  char *m = NULL;
  signal(SIGPIPE, SIG_IGN);
  CHECK(proj != NULL);
  CHECK(demo != NULL);
  if (proj == NULL || demo == NULL) {
    free(proj);
    free(demo);
    return;
  }
  toml = join2(proj, "ccb.toml");
  fd = spawn_server(toml, bin, &pid);
  CHECK(fd >= 0);
  if (fd < 0) {
    free(toml);
    free(demo);
    free(proj);
    return;
  }
  memset(&r, 0, sizeof(r));
  r.fd = fd;
  // initialize with the project rootUri.
  ccb_str_init(&init);
  ccb_str_append(&init,
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":"
    "{\"rootUri\":\"file://");
  ccb_str_append(&init, proj);
  ccb_str_append(&init, "\"}}");
  send_frame(fd, init.buf);
  ccb_str_free(&init);
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":1"));
    CHECK(ccb_test_contains(m, "\"protocolVersion\":\"2024-11-05\""));
    CHECK(ccb_test_contains(m, "\"name\":\"ccb mcp\""));
  }
  free(m);
  m = NULL;
  // tools/list: all five tools.
  m = json_msg_id(2, "\"tools/list\"", "{}");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":2"));
    CHECK(ccb_test_contains(m, "\"name\":\"build\""));
    CHECK(ccb_test_contains(m, "\"name\":\"check\""));
    CHECK(ccb_test_contains(m, "\"name\":\"explain\""));
    CHECK(ccb_test_contains(m, "\"name\":\"deps\""));
    CHECK(ccb_test_contains(m, "\"name\":\"profile\""));
  }
  free(m);
  m = NULL;
  // check on the sample: clean, applicable, no diagnostics.
  m = call_tool(fd, &r, 3, "check", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":3"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "\\\"ok\\\":true"));
    CHECK(ccb_test_contains(m, "\\\"applicable\\\":true"));
    CHECK(ccb_test_contains(m, "\\\"diagnostics\\\":[]"));
  }
  free(m);
  m = NULL;
  // explain: the whole plan, then one task, then an affected file.
  m = call_tool(fd, &r, 4, "explain", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":4"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "build_plan"));
    CHECK(ccb_test_contains(m, "compile-code"));
  }
  free(m);
  m = NULL;
  m = call_tool(fd, &r, 5, "explain", "{\"task\":\"compile-code\"}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":5"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "compile-code"));
    CHECK(ccb_test_contains(m, "dependents"));
  }
  free(m);
  m = NULL;
  m = call_tool(fd, &r, 6, "explain", "{\"file\":\"dex\"}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":6"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "affected"));
    CHECK(ccb_test_contains(m, "dexcheck"));
  }
  free(m);
  m = NULL;
  // explain errors: unknown task, task + file, bad argument type.
  m = call_tool(fd, &r, 7, "explain", "{\"task\":\"Nope\"}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":7"));
    CHECK(ccb_test_contains(m, "\"code\":-32602"));
  }
  free(m);
  m = NULL;
  m = call_tool(fd, &r, 8, "explain",
    "{\"task\":\"compile-code\",\"file\":\"dex\"}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"code\":-32602"));
  }
  free(m);
  m = NULL;
  m = call_tool(fd, &r, 9, "explain", "{\"task\":3}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"code\":-32602"));
  }
  free(m);
  m = NULL;
  // deps on the sample: no Maven coordinates, empty entries.
  m = call_tool(fd, &r, 10, "deps", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":10"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "\\\"entries\\\":[]"));
  }
  free(m);
  m = NULL;
  // Unknown tool: -32602. Unknown method: -32601.
  m = call_tool(fd, &r, 11, "nope", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":11"));
    CHECK(ccb_test_contains(m, "\"code\":-32602"));
  }
  free(m);
  m = NULL;
  m = json_msg_id(12, "\"ccb/nope\"", "{}");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":12"));
    CHECK(ccb_test_contains(m, "\"code\":-32601"));
  }
  free(m);
  m = NULL;
  // Unparseable JSON body: -32700 with a null id.
  send_frame(fd, "{not json");
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":null"));
    CHECK(ccb_test_contains(m, "\"code\":-32700"));
  }
  free(m);
  m = NULL;
  // shutdown: null result; then a request: -32600; then exit: 0.
  m = json_msg_id(13, "\"shutdown\"", "null");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":13"));
    CHECK(ccb_test_contains(m, "\"result\":null"));
  }
  free(m);
  m = NULL;
  m = json_msg_id(14, "\"tools/list\"", "{}");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":14"));
    CHECK(ccb_test_contains(m, "\"code\":-32600"));
  }
  free(m);
  m = NULL;
  m = json_notif("\"exit\"", "null");
  send_frame(fd, m);
  free(m);
  close(fd);
  CHECK(child_exit(pid) == 0);
  free(toml);
  free(demo);
  free(proj);
}

// Check-tool equivalence: the MCP diagnostics for check-demo are
// exactly the load path's diagnostics — same codes, same count.
static void test_check_equivalence(void) {
  char *demo = proj_dir("/fixtures/preview/check-demo",
    "tests/fixtures/preview/check-demo");
  char *toml = NULL;
  ccb_config *cfg = NULL;
  ccb_diag_list dl;
  an_analysis *lp = NULL;
  ccb_str lj;
  pid_t pid = 0;
  int fd = -1;
  sock_reader r;
  ccb_str init;
  char *m = NULL;
  signal(SIGPIPE, SIG_IGN);
  CHECK(demo != NULL);
  if (demo == NULL) {
    return;
  }
  toml = join2(demo, "ccb.toml");
  ccb_diag_list_init(&dl);
  CHECK(ccb_config_load(toml, NULL, &cfg, &dl) == CCB_OK);
  if (cfg == NULL) {
    ccb_diag_list_free(&dl);
    free(toml);
    free(demo);
    return;
  }
  CHECK(an_project_load(cfg, &dl, &lp) == CCB_OK);
  CHECK(lp != NULL);
  if (lp != NULL) {
    (void)an_project_diagnose(lp);
  }
  ccb_str_init(&lj);
  if (lp != NULL) {
    an_project_json(&lj, lp);
  }
  // The load path's diagnostics for this fixture: one of each
  // P1003/P1004/P1009/P1006/P1016, plus three P1013s (unused string,
  // unused layout, unused drawable), no errors.
  CHECK(lp != NULL && lp->diags.count == 8);
  fd = spawn_server(toml, NULL, &pid);
  CHECK(fd >= 0);
  if (fd < 0 || lj.buf == NULL) {
    if (lp != NULL) {
      an_project_free(lp);
    }
    ccb_str_free(&lj);
    ccb_config_free(cfg);
    ccb_diag_list_free(&dl);
    free(toml);
    free(demo);
    return;
  }
  memset(&r, 0, sizeof(r));
  r.fd = fd;
  ccb_str_init(&init);
  ccb_str_append(&init,
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":"
    "{\"rootUri\":\"file://");
  ccb_str_append(&init, demo);
  ccb_str_append(&init, "\"}}");
  send_frame(fd, init.buf);
  ccb_str_free(&init);
  m = sock_next(&r, 5000);
  free(m);
  m = call_tool(fd, &r, 2, "check", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    static const char *codes[] = { "CCB-P1003", "CCB-P1004",
      "CCB-P1009", "CCB-P1006", "CCB-P1016", "CCB-P1013", NULL };
    size_t k = 0;
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "\\\"ok\\\":true"));
    for (k = 0; codes[k] != NULL; k++) {
      CHECK(ccb_test_contains(m, codes[k]));
      CHECK(ccb_test_contains(lj.buf, codes[k]));
    }
    // Same diagnostic count on both paths.
    CHECK(count_occurrences(m, "\\\"code\\\":") ==
      count_occurrences(lj.buf, "\"code\":"));
  }
  free(m);
  m = NULL;
  m = json_msg_id(3, "\"shutdown\"", "null");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  free(m);
  m = json_notif("\"exit\"", "null");
  send_frame(fd, m);
  free(m);
  close(fd);
  CHECK(child_exit(pid) == 0);
  if (lp != NULL) {
    an_project_free(lp);
  }
  ccb_str_free(&lj);
  ccb_config_free(cfg);
  ccb_diag_list_free(&dl);
  free(toml);
  free(demo);
}

// Deps on an unprefetched coordinate: cache-only resolve fails
// (CCB-E3021) and the tool reports isError.
static void test_deps_unprefetched(void) {
  char scratch[64];
  char *proj = NULL;
  char *toml = NULL;
  char *src_dir = NULL;
  char *src_main = NULL;
  char *manifest = NULL;
  pid_t pid = 0;
  int fd = -1;
  sock_reader r;
  ccb_str init;
  char *m = NULL;
  signal(SIGPIPE, SIG_IGN);
  ccb_test_tmpdir(scratch, sizeof scratch, "mcp-deps");
  proj = join2(scratch, "proj");
  mkdir(proj, 0777);
  src_dir = join2(proj, "src");
  src_main = join2(proj, "src/main");
  mkdir(src_dir, 0777);
  mkdir(src_main, 0777);
  toml = join2(proj, "ccb.toml");
  CHECK(write_all(toml,
    "ccb_version = 1\n\n[project]\nname = \"mavendemo\"\n"
    "package = \"com.example.mavendemo\"\nversion = \"1.0\"\n"
    "version_code = 1\nmin_sdk = 26\ntarget_sdk = 35\n"
    "compile_sdk = 35\n\n[deps]\n"
    "maven = [\"com.example:nosuch:1.0\"]\n\n[paths]\n"
    "manifest = \"src/main/AndroidManifest.xml\"\n",
    strlen("ccb_version = 1\n\n[project]\nname = \"mavendemo\"\n"
    "package = \"com.example.mavendemo\"\nversion = \"1.0\"\n"
    "version_code = 1\nmin_sdk = 26\ntarget_sdk = 35\n"
    "compile_sdk = 35\n\n[deps]\n"
    "maven = [\"com.example:nosuch:1.0\"]\n\n[paths]\n"
    "manifest = \"src/main/AndroidManifest.xml\"\n")) == 0);
  manifest = join2(src_main, "AndroidManifest.xml");
  CHECK(write_all(manifest,
    "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" package=\"com.example.mavendemo\">\n</manifest>\n",
    strlen("<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" package=\"com.example.mavendemo\">\n</manifest>\n")) == 0);
  fd = spawn_server(toml, NULL, &pid);
  CHECK(fd >= 0);
  if (fd < 0) {
    free(manifest);
    free(toml);
    free(src_main);
    free(src_dir);
    free(proj);
    return;
  }
  memset(&r, 0, sizeof(r));
  r.fd = fd;
  ccb_str_init(&init);
  ccb_str_append(&init,
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":"
    "{\"rootUri\":\"file://");
  ccb_str_append(&init, proj);
  ccb_str_append(&init, "\"}}");
  send_frame(fd, init.buf);
  ccb_str_free(&init);
  m = sock_next(&r, 5000);
  free(m);
  m = call_tool(fd, &r, 2, "deps", "{}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":2"));
    CHECK(ccb_test_contains(m, "\"isError\":true"));
    CHECK(ccb_test_contains(m, "CCB-E3021"));
  }
  free(m);
  m = NULL;
  m = json_msg_id(3, "\"shutdown\"", "null");
  send_frame(fd, m);
  free(m);
  m = sock_next(&r, 5000);
  free(m);
  m = json_notif("\"exit\"", "null");
  send_frame(fd, m);
  free(m);
  close(fd);
  CHECK(child_exit(pid) == 0);
  free(manifest);
  free(toml);
  free(src_main);
  free(src_dir);
  free(proj);
}

static void test_socket_eof(void) {
  char *proj = scratch_copy("/../examples/preview-sample",
    "examples/preview-sample", "mcp-eof");
  char *toml = NULL;
  pid_t pid = 0;
  int fd = -1;
  sock_reader r;
  ccb_str init;
  char *m = NULL;
  signal(SIGPIPE, SIG_IGN);
  CHECK(proj != NULL);
  if (proj == NULL) {
    return;
  }
  toml = join2(proj, "ccb.toml");
  fd = spawn_server(toml, NULL, &pid);
  CHECK(fd >= 0);
  if (fd < 0) {
    free(toml);
    free(proj);
    return;
  }
  memset(&r, 0, sizeof(r));
  r.fd = fd;
  ccb_str_init(&init);
  ccb_str_append(&init,
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":"
    "{\"rootUri\":\"file://");
  ccb_str_append(&init, proj);
  ccb_str_append(&init, "\"}}");
  send_frame(fd, init.buf);
  ccb_str_free(&init);
  m = sock_next(&r, 5000);
  free(m);
  close(fd);
  CHECK(child_exit(pid) == 1);
  free(toml);
  free(proj);
}

// Build tool over the socket: dry-run and explain on hello. Gated
// on a ccb binary and a toolchain (`ccb check` on hello exits 3
// without one); both modes run no tools, so they stay fast.
static void test_socket_build(const char *bin) {
  char *hello = NULL;
  char *toml = NULL;
  ccb_proc_result r;
  pid_t pid = 0;
  int fd = -1;
  sock_reader rdr;
  ccb_str init;
  char *m = NULL;
  signal(SIGPIPE, SIG_IGN);
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping MCP build tests\n");
    return;
  }
  hello = scratch_copy("/../examples/hello", "examples/hello",
    "mcp-build");
  CHECK(hello != NULL);
  if (hello == NULL) {
    return;
  }
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { (char *)bin, "check", NULL };
    CHECK(ccb_proc_run(args, hello, NULL, &r) == CCB_OK);
  }
  if (r.exit_code == 3) {
    fprintf(stderr,
      "note: no toolchain, skipping MCP build tests\n");
    ccb_proc_result_free(&r);
    free(hello);
    return;
  }
  CHECK(r.exit_code == 0);
  ccb_proc_result_free(&r);
  toml = join2(hello, "ccb.toml");
  fd = spawn_server(toml, bin, &pid);
  CHECK(fd >= 0);
  if (fd < 0) {
    free(toml);
    free(hello);
    return;
  }
  memset(&rdr, 0, sizeof(rdr));
  rdr.fd = fd;
  ccb_str_init(&init);
  ccb_str_append(&init,
    "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":"
    "{\"rootUri\":\"file://");
  ccb_str_append(&init, hello);
  ccb_str_append(&init, "\"}}");
  send_frame(fd, init.buf);
  ccb_str_free(&init);
  m = sock_next(&rdr, 5000);
  free(m);
  m = NULL;
  // Dry-run: the exact commands, as JSON, no execution.
  m = call_tool(fd, &rdr, 2, "build", "{\"dry_run\":true}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":2"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "\\\"dry_run\\\":true"));
    CHECK(ccb_test_contains(m, "kotlinc"));
  }
  free(m);
  m = NULL;
  // Explain: the build_plan object.
  m = call_tool(fd, &rdr, 3, "build", "{\"explain\":true}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"id\":3"));
    CHECK(ccb_test_contains(m, "\"isError\":false"));
    CHECK(ccb_test_contains(m, "build_plan"));
    CHECK(ccb_test_contains(m, "compile-code"));
  }
  free(m);
  m = NULL;
  // dry_run + explain together: -32602.
  m = call_tool(fd, &rdr, 4, "build",
    "{\"dry_run\":true,\"explain\":true}");
  CHECK(m != NULL);
  if (m != NULL) {
    CHECK(ccb_test_contains(m, "\"code\":-32602"));
  }
  free(m);
  m = NULL;
  m = json_msg_id(5, "\"shutdown\"", "null");
  send_frame(fd, m);
  free(m);
  m = sock_next(&rdr, 5000);
  free(m);
  m = json_notif("\"exit\"", "null");
  send_frame(fd, m);
  free(m);
  close(fd);
  CHECK(child_exit(pid) == 0);
  free(toml);
  free(hello);
}

int main(int argc, char **argv) {
  char *bin = find_binary(argc, argv);
  test_profile_json();
  test_last_build_result();
  test_socket_session(bin);
  test_check_equivalence();
  test_deps_unprefetched();
  test_socket_eof();
  test_socket_build(bin);
  free(bin);
  TEST_MAIN_END();
}
