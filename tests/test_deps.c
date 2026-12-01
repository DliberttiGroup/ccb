// Tests for `ccb deps` (ccb_deps): tree, conflicts, heaviest, --why.
// Fixture repo under <tmpdir>/repo (file://), cache under <tmpdir>/cache.
// No network, no SDK: the CLI test runs the built binary (argv[1]) on a
// fixture project with CCB_MAVEN_CACHE/CCB_MAVEN_REPOS set.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_config.h"
#include "ccb_deps.h"
#include "ccb_diag.h"
#include "ccb_fs.h"
#include "ccb_maven.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <stdlib.h>
#include <unistd.h>

static char BASE[256];
#define B(rel) ccb_test_path(BASE, rel)
#define REPO B("repo")
#define CACHE B("cache")

static void write_text(const char *path, const char *text) {
  CHECK(ccb_write_file(path, text, strlen(text)) == CCB_OK);
}

static void mkdir_or_fail(const char *path) {
  CHECK(ccb_mkdir_p(path) == CCB_OK);
}

static char *repo_leaf_path(const char *group, const char *artifact,
    const char *version, const char *leaf) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, REPO);
  ccb_str_append_c(&s, '/');
  for (const char *p = group; *p != '\0'; p++) {
    ccb_str_append_c(&s, *p == '.' ? '/' : *p);
  }
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, artifact);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, version);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, leaf);
  return ccb_str_steal(&s);
}

static void put_artifact(const char *group, const char *artifact,
    const char *version, const char *ext, const char *pom) {
  ccb_str leaf;
  char *art_path = NULL;
  char *pom_path = NULL;
  char *dir = NULL;
  ccb_str_init(&leaf);
  ccb_str_append(&leaf, artifact);
  ccb_str_append_c(&leaf, '-');
  ccb_str_append(&leaf, version);
  ccb_str_append_c(&leaf, '.');
  ccb_str_append(&leaf, ext);
  art_path = repo_leaf_path(group, artifact, version, leaf.buf);
  ccb_str_free(&leaf);
  ccb_str_init(&leaf);
  ccb_str_append(&leaf, artifact);
  ccb_str_append_c(&leaf, '-');
  ccb_str_append(&leaf, version);
  ccb_str_append(&leaf, ".pom");
  pom_path = repo_leaf_path(group, artifact, version, leaf.buf);
  ccb_str_free(&leaf);
  dir = ccb_dirname(art_path);
  CHECK(ccb_mkdir_p(dir) == CCB_OK);
  free(dir);
  write_text(pom_path, pom);
  if (strcmp(ext, "pom") == 0) {
    free(art_path);
    free(pom_path);
    return;
  }
  write_text(art_path, "fake-artifact-bytes");
  free(art_path);
  free(pom_path);
}

static void dep_xml(ccb_str *s, const char *group, const char *artifact,
    const char *version) {
  ccb_str_append(s, "<dependency><groupId>");
  ccb_str_append(s, group);
  ccb_str_append(s, "</groupId><artifactId>");
  ccb_str_append(s, artifact);
  ccb_str_append(s, "</artifactId>");
  if (version != NULL) {
    ccb_str_append(s, "<version>");
    ccb_str_append(s, version);
    ccb_str_append(s, "</version>");
  }
  ccb_str_append(s, "</dependency>");
}

static void dep_xml_excl(ccb_str *s, const char *group,
    const char *artifact, const char *version, const char *excl_group,
    const char *excl_artifact) {
  ccb_str_append(s, "<dependency><groupId>");
  ccb_str_append(s, group);
  ccb_str_append(s, "</groupId><artifactId>");
  ccb_str_append(s, artifact);
  ccb_str_append(s, "</artifactId>");
  if (version != NULL) {
    ccb_str_append(s, "<version>");
    ccb_str_append(s, version);
    ccb_str_append(s, "</version>");
  }
  ccb_str_append(s, "<exclusions><exclusion><groupId>");
  ccb_str_append(s, excl_group);
  ccb_str_append(s, "</groupId><artifactId>");
  ccb_str_append(s, excl_artifact);
  ccb_str_append(s, "</artifactId></exclusion></exclusions>");
  ccb_str_append(s, "</dependency>");
}

static void pom_simple(const char *group, const char *artifact,
    const char *version, const char *ext, const char *deps_xml) {
  ccb_str pom;
  ccb_str_init(&pom);
  ccb_str_append(&pom, "<project><modelVersion>4.0.0</modelVersion>");
  ccb_str_append(&pom, "<groupId>");
  ccb_str_append(&pom, group);
  ccb_str_append(&pom, "</groupId><artifactId>");
  ccb_str_append(&pom, artifact);
  ccb_str_append(&pom, "</artifactId><version>");
  ccb_str_append(&pom, version);
  ccb_str_append(&pom, "</version><packaging>");
  ccb_str_append(&pom, ext);
  ccb_str_append(&pom, "</packaging>");
  if (deps_xml != NULL) {
    ccb_str_append(&pom, "<dependencies>");
    ccb_str_append(&pom, deps_xml);
    ccb_str_append(&pom, "</dependencies>");
  }
  ccb_str_append(&pom, "</project>");
  put_artifact(group, artifact, version, ext, pom.buf);
  ccb_str_free(&pom);
}

static void put_metadata(const char *group, const char *artifact,
    const char *versions_xml, const char *latest, const char *release) {
  ccb_str s;
  char *path = NULL;
  char *dir = NULL;
  ccb_str m;
  ccb_str_init(&s);
  ccb_str_append(&s, REPO);
  ccb_str_append_c(&s, '/');
  for (const char *p = group; *p != '\0'; p++) {
    ccb_str_append_c(&s, *p == '.' ? '/' : *p);
  }
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, artifact);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, "maven-metadata.xml");
  path = ccb_str_steal(&s);
  dir = ccb_dirname(path);
  CHECK(ccb_mkdir_p(dir) == CCB_OK);
  free(dir);
  ccb_str_init(&m);
  ccb_str_append(&m, "<metadata><groupId>");
  ccb_str_append(&m, group);
  ccb_str_append(&m, "</groupId><artifactId>");
  ccb_str_append(&m, artifact);
  ccb_str_append(&m, "</artifactId><versioning>");
  if (latest != NULL) {
    ccb_str_append(&m, "<latest>");
    ccb_str_append(&m, latest);
    ccb_str_append(&m, "</latest>");
  }
  if (release != NULL) {
    ccb_str_append(&m, "<release>");
    ccb_str_append(&m, release);
    ccb_str_append(&m, "</release>");
  }
  ccb_str_append(&m, "<versions>");
  ccb_str_append(&m, versions_xml);
  ccb_str_append(&m, "</versions></versioning></metadata>");
  write_text(path, m.buf);
  ccb_str_free(&m);
  free(path);
}

// Build a manual config carrying exactly the given coordinates.
static ccb_config *manual_cfg(const char **coords, size_t count) {
  ccb_config *c = ccb_xcalloc(1, sizeof(*c));
  c->maven = ccb_xmalloc((count == 0 ? 1 : count) * sizeof(*c->maven));
  for (size_t i = 0; i < count; i++) {
    c->maven[i] = ccb_xstrdup(coords[i]);
  }
  c->maven_count = count;
  return c;
}

// Prefetch coords into the cache (resolve with prefetch on).
static void prefetch(const char **coords, size_t count) {
  ccb_config *c = manual_cfg(coords, count);
  ccb_maven_result out;
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  CHECK(ccb_maven_resolve(c, 1, 0, 0, &out, &diags) == CCB_OK);
  ccb_maven_result_free(&out);
  ccb_diag_list_free(&diags);
  ccb_config_free(c);
}

// Run ccb_deps_run on cfg, return the captured stdout (malloc'd).
static char *run_deps_text(ccb_config *cfg, const char *why,
    ccb_status *rc_out) {
  const char *path = B("out.txt");
  FILE *f = fopen(path, "w");
  ccb_diag_list diags;
  ccb_status rc = CCB_OK;
  CHECK(f != NULL);
  if (f == NULL) {
    return NULL;
  }
  ccb_diag_list_init(&diags);
  rc = ccb_deps_run(cfg, why, f, &diags);
  fclose(f);
  ccb_diag_list_free(&diags);
  if (rc_out != NULL) {
    *rc_out = rc;
  }
  return ccb_test_try_read(path);
}

static void build_repo(void) {
  {
    ccb_str deps;
    ccb_str_init(&deps);
    dep_xml(&deps, "com.example", "base", "1.0");
    dep_xml(&deps, "com.example", "extra", "1.0");
    pom_simple("com.example", "lib", "1.0", "aar", deps.buf);
    ccb_str_free(&deps);
  }
  // base: deep version from a property (2.0 loses to direct 1.0).
  put_artifact("com.example", "base", "1.0", "jar",
    "<project><modelVersion>4.0.0</modelVersion>"
    "<groupId>com.example</groupId><artifactId>base</artifactId>"
    "<version>1.0</version><packaging>jar</packaging>"
    "<properties><deep.version>2.0</deep.version></properties>"
    "<dependencies><dependency><groupId>com.example</groupId>"
    "<artifactId>deep</artifactId><version>${deep.version}</version>"
    "</dependency><dependency><groupId>com.example</groupId>"
    "<artifactId>util</artifactId><version>1.0</version>"
    "</dependency><dependency><groupId>com.example</groupId>"
    "<artifactId>w</artifactId><version>2.0</version>"
    "</dependency></dependencies></project>");
  // extra: version-less dep, version from dependencyManagement.
  put_artifact("com.example", "extra", "1.0", "jar",
    "<project><modelVersion>4.0.0</modelVersion>"
    "<groupId>com.example</groupId><artifactId>extra</artifactId>"
    "<version>1.0</version><packaging>jar</packaging>"
    "<dependencyManagement><dependencies><dependency>"
    "<groupId>com.example</groupId><artifactId>util</artifactId>"
    "<version>1.0</version></dependency></dependencies>"
    "</dependencyManagement>"
    "<dependencies><dependency><groupId>com.example</groupId>"
    "<artifactId>util</artifactId></dependency></dependencies></project>");
  // kid: own version 1.0, parent 9.9 declares standalone:1.0.
  put_artifact("com.example", "kid", "1.0", "jar",
    "<project><modelVersion>4.0.0</modelVersion>"
    "<parent><groupId>com.example</groupId><artifactId>parent</artifactId>"
    "<version>9.9</version></parent>"
    "<groupId>com.example</groupId><artifactId>kid</artifactId>"
    "<version>1.0</version><packaging>jar</packaging></project>");
  put_artifact("com.example", "parent", "9.9", "pom",
    "<project><modelVersion>4.0.0</modelVersion>"
    "<groupId>com.example</groupId><artifactId>parent</artifactId>"
    "<version>9.9</version><packaging>pom</packaging>"
    "<dependencies><dependency><groupId>com.example</groupId>"
    "<artifactId>standalone</artifactId><version>1.0</version>"
    "</dependency><dependency><groupId>com.example</groupId>"
    "<artifactId>w</artifactId><version>1.0</version>"
    "</dependency></dependencies></project>");
  pom_simple("com.example", "deep", "1.0", "jar", NULL);
  pom_simple("com.example", "deep", "2.0", "jar", NULL);
  pom_simple("com.example", "util", "1.0", "jar", NULL);
  pom_simple("com.example", "standalone", "1.0", "jar", NULL);
  pom_simple("com.example", "w", "1.0", "jar", NULL);
  pom_simple("com.example", "w", "2.0", "jar", NULL);
  // Range target: [1.0,2.0] resolves to 2.0.
  put_metadata("com.example", "ranged",
    "<version>1.0</version><version>1.5</version>"
    "<version>2.0</version><version>2.0.1</version>",
    "2.0.1", "2.0.1");
  pom_simple("com.example", "ranged", "1.0", "jar", NULL);
  pom_simple("com.example", "ranged", "1.5", "jar", NULL);
  pom_simple("com.example", "ranged", "2.0", "jar", NULL);
  pom_simple("com.example", "ranged", "2.0.1", "jar", NULL);
  // Cycle pair.
  {
    ccb_str deps;
    ccb_str_init(&deps);
    dep_xml(&deps, "com.example", "cyc2", "1.0");
    pom_simple("com.example", "cyc1", "1.0", "jar", deps.buf);
    ccb_str_free(&deps);
  }
  {
    ccb_str deps;
    ccb_str_init(&deps);
    dep_xml(&deps, "com.example", "cyc1", "1.0");
    pom_simple("com.example", "cyc2", "1.0", "jar", deps.buf);
    ccb_str_free(&deps);
  }
  // Exclusion: top -> mid excludes leaf; mid also pulls other.
  {
    ccb_str deps;
    ccb_str_init(&deps);
    dep_xml_excl(&deps, "com.example", "mid", "1.0", "com.example", "leaf");
    pom_simple("com.example", "top", "1.0", "jar", deps.buf);
    ccb_str_free(&deps);
  }
  {
    ccb_str deps;
    ccb_str_init(&deps);
    dep_xml(&deps, "com.example", "leaf", "1.0");
    dep_xml(&deps, "com.example", "other", "1.0");
    pom_simple("com.example", "mid", "1.0", "jar", deps.buf);
    ccb_str_free(&deps);
  }
  pom_simple("com.example", "leaf", "1.0", "jar", NULL);
  pom_simple("com.example", "other", "1.0", "jar", NULL);
}

static void test_tree(void) {
  const char *coords[] = { "com.example:lib:1.0", "com.example:deep:1.0",
    "com.example:kid:1.0", "com.example:ranged:[1.0,2.0]" };
  ccb_config *c = NULL;
  ccb_status rc = CCB_OK;
  char *text = NULL;
  prefetch(coords, 4);
  c = manual_cfg(coords, 4);
  text = run_deps_text(c, NULL, &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    CHECK_STR_EQ(text,
      "dependencies (9 artifacts, 4 direct):\n"
      "com.example:lib:1.0 (declared)\n"
      "  com.example:base:1.0\n"
      "    com.example:deep:1.0 (nearest wins: com.example:base:1.0 wanted 2.0)\n"
      "    com.example:util:1.0\n"
      "    com.example:w:1.0 (nearest wins: com.example:base:1.0 wanted 2.0)\n"
      "  com.example:extra:1.0\n"
      "    com.example:util:1.0 (*)\n"
      "com.example:deep:1.0 (declared) (*)\n"
      "com.example:kid:1.0 (declared)\n"
      "  com.example:standalone:1.0\n"
      "  com.example:w:1.0 (*)\n"
      "com.example:ranged:2.0 (declared, version spec [1.0,2.0] resolved to 2.0)\n"
      "\n"
      "conflicts (2):\n"
      "  com.example:deep: 2.0 requested by com.example:base:1.0, resolved 1.0 (nearest wins)\n"
      "  com.example:w: 2.0 requested by com.example:base:1.0, resolved 1.0 (nearest wins)\n"
      "\n"
      "heaviest: com.example:lib:1.0 pulls in 5 transitive artifacts\n");
  }
  free(text);
  ccb_config_free(c);
}

static void test_why(void) {
  const char *coords[] = { "com.example:lib:1.0", "com.example:deep:1.0",
    "com.example:kid:1.0", "com.example:ranged:[1.0,2.0]" };
  ccb_config *c = manual_cfg(coords, 4);
  ccb_status rc = CCB_OK;
  char *text = NULL;
  text = run_deps_text(c, "com.example:util:1.0", &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    CHECK_STR_EQ(text,
      "com.example:util:1.0 is brought in by:\n"
      "com.example:lib:1.0 (declared)\n"
      "  com.example:base:1.0\n"
      "    com.example:util:1.0\n");
  }
  free(text);
  text = run_deps_text(c, "com.example:standalone:1.0", &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    CHECK_STR_EQ(text,
      "com.example:standalone:1.0 is brought in by:\n"
      "com.example:kid:1.0 (declared)\n"
      "  com.example:standalone:1.0\n");
  }
  free(text);
  text = run_deps_text(c, "com.example:w:1.0", &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    CHECK_STR_EQ(text,
      "com.example:w:1.0 is brought in by:\n"
      "com.example:lib:1.0 (declared)\n"
      "  com.example:base:1.0\n"
      "    com.example:w:1.0 (nearest wins: com.example:base:1.0 wanted 2.0)\n");
  }
  free(text);
  text = run_deps_text(c, "com.example:deep:1.0", &rc);
  CHECK(rc == CCB_OK);
  CHECK_STR_EQ(text,
    "com.example:deep:1.0 is declared directly in ccb.toml.\n");
  free(text);
  text = run_deps_text(c, "com.example:deep:2.0", &rc);
  CHECK(rc == CCB_OK);
  CHECK_STR_EQ(text,
    "note: com.example:deep:2.0 was not selected; resolved version is 1.0\n"
    "com.example:deep:1.0 is declared directly in ccb.toml.\n");
  free(text);
  text = run_deps_text(c, "com.example:nope:1.0", &rc);
  CHECK(rc != CCB_OK);
  free(text);
  text = run_deps_text(c, "bogus", &rc);
  CHECK(rc != CCB_OK);
  free(text);
  ccb_config_free(c);
}

static void test_exclusions(void) {
  const char *coords[] = { "com.example:top:1.0", "com.example:leaf:1.0" };
  ccb_config *c = NULL;
  ccb_status rc = CCB_OK;
  char *text = NULL;
  prefetch(coords, 2);
  c = manual_cfg(coords, 2);
  text = run_deps_text(c, NULL, &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    // leaf resolves (direct) but never appears below mid: the
    // exclusion on top -> mid prunes that edge's subtree.
    CHECK_STR_EQ(text,
      "dependencies (4 artifacts, 2 direct):\n"
      "com.example:top:1.0 (declared)\n"
      "  com.example:mid:1.0\n"
      "    com.example:other:1.0\n"
      "com.example:leaf:1.0 (declared)\n"
      "\n"
      "conflicts (0):\n"
      "  none\n"
      "\n"
      "heaviest: com.example:top:1.0 pulls in 2 transitive artifacts\n");
  }
  free(text);
  ccb_config_free(c);
}

static void test_cycle(void) {
  const char *coords[] = { "com.example:cyc1:1.0" };
  ccb_config *c = NULL;
  ccb_status rc = CCB_OK;
  char *text = NULL;
  prefetch(coords, 1);
  c = manual_cfg(coords, 1);
  text = run_deps_text(c, NULL, &rc);
  CHECK(rc == CCB_OK);
  CHECK(text != NULL);
  if (text != NULL) {
    CHECK_STR_EQ(text,
      "dependencies (2 artifacts, 1 direct):\n"
      "com.example:cyc1:1.0 (declared)\n"
      "  com.example:cyc2:1.0\n"
      "    com.example:cyc1:1.0 (cycle)\n"
      "\n"
      "conflicts (0):\n"
      "  none\n"
      "\n"
      "heaviest: com.example:cyc1:1.0 pulls in 1 transitive artifact\n");
  }
  free(text);
  ccb_config_free(c);
}

static void test_empty(void) {
  ccb_config *c = manual_cfg(NULL, 0);
  ccb_status rc = CCB_OK;
  char *text = run_deps_text(c, NULL, &rc);
  CHECK(rc == CCB_OK);
  CHECK_STR_EQ(text, "no Maven dependencies declared\n");
  free(text);
  ccb_config_free(c);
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

static void test_cli(int argc, char **argv) {
  char *bin = find_binary(argc, argv);
  ccb_str proj;
  ccb_str cache_env;
  ccb_str repos_env;
  char *cache_e = NULL;
  char *repos_e = NULL;
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping deps CLI test\n");
    return;
  }
  ccb_str_init(&proj);
  ccb_str_append(&proj, BASE);
  ccb_str_append(&proj, "/proj");
  mkdir_or_fail(proj.buf);
  mkdir_or_fail(B("proj/src/main"));
  write_text(B("proj/src/main/AndroidManifest.xml"),
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
    "  package=\"com.example.deps\">\n"
    "</manifest>\n");
  write_text(B("proj/ccb.toml"),
    "ccb_version = 1\n"
    "\n"
    "[project]\n"
    "name = \"deps\"\n"
    "package = \"com.example.deps\"\n"
    "version = \"1.0\"\n"
    "version_code = 1\n"
    "min_sdk = 26\n"
    "target_sdk = 35\n"
    "compile_sdk = 35\n"
    "\n"
    "[paths]\n"
    "manifest = \"src/main/AndroidManifest.xml\"\n"
    "\n"
    "[deps]\n"
    "maven = [\"com.example:lib:1.0\", \"com.example:deep:1.0\", \"com.example:kid:1.0\", \"com.example:ranged:[1.0,2.0]\"]\n");
  ccb_str_init(&cache_env);
  ccb_str_append(&cache_env, "CCB_MAVEN_CACHE=");
  ccb_str_append(&cache_env, CACHE);
  cache_e = ccb_str_steal(&cache_env);
  ccb_str_init(&repos_env);
  ccb_str_append(&repos_env, "CCB_MAVEN_REPOS=file://");
  ccb_str_append(&repos_env, REPO);
  repos_e = ccb_str_steal(&repos_env);
  {
    char *args[] = { bin, "deps", NULL };
    char *env[] = { cache_e, repos_e, NULL };
    ccb_proc_result r;
    CHECK(ccb_proc_run(args, proj.buf, env, &r) == CCB_OK);
    CHECK(r.exit_code == 0);
    CHECK(ccb_test_contains(r.out, "com.example:lib:1.0 (declared)"));
    CHECK(ccb_test_contains(r.out,
      "com.example:deep: 2.0 requested by com.example:base:1.0, resolved 1.0 (nearest wins)"));
    CHECK(ccb_test_contains(r.out,
      "heaviest: com.example:lib:1.0 pulls in 5 transitive artifacts"));
    ccb_proc_result_free(&r);
  }
  {
    char *args[] = { bin, "deps", "--why", "com.example:util:1.0", NULL };
    char *env[] = { cache_e, repos_e, NULL };
    ccb_proc_result r;
    CHECK(ccb_proc_run(args, proj.buf, env, &r) == CCB_OK);
    CHECK(r.exit_code == 0);
    CHECK(ccb_test_contains(r.out, "com.example:util:1.0 is brought in by:"));
    CHECK(ccb_test_contains(r.out, "com.example:base:1.0"));
    ccb_proc_result_free(&r);
  }
  {
    char *args[] = { bin, "deps", "--why", "com.example:nope:1.0", NULL };
    char *env[] = { cache_e, repos_e, NULL };
    ccb_proc_result r;
    CHECK(ccb_proc_run(args, proj.buf, env, &r) == CCB_OK);
    CHECK(r.exit_code != 0);
    ccb_proc_result_free(&r);
  }
  {
    char *args[] = { bin, "deps", "--json", NULL };
    char *env[] = { cache_e, repos_e, NULL };
    ccb_proc_result r;
    CHECK(ccb_proc_run(args, proj.buf, env, &r) == CCB_OK);
    CHECK(r.exit_code == 2);
    ccb_proc_result_free(&r);
  }
  free(cache_e);
  free(repos_e);
  ccb_str_free(&proj);
  free(bin);
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof BASE, "deps");
  const char *old_repos = getenv("CCB_MAVEN_REPOS");
  const char *old_cache = getenv("CCB_MAVEN_CACHE");
  char *saved_repos = old_repos != NULL ? ccb_xstrdup(old_repos) : NULL;
  char *saved_cache = old_cache != NULL ? ccb_xstrdup(old_cache) : NULL;
  ccb_remove_recursive(BASE);
  CHECK(ccb_mkdir_p(BASE) == CCB_OK);
  {
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_append(&r, "file://");
    ccb_str_append(&r, REPO);
    char *repos_env = ccb_str_steal(&r);
    setenv("CCB_MAVEN_REPOS", repos_env, 1);
    free(repos_env);
    setenv("CCB_MAVEN_CACHE", CACHE, 1);
  }
  build_repo();
  test_tree();
  test_why();
  test_exclusions();
  test_cycle();
  test_empty();
  test_cli(argc, argv);
  if (saved_repos != NULL) {
    setenv("CCB_MAVEN_REPOS", saved_repos, 1);
    free(saved_repos);
  } else {
    unsetenv("CCB_MAVEN_REPOS");
  }
  if (saved_cache != NULL) {
    setenv("CCB_MAVEN_CACHE", saved_cache, 1);
    free(saved_cache);
  } else {
    unsetenv("CCB_MAVEN_CACHE");
  }
  ccb_remove_recursive(BASE);
  TEST_MAIN_END();
}
