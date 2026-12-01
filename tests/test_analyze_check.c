// Tests for Phase B (`ccb check` warnings): real-layout geometry
// (CCB-P1003/P1004/P1009) wired to layout XML boxes, the unused
// string check (CCB-P1013), and the checked-in demo fixture
// (tests/fixtures/preview/check-demo/) with one warning of each
// kind. Scratch projects are real-only (Activity + layout XML) or
// flow + real, as the case needs. All paths derive from __FILE__;
// scratch tests never depend on the working directory.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
#include "ccb_str.h"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_dir(ccb_str *out) {
  const char *file = __FILE__;
  const char *slash = strrchr(file, '/');
  if (slash != NULL && slash != file) {
    ccb_str_append_n(out, file, (size_t)(slash - file));
  } else {
    ccb_str_append(out, ".");
  }
}

static int write_all(const char *path, const char *data) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    return -1;
  }
  if (fwrite(data, 1, strlen(data), f) != strlen(data)) {
    fclose(f);
    return -1;
  }
  return fclose(f) == 0 ? 0 : -1;
}

static char *join2(const char *a, const char *b) {
  ccb_str s;
  char *out = NULL;
  ccb_str_init(&s);
  ccb_str_append(&s, a);
  ccb_str_append(&s, "/");
  ccb_str_append(&s, b);
  out = ccb_xstrdup(s.buf);
  ccb_str_free(&s);
  return out;
}

static void mkdir_one(const char *path) {
  (void)mkdir(path, 0777);
}

// mkdir -p for a path (no trailing slash).
static void mkdir_p(const char *path) {
  char buf[4096];
  size_t i = 0;
  size_t n = strlen(path);
  if (n >= sizeof(buf)) {
    return;
  }
  memcpy(buf, path, n + 1);
  for (i = 1; i < n; i++) {
    if (buf[i] == '/') {
      buf[i] = '\0';
      mkdir_one(buf);
      buf[i] = '/';
    }
  }
  mkdir_one(buf);
}

// Write content to dir/rel, creating parent dirs. Returns 0 on
// success. Used for extra res files (layouts, drawables) that
// make_scratch does not write.
static int add_file(const char *dir, const char *rel,
    const char *content) {
  char *path = join2(dir, rel);
  char *slash = strrchr(path, '/');
  int rc = 0;
  if (slash != NULL) {
    *slash = '\0';
    mkdir_p(path);
    *slash = '/';
  }
  rc = write_all(path, content);
  free(path);
  return rc;
}

static an_analysis *load_project(const char *toml_path) {
  ccb_diag_list diags;
  ccb_config *cfg = NULL;
  an_analysis *p = NULL;
  ccb_diag_list_init(&diags);
  if (ccb_config_load(toml_path, NULL, &cfg, &diags) != CCB_OK) {
    size_t i = 0;
    fprintf(stderr, "config load failed for %s:\n", toml_path);
    for (i = 0; i < diags.count; i++) {
      fprintf(stderr, "  %s: %s\n", diags.items[i].code,
        diags.items[i].message);
    }
    ccb_diag_list_free(&diags);
    return NULL;
  }
  ccb_diag_list_free(&diags);
  if (an_project_load(cfg, NULL, &p) != CCB_OK) {
    ccb_config_free(cfg);
    return NULL;
  }
  ccb_config_free(cfg);
  return p;
}

static int diag_count(an_analysis *p, const char *code) {
  size_t i = 0;
  int n = 0;
  for (i = 0; i < p->diags.count; i++) {
    if (strcmp(p->diags.items[i].code, code) == 0) {
      n++;
    }
  }
  return n;
}

static int diag_message_contains(an_analysis *p, const char *code,
    const char *needle) {
  size_t i = 0;
  for (i = 0; i < p->diags.count; i++) {
    if (strcmp(p->diags.items[i].code, code) == 0 &&
        p->diags.items[i].message != NULL &&
        strstr(p->diags.items[i].message, needle) != NULL) {
      return 1;
    }
  }
  return 0;
}

// Build a scratch project: flow, Kotlin, layout, and strings are
// each optional (NULL means the file is not written). The manifest
// always names MainActivity as the launcher; app_label (NULL for
// none) is the android:label string on <application>.
// Returns the malloc'd project dir, or NULL.
static char *make_scratch(const char *flow, const char *kt,
    const char *layout, const char *strings_xml,
    const char *app_label) {
  char buf[64];
  ccb_test_tmpdir(buf, sizeof buf, "check");
  char *dir = ccb_xstrdup(buf);
  char *sub = NULL;
  char *path = NULL;
  ccb_str toml;
  ccb_str man;
  sub = join2(dir, "src");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/kotlin");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/kotlin/com");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/kotlin/com/example");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/kotlin/com/example/app");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/res");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/res/layout");
  mkdir_one(sub);
  free(sub);
  sub = join2(dir, "src/main/res/values");
  mkdir_one(sub);
  free(sub);
  if (flow != NULL) {
    sub = join2(dir, "flow");
    mkdir_one(sub);
    free(sub);
  }
  ccb_str_init(&man);
  ccb_str_append(&man,
    "<manifest xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  package=\"com.example.app\">\n"
    "  <application");
  if (app_label != NULL) {
    ccb_str_append(&man, " android:label=\"@string/");
    ccb_str_append(&man, app_label);
    ccb_str_append(&man, "\"");
  }
  ccb_str_append(&man,
    ">\n"
    "    <activity android:name=\".MainActivity\">\n"
    "      <intent-filter>\n"
    "        <action android:name=\"android.intent.action.MAIN\" />\n"
    "        <category android:name="
    "\"android.intent.category.LAUNCHER\" />\n"
    "      </intent-filter>\n"
    "    </activity>\n"
    "  </application>\n"
    "</manifest>\n");
  path = join2(dir, "src/main/AndroidManifest.xml");
  if (write_all(path, man.buf) != 0) {
    free(path);
    ccb_str_free(&man);
    return dir;
  }
  free(path);
  ccb_str_free(&man);
  ccb_str_init(&toml);
  ccb_str_append(&toml,
    "ccb_version = 1\n"
    "[project]\n"
    "name = \"scratch\"\n"
    "package = \"com.example.app\"\n"
    "version = \"1.0\"\n"
    "version_code = 1\n"
    "min_sdk = 26\n"
    "target_sdk = 35\n"
    "compile_sdk = 35\n"
    "[paths]\n"
    "manifest = \"src/main/AndroidManifest.xml\"\n"
    "res = \"src/main/res\"\n"
    "kotlin = \"src/main/kotlin\"\n");
  path = join2(dir, "ccb.toml");
  if (write_all(path, toml.buf) != 0) {
    free(path);
    ccb_str_free(&toml);
    return dir;
  }
  free(path);
  ccb_str_free(&toml);
  if (flow != NULL) {
    path = join2(dir, "flow/Home.kt");
    if (write_all(path, flow) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  if (kt != NULL) {
    path = join2(dir,
      "src/main/kotlin/com/example/app/MainActivity.kt");
    if (write_all(path, kt) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  if (layout != NULL) {
    path = join2(dir, "src/main/res/layout/activity_main.xml");
    if (write_all(path, layout) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  if (strings_xml != NULL) {
    path = join2(dir, "src/main/res/values/strings.xml");
    if (write_all(path, strings_xml) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  return dir;
}

static const char *KT_MAIN =
  "package com.example.app\n"
  "\n"
  "import android.app.Activity\n"
  "import android.os.Bundle\n"
  "\n"
  "class MainActivity : Activity() {\n"
  "  override fun onCreate(savedInstanceState: Bundle?) {\n"
  "    super.onCreate(savedInstanceState)\n"
  "    setContentView(R.layout.activity_main)\n"
  "  }\n"
  "}\n";

static const char *KT_MAIN_CODE_REF =
  "package com.example.app\n"
  "\n"
  "import android.app.Activity\n"
  "import android.os.Bundle\n"
  "\n"
  "class MainActivity : Activity() {\n"
  "  override fun onCreate(savedInstanceState: Bundle?) {\n"
  "    super.onCreate(savedInstanceState)\n"
  "    setContentView(R.layout.activity_main)\n"
  "    val s = getString(R.string.used_code)\n"
  "  }\n"
  "}\n";

// Load a scratch project from its dir and assert the diag counts
// for the three layout codes; returns the analysis (freed by the
// caller) or NULL.
static an_analysis *load_scratch(const char *dir, long *errors_io) {
  char *toml = join2(dir, "ccb.toml");
  an_analysis *p = load_project(toml);
  free(toml);
  if (p != NULL && errors_io != NULL) {
    *errors_io = an_project_diagnose(p);
  }
  return p;
}

static void test_geometry_overlap(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<FrameLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\">\n"
    "  <TextView android:layout_width=\"100dp\"\n"
    "    android:layout_height=\"20dp\"\n"
    "    android:text=\"aaa\" />\n"
    "  <TextView android:layout_width=\"100dp\"\n"
    "    android:layout_height=\"20dp\"\n"
    "    android:text=\"bbb\" />\n"
    "</FrameLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // Both children start at the FrameLayout origin: one pair.
    CHECK(diag_count(p, "CCB-P1003") == 1);
    CHECK(diag_count(p, "CCB-P1004") == 0);
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_geometry_offscreen(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"500dp\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"wide\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // 500dp wide in a 390dp viewport: past the right edge.
    CHECK(diag_count(p, "CCB-P1003") == 0);
    CHECK(diag_count(p, "CCB-P1004") == 1);
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_geometry_clip(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"3dp\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"hello\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // "hello" is 5 cells wide in a 3dp box.
    CHECK(diag_count(p, "CCB-P1003") == 0);
    CHECK(diag_count(p, "CCB-P1004") == 0);
    CHECK(diag_count(p, "CCB-P1009") == 1);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_geometry_margin(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:layout_marginTop=\"900dp\"\n"
    "    android:text=\"low\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // A 900dp top margin pushes the box past the 844dp viewport.
    CHECK(diag_count(p, "CCB-P1003") == 0);
    CHECK(diag_count(p, "CCB-P1004") == 1);
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_geometry_clean(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"Title\" />\n"
    "  <Button android:layout_width=\"match_parent\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"Go\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    CHECK(diag_count(p, "CCB-P1003") == 0);
    CHECK(diag_count(p, "CCB-P1004") == 0);
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(errors == 0);
    CHECK(p->diags.count == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_geometry_unresolved_size(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"0dp\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"a very long label\" />\n"
    "  <TextView android:layout_width=\"@dimen/foo\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"another very long label\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // 0dp and resource dimensions carry no geometry: zero-sized
    // boxes are skipped, never warned on.
    CHECK(diag_count(p, "CCB-P1003") == 0);
    CHECK(diag_count(p, "CCB-P1004") == 0);
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

// A wrap_content label that is an @string reference sizes from the
// resolved text, not the reference: "@string/hi" is 10 cells, the
// resolved "Hello from CCB!" is 15. Before the fix the box sized
// 10 and the resolved label clipped (false P1009).
static void test_geometry_label_resolved(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"@string/hi\" />\n"
    "</LinearLayout>\n",
    "<resources>\n"
    "  <string name=\"hi\">Hello from CCB!</string>\n"
    "</resources>\n",
    NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(diag_count(p, "CCB-P1013") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

// The same resolved text in a 5dp box genuinely clips: P1009
// still fires on resolved text.
static void test_geometry_label_resolved_clips(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"5dp\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"@string/hi\" />\n"
    "</LinearLayout>\n",
    "<resources>\n"
    "  <string name=\"hi\">Hello from CCB!</string>\n"
    "</resources>\n",
    NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    CHECK(diag_count(p, "CCB-P1009") == 1);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

// An unresolvable @string reference keeps the raw text and never
// warns spuriously: the raw "@string/missing" is 15 cells, the
// wrap_content box sizes 15. The unresolved reference still warns
// P1016, exactly once.
static void test_geometry_label_unresolved(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"@string/missing\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    CHECK(diag_count(p, "CCB-P1009") == 0);
    CHECK(diag_count(p, "CCB-P1016") == 1);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_unused_strings(void) {
  char *dir = make_scratch(
    "fun Home() { Column { Text(\"@string/used_label\") } }\n",
    KT_MAIN_CODE_REF,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"plain\" />\n"
    "</LinearLayout>\n",
    "<resources>\n"
    "  <string name=\"used_label\">Label</string>\n"
    "  <string name=\"used_code\">Code</string>\n"
    "  <string name=\"used_manifest\">Manifest</string>\n"
    "  <string name=\"unused_one\">Unused</string>\n"
    "</resources>\n",
    "used_manifest");
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // Only the string no label, code, or manifest references warns.
    CHECK(diag_count(p, "CCB-P1013") == 1);
    CHECK(diag_message_contains(p, "CCB-P1013", "unused_one"));
    CHECK(diag_count(p, "CCB-P1016") == 0);
    CHECK(errors == 0);
    CHECK(p->diags.count == 1);
    an_project_free(p);
  }
  free(dir);
}

static void test_unused_cap(void) {
  char *dir = make_scratch(
    "fun Home() { Column { Text(\"plain\") } }\n",
    NULL, NULL,
    "<resources>\n"
    "  <string name=\"u01\">1</string>\n"
    "  <string name=\"u02\">2</string>\n"
    "  <string name=\"u03\">3</string>\n"
    "  <string name=\"u04\">4</string>\n"
    "  <string name=\"u05\">5</string>\n"
    "  <string name=\"u06\">6</string>\n"
    "  <string name=\"u07\">7</string>\n"
    "  <string name=\"u08\">8</string>\n"
    "  <string name=\"u09\">9</string>\n"
    "  <string name=\"u10\">10</string>\n"
    "  <string name=\"u11\">11</string>\n"
    "  <string name=\"u12\">12</string>\n"
    "</resources>\n",
    NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // Twelve unused strings: capped at 10 diagnostics.
    CHECK(diag_count(p, "CCB-P1013") == 10);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static char *fixture_toml_path(void) {
  ccb_str dir;
  ccb_str path;
  FILE *f = NULL;
  ccb_str_init(&dir);
  test_dir(&dir);
  ccb_str_init(&path);
  ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
  ccb_str_append(&path, "/fixtures/preview/check-demo/ccb.toml");
  f = fopen(path.buf != NULL ? path.buf : "", "rb");
  if (f != NULL) {
    fclose(f);
    {
      char *out = ccb_xstrdup(path.buf);
      ccb_str_free(&path);
      ccb_str_free(&dir);
      return out;
    }
  }
  ccb_str_free(&path);
  ccb_str_free(&dir);
  return ccb_xstrdup("tests/fixtures/preview/check-demo/ccb.toml");
}

static void test_unused_layouts(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"Title\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  CHECK(add_file(dir, "src/main/res/layout/activity_extra.xml",
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"Extra\" />\n"
    "</LinearLayout>\n") == 0);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // activity_main is the content view (R.layout use); only the
    // layout no Activity sets warns.
    CHECK(diag_count(p, "CCB-P1013") == 1);
    CHECK(diag_message_contains(p, "CCB-P1013",
      "unused layout resource 'activity_extra'"));
    CHECK(diag_count(p, "CCB-P1016") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_unused_drawables(void) {
  char *dir = make_scratch(NULL, KT_MAIN,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <ImageView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:src=\"@drawable/ic_logo\" />\n"
    "  <TextView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:text=\"Title\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  CHECK(add_file(dir, "src/main/res/drawable/ic_logo.xml",
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<shape xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:shape=\"rectangle\" />\n") == 0);
  CHECK(add_file(dir, "src/main/res/drawable/ic_stale.xml",
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<shape xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:shape=\"oval\" />\n") == 0);
  // Content is never read: only the file name defines a drawable.
  // The ".9.png" suffix strips in full, so the name is ic_nine.
  CHECK(add_file(dir, "src/main/res/drawable/ic_nine.9.png",
    "fake") == 0);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // ic_logo is referenced from the layout; the other two warn.
    CHECK(diag_count(p, "CCB-P1013") == 2);
    CHECK(diag_message_contains(p, "CCB-P1013",
      "unused drawable resource 'ic_stale'"));
    CHECK(diag_message_contains(p, "CCB-P1013",
      "unused drawable resource 'ic_nine'"));
    CHECK(diag_count(p, "CCB-P1016") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static const char *KT_MISSING_REFS =
  "package com.example.app\n"
  "\n"
  "import android.app.Activity\n"
  "import android.os.Bundle\n"
  "\n"
  "class MainActivity : Activity() {\n"
  "  override fun onCreate(savedInstanceState: Bundle?) {\n"
  "    super.onCreate(savedInstanceState)\n"
  "    setContentView(R.layout.activity_main)\n"
  "    val d = R.drawable.missing_icon\n"
  "  }\n"
  "}\n";

static void test_unresolved_layout_drawable(void) {
  char *dir = make_scratch(NULL, KT_MISSING_REFS,
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<LinearLayout xmlns:android="
    "\"http://schemas.android.com/apk/res/android\"\n"
    "  android:layout_width=\"match_parent\"\n"
    "  android:layout_height=\"match_parent\"\n"
    "  android:orientation=\"vertical\">\n"
    "  <ImageView android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\"\n"
    "    android:src=\"@drawable/missing_icon\" />\n"
    "  <include layout=\"@layout/missing_panel\"\n"
    "    android:layout_width=\"wrap_content\"\n"
    "    android:layout_height=\"wrap_content\" />\n"
    "</LinearLayout>\n",
    NULL, NULL);
  long errors = -1;
  an_analysis *p = NULL;
  CHECK(dir != NULL);
  p = load_scratch(dir, &errors);
  CHECK(p != NULL);
  if (p != NULL) {
    // One unresolved @layout (from the include) and one
    // unresolved @drawable (from Kotlin and the layout; deduped).
    // activity_main itself resolves, so it never warns.
    CHECK(diag_count(p, "CCB-P1016") == 2);
    CHECK(diag_message_contains(p, "CCB-P1016",
      "@layout/missing_panel"));
    CHECK(diag_message_contains(p, "CCB-P1016",
      "@drawable/missing_icon"));
    CHECK(diag_count(p, "CCB-P1013") == 0);
    CHECK(errors == 0);
    an_project_free(p);
  }
  free(dir);
}

static void test_check_demo_fixture(void) {
  char *toml = fixture_toml_path();
  an_analysis *p = load_project(toml);
  long errors = -1;
  CHECK(p != NULL);
  if (p != NULL) {
    errors = an_project_diagnose(p);
    // One warning of each kind, no errors, nothing else. P1013
    // fires three times: the stale string, layout, and drawable.
    CHECK(diag_count(p, "CCB-P1003") == 1);
    CHECK(diag_count(p, "CCB-P1004") == 1);
    CHECK(diag_count(p, "CCB-P1009") == 1);
    CHECK(diag_count(p, "CCB-P1006") == 1);
    CHECK(diag_count(p, "CCB-P1016") == 1);
    CHECK(diag_count(p, "CCB-P1013") == 3);
    CHECK(diag_message_contains(p, "CCB-P1006", "Orphan"));
    CHECK(diag_message_contains(p, "CCB-P1013", "stale"));
    CHECK(diag_message_contains(p, "CCB-P1013", "activity_stale"));
    CHECK(diag_message_contains(p, "CCB-P1013", "ic_stale"));
    CHECK(diag_message_contains(p, "CCB-P1016", "@string/missing"));
    CHECK(errors == 0);
    CHECK(p->diags.count == 8);
    an_project_free(p);
  }
  free(toml);
}

int main(void) {
  test_geometry_overlap();
  test_geometry_offscreen();
  test_geometry_clip();
  test_geometry_margin();
  test_geometry_clean();
  test_geometry_unresolved_size();
  test_geometry_label_resolved();
  test_geometry_label_resolved_clips();
  test_geometry_label_unresolved();
  test_unused_strings();
  test_unused_cap();
  test_unused_layouts();
  test_unused_drawables();
  test_unresolved_layout_drawable();
  test_check_demo_fixture();
  TEST_MAIN_END();
}
