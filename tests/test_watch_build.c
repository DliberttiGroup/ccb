// End-to-end test for `ccb watch` (Phase D): spawn the real command
// on a minimal hello project, touch a layout file, and assert the
// rebuild line names only the affected tasks (compile-res ran,
// compile-code and dex skipped); then touch a Kotlin file and assert
// the reverse (compile-code ran, compile-res and link skipped).
// Needs a real SDK toolchain, else prints a skip note and passes.
// Takes the ccb binary as argv[1] (CTest passes $<TARGET_FILE:ccb>).
// All paths derive from the per-process tmpdir.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_str.h"
#include "ccb_proc.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char BASE[256];
#define B(rel) ccb_test_path(BASE, rel)
#define HELLO_PROJ B("hello")

static void write_text(const char *path, const char *text) {
  CHECK(ccb_write_file(path, text, strlen(text)) == CCB_OK);
}

static void mkdir_or_fail(const char *path) {
  CHECK(ccb_mkdir_p(path) == CCB_OK);
}

static char *find_binary(int argc, char **argv) {
  if (argc > 1 && argv[1] != NULL && access(argv[1], X_OK) == 0) {
    return ccb_xstrdup(argv[1]);
  }
  char exe[4096];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (n > 0) {
    exe[n] = '\0';
    char *dir = ccb_dirname(exe);
    char *cand = ccb_path_join(dir, "ccb");
    free(dir);
    if (access(cand, X_OK) == 0) {
      return cand;
    }
    free(cand);
  }
  return NULL;
}

static char *env_or_home(const char *env_name, const char *rel) {
  const char *v = getenv(env_name);
  if (v != NULL && v[0] != '\0') {
    return ccb_xstrdup(v);
  }
  const char *home = getenv("HOME");
  if (home == NULL) {
    return NULL;
  }
  return ccb_path_join(home, rel);
}

static int run_build(char *bin, const char *proj, char **env) {
  char *args[] = { bin, "build", NULL };
  ccb_proc_result r;
  int ok = 0;
  if (ccb_proc_run(args, proj, env, &r) != CCB_OK) {
    return 0;
  }
  ok = r.exit_code == 0;
  if (!ok) {
    fprintf(stderr, "build failed in %s:\n%s%s\n",
      proj, r.out != NULL ? r.out : "",
      r.err != NULL ? r.err : "");
  }
  ccb_proc_result_free(&r);
  return ok;
}

// Minimal Kotlin hello project (same shape as test_cache_outputs.c).
static void write_hello_project(const char *proj, const char *sdk_home,
    const char *bt_ver, const char *kotlin_home) {
  char *kt_dir = ccb_path_join(proj, "src/main/kotlin/com/example/hello");
  mkdir_or_fail(kt_dir);
  free(kt_dir);
  char *values_dir = ccb_path_join(proj, "src/main/res/values");
  mkdir_or_fail(values_dir);
  free(values_dir);
  char *layout_dir = ccb_path_join(proj, "src/main/res/layout");
  mkdir_or_fail(layout_dir);
  free(layout_dir);
  char major[8];
  snprintf(major, sizeof(major), "%.*s", (int)strcspn(bt_ver, "."), bt_ver);
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "ccb_version = 1\n\n[project]\nname = \"hello\"\n"
    "package = \"com.example.hello\"\nversion = \"1.0\"\nversion_code = 1\n"
    "min_sdk = 26\ntarget_sdk = ");
  ccb_str_append(&s, major);
  ccb_str_append(&s, "\ncompile_sdk = ");
  ccb_str_append(&s, major);
  ccb_str_append(&s, "\n\n[paths]\nmanifest = \"src/main/AndroidManifest.xml\"\n"
    "res = \"src/main/res\"\nkotlin = \"src/main/kotlin\"\n\n[sdk]\nhome = \"");
  ccb_str_append(&s, sdk_home);
  ccb_str_append(&s, "\"\nbuild_tools = \"");
  ccb_str_append(&s, bt_ver);
  ccb_str_append(&s, "\"\nkotlin_home = \"");
  ccb_str_append(&s, kotlin_home);
  ccb_str_append(&s, "\"\n");
  char *cfg = ccb_path_join(proj, "ccb.toml");
  write_text(cfg, s.buf);
  free(cfg);
  ccb_str_free(&s);
  char *man = ccb_path_join(proj, "src/main/AndroidManifest.xml");
  write_text(man,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
    "  package=\"com.example.hello\">\n"
    "  <application android:label=\"@string/app_name\">\n"
    "    <activity android:name=\".MainActivity\" android:exported=\"true\">\n"
    "      <intent-filter>\n"
    "        <action android:name=\"android.intent.action.MAIN\" />\n"
    "        <category android:name=\"android.intent.category.LAUNCHER\" />\n"
    "      </intent-filter>\n"
    "    </activity>\n"
    "  </application>\n"
    "</manifest>\n");
  free(man);
  char *strings = ccb_path_join(proj, "src/main/res/values/strings.xml");
  write_text(strings,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<resources><string name=\"app_name\">hello</string></resources>\n");
  free(strings);
  char *layout = ccb_path_join(proj, "src/main/res/layout/activity_main.xml");
  write_text(layout,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"@string/app_name\" />\n"
    "</LinearLayout>\n");
  free(layout);
  char *kt = ccb_path_join(proj, "src/main/kotlin/com/example/hello/MainActivity.kt");
  write_text(kt,
    "package com.example.hello\n"
    "\n"
    "import android.app.Activity\n"
    "import android.os.Bundle\n"
    "\n"
    "class MainActivity : Activity() {\n"
    "  override fun onCreate(savedInstanceState: Bundle?) {\n"
    "    super.onCreate(savedInstanceState)\n"
    "    setContentView(R.layout.activity_main)\n"
    "  }\n"
    "}\n");
  free(kt);
}

// ---------- spawned watch reader ----------

typedef struct {
  int fd;
  char buf[8192];
  size_t len;
} line_reader;

static long long now_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0;
  }
  return (long long)ts.tv_sec * 1000LL +
    (long long)(ts.tv_nsec / 1000000L);
}

// Read one '\n'-terminated line (without the newline) before the
// deadline. Returns 1 on a line, 0 on timeout/EOF, -1 on error.
static int reader_next(line_reader *r, char *out, size_t cap,
    long long deadline) {
  for (;;) {
    char *nl = memchr(r->buf, '\n', r->len);
    size_t linelen = 0;
    long long left = 0;
    struct pollfd pfd;
    int rc = 0;
    ssize_t n = 0;
    if (nl != NULL) {
      size_t off = (size_t)(nl - r->buf);
      linelen = off;
      if (linelen >= cap) {
        linelen = cap - 1;
      }
      memcpy(out, r->buf, linelen);
      out[linelen] = '\0';
      memmove(r->buf, nl + 1, r->len - off - 1);
      r->len -= off + 1;
      return 1;
    }
    left = deadline - now_ms();
    if (left <= 0) {
      return 0;
    }
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd = r->fd;
    pfd.events = POLLIN;
    rc = poll(&pfd, 1, (int)(left > 60000 ? 60000 : left));
    if (rc == 0) {
      continue;
    }
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (r->len >= sizeof(r->buf) - 1) {
      return -1;
    }
    n = read(r->fd, r->buf + r->len, sizeof(r->buf) - r->len - 1);
    if (n <= 0) {
      return 0;
    }
    r->len += (size_t)n;
    r->buf[r->len] = '\0';
  }
}

static pid_t spawn_watch(const char *bin, const char *proj, int *fd_out) {
  int fds[2];
  pid_t pid = -1;
  if (pipe(fds) != 0) {
    return -1;
  }
  pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    return -1;
  }
  if (pid == 0) {
    close(fds[0]);
    if (dup2(fds[1], STDOUT_FILENO) < 0) {
      _exit(127);
    }
    if (dup2(fds[1], STDERR_FILENO) < 0) {
      _exit(127);
    }
    close(fds[1]);
    if (chdir(proj) != 0) {
      _exit(127);
    }
    execl(bin, bin, "watch", (char *)NULL);
    _exit(127);
  }
  close(fds[1]);
  *fd_out = fds[0];
  return pid;
}

// Wait for a line starting with prefix, echoing every line to stderr
// for the CI log. Returns 1 when found (line copied to out).
static int wait_for_line(line_reader *r, const char *prefix, char *out,
    size_t cap, long long deadline) {
  char line[8192];
  for (;;) {
    int rc = reader_next(r, line, sizeof(line), deadline);
    if (rc != 1) {
      return 0;
    }
    fprintf(stderr, "watch: %s\n", line);
    if (strncmp(line, prefix, strlen(prefix)) == 0) {
      snprintf(out, cap, "%s", line);
      return 1;
    }
  }
}

// True when id is one of the comma-separated ids in the rebuild
// line's "ran ..." segment. Exact tokens only: "dex" must not match
// "dexcheck".
static int ran_has(const char *line, const char *id) {
  const char *start = strstr(line, "ran ");
  const char *end = NULL;
  size_t seglen = 0;
  char seg[1024];
  char *save = NULL;
  char *tok = NULL;
  if (start == NULL) {
    return 0;
  }
  start += 4;
  end = strstr(start, "; skipped");
  if (end == NULL) {
    return 0;
  }
  seglen = (size_t)(end - start);
  if (seglen >= sizeof(seg)) {
    return 0;
  }
  memcpy(seg, start, seglen);
  seg[seglen] = '\0';
  tok = strtok_r(seg, ",", &save);
  while (tok != NULL) {
    while (*tok == ' ') {
      tok++;
    }
    if (strcmp(tok, id) == 0) {
      return 1;
    }
    tok = strtok_r(NULL, ",", &save);
  }
  return 0;
}

static void append_text(const char *path, const char *text) {
  FILE *f = fopen(path, "a");
  CHECK(f != NULL);
  if (f == NULL) {
    return;
  }
  CHECK(fputs(text, f) != EOF);
  CHECK(fclose(f) == 0);
}

// SIGTERM the watch child, then wait up to 60 s for a clean exit 0;
// SIGKILL when it does not leave on its own. Returns its exit code,
// or -1.
static int stop_watch(pid_t pid) {
  long long deadline = now_ms() + 60000;
  int status = 0;
  if (kill(pid, SIGTERM) != 0) {
    return -1;
  }
  for (;;) {
    pid_t w = waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
      }
      return -1;
    }
    if (now_ms() >= deadline) {
      break;
    }
    struct timespec nap;
    nap.tv_sec = 0;
    nap.tv_nsec = 100 * 1000 * 1000;
    nanosleep(&nap, NULL);
  }
  kill(pid, SIGKILL);
  if (waitpid(pid, &status, 0) != pid) {
    return -1;
  }
  if (WIFEXITED(status)) {
    return WEXITSTATUS(status);
  }
  return -1;
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof BASE, "watchbuild");
  char *bin = find_binary(argc, argv);
  char *sdk_home = NULL;
  char *java_home = NULL;
  char *kotlin_home = NULL;
  char *bt_ver = NULL;
  char *kotlinc = NULL;
  char *layout = NULL;
  char *kt = NULL;
  char *apk = NULL;
  int fd = -1;
  pid_t pid = -1;
  line_reader rd;
  char line[8192];
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping watch build tests\n");
    ccb_remove_recursive(BASE);
    TEST_MAIN_END();
  }
  sdk_home = env_or_home("ANDROID_HOME", "Android/Sdk");
  if (sdk_home == NULL) {
    sdk_home = env_or_home("ANDROID_HOME", "android-sdk");
  }
  java_home = env_or_home("JAVA_HOME", "jdk17");
  kotlin_home = env_or_home("KOTLIN_HOME", "kotlin-2.4.21/kotlinc");
  bt_ver = sdk_home != NULL ? ccb_test_find_build_tools(sdk_home) : NULL;
  kotlinc = kotlin_home != NULL ?
    ccb_path_join(kotlin_home, "bin/kotlinc") : NULL;
  if (bt_ver == NULL || java_home == NULL || kotlin_home == NULL ||
      kotlinc == NULL || access(kotlinc, X_OK) != 0) {
    fprintf(stderr,
      "note: no runnable SDK toolchain, skipping watch build tests\n");
    free(bin);
    free(sdk_home);
    free(java_home);
    free(kotlin_home);
    free(bt_ver);
    free(kotlinc);
    ccb_remove_recursive(BASE);
    TEST_MAIN_END();
  }
  free(kotlinc);
  kotlinc = NULL;

  // The spawned `ccb watch` inherits this process's environment,
  // not the env array run_build gets: export the toolchain paths
  // here so the watch child's rebuilds resolve java the same way
  // the initial build does.
  setenv("ANDROID_HOME", sdk_home, 1);
  setenv("JAVA_HOME", java_home, 1);
  setenv("KOTLIN_HOME", kotlin_home, 1);

  ccb_str sdk_env, java_env, kot_env;
  ccb_str_init(&sdk_env);
  ccb_str_init(&java_env);
  ccb_str_init(&kot_env);
  ccb_str_append(&sdk_env, "ANDROID_HOME=");
  ccb_str_append(&sdk_env, sdk_home);
  ccb_str_append(&java_env, "JAVA_HOME=");
  ccb_str_append(&java_env, java_home);
  ccb_str_append(&kot_env, "KOTLIN_HOME=");
  ccb_str_append(&kot_env, kotlin_home);
  char *env[] = { sdk_env.buf, java_env.buf, kot_env.buf, NULL };

  ccb_remove_recursive(BASE);
  write_hello_project(HELLO_PROJ, sdk_home, bt_ver, kotlin_home);
  apk = ccb_path_join(HELLO_PROJ, "build/outputs/debug/app.apk");
  CHECK(run_build(bin, HELLO_PROJ, env));
  CHECK(ccb_path_exists(apk));
  free(apk);

  layout = ccb_path_join(HELLO_PROJ,
    "src/main/res/layout/activity_main.xml");
  kt = ccb_path_join(HELLO_PROJ,
    "src/main/kotlin/com/example/hello/MainActivity.kt");
  pid = spawn_watch(bin, HELLO_PROJ, &fd);
  CHECK(pid > 0);
  if (pid <= 0) {
    free(bin);
    free(layout);
    free(kt);
    ccb_remove_recursive(BASE);
    TEST_MAIN_END();
  }
  memset(&rd, 0, sizeof(rd));
  rd.fd = fd;
  // The watch child prints "watching ..." once its baseline
  // snapshot is taken; only then is a save guaranteed to fire.
  CHECK(wait_for_line(&rd, "watching ", line, sizeof(line),
    now_ms() + 30000));
  // Touch the layout: only the resource tasks may run.
  append_text(layout, "<!-- watch -->\n");
  CHECK(wait_for_line(&rd, "rebuild ", line, sizeof(line),
    now_ms() + 300000));
  fprintf(stderr, "layout rebuild: %s\n", line);
  CHECK(ccb_test_contains(line, "rebuild ok:"));
  CHECK(ran_has(line, "compile-res"));
  CHECK(!ran_has(line, "compile-code"));
  CHECK(!ran_has(line, "dex"));
  // Touch the Kotlin file: only the code tasks may run.
  append_text(kt, "// watch\n");
  CHECK(wait_for_line(&rd, "rebuild ", line, sizeof(line),
    now_ms() + 300000));
  fprintf(stderr, "kotlin rebuild: %s\n", line);
  CHECK(ccb_test_contains(line, "rebuild ok:"));
  CHECK(ran_has(line, "compile-code"));
  CHECK(!ran_has(line, "compile-res"));
  CHECK(!ran_has(line, "link"));
  // Ctrl-C equivalent: SIGTERM exits 0.
  CHECK(stop_watch(pid) == 0);
  close(fd);
  free(bin);
  free(sdk_home);
  free(java_home);
  free(kotlin_home);
  free(bt_ver);
  free(layout);
  free(kt);
  ccb_str_free(&sdk_env);
  ccb_str_free(&java_env);
  ccb_str_free(&kot_env);
  CHECK(ccb_remove_recursive(BASE) == CCB_OK);
  TEST_MAIN_END();
}
