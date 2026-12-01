// ccb_maven_profile: <activation> evaluation for Maven profiles.
// Split from ccb_maven_resolve.c: the four activation forms (jdk,
// os, property, file) each get one small checker; all present forms
// must match (Maven semantics), and <activeByDefault> applies only
// when a profile has no other conditions and no explicit profile
// list. Every checker reports its first failing condition as an
// arena string, so an inactive profile is diagnosable with
// --verbose instead of silently skipped.

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_maven.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <ctype.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "ccb_maven_internal.h"

// ---------- small shared helpers ----------

// Case-insensitive equality, ASCII only.
static int mv_streq_ci(const char *a, const char *b) {
  while (*a != '\0' && *b != '\0') {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
      return 0;
    }
    a++;
    b++;
  }
  return *a == *b;
}

// Case-insensitive substring search, ASCII only.
static int mv_contains_ci(const char *hay, const char *needle) {
  size_t n = strlen(needle);
  if (n == 0) {
    return 1;
  }
  for (const char *p = hay; *p != '\0'; p++) {
    size_t i = 0;
    while (i < n && p[i] != '\0' &&
        tolower((unsigned char)p[i]) ==
          tolower((unsigned char)needle[i])) {
      i++;
    }
    if (i == n) {
      return 1;
    }
  }
  return 0;
}

// ---------- <jdk> ----------

// The JDK version for this run, probed once: CCB_JDK_VERSION when
// set (the test seam, and the operator's override), else the full
// version string from `java -version` ($JAVA_HOME/bin/java first,
// then PATH). NULL when no java is available.
static const char *mv_jdk_version(mv_resolve *r) {
  if (r->jdk_probed) {
    return r->jdk_version;
  }
  r->jdk_probed = 1;
  const char *env = getenv("CCB_JDK_VERSION");
  if (env != NULL && env[0] != '\0') {
    r->jdk_version = ccb_arena_strdup(r->arena, env);
    return r->jdk_version;
  }
  const char *home = getenv("JAVA_HOME");
  char *java = NULL;
  if (home != NULL && home[0] != '\0') {
    char *cand = ccb_path_join(home, "bin/java");
    if (access(cand, X_OK) == 0) {
      java = cand;
    } else {
      free(cand);
    }
  }
  char *argv[] = { java != NULL ? java : (char *)"java", "-version",
    NULL };
  ccb_proc_result res;
  if (ccb_proc_run(argv, NULL, NULL, &res) != CCB_OK) {
    ccb_proc_result_free(&res);
    free(java);
    return NULL;
  }
  // stderr looks like: openjdk version "17.0.20" ...
  const char *mark = strstr(res.err, "version \"");
  if (mark != NULL) {
    mark += 9;
    const char *quote = strchr(mark, '"');
    if (quote != NULL && quote > mark) {
      r->jdk_version = ccb_arena_strndup(r->arena, mark,
        (size_t)(quote - mark));
    }
  }
  ccb_proc_result_free(&res);
  free(java);
  return r->jdk_version;
}

// Strip one leading "1." so "1.8" and "8" name the same JDK.
static char *mv_jdk_norm(ccb_arena *a, const char *v) {
  if (v[0] == '1' && v[1] == '.') {
    return ccb_arena_strdup(a, v + 2);
  }
  return ccb_arena_strdup(a, v);
}

// Prefix match on dot-separated tokens: "17" matches "17.0.20",
// "1.8" matches "1.8.0_292", "171" does not match "17.1".
static int mv_jdk_prefix_matches(ccb_arena *a, const char *spec,
    const char *version) {
  char *nspec = mv_jdk_norm(a, spec);
  char *nver = mv_jdk_norm(a, version);
  size_t n = strlen(nspec);
  if (strncmp(nver, nspec, n) != 0) {
    return 0;
  }
  char next = nver[n];
  return next == '\0' || next == '.' || next == '-' || next == '_';
}

static int mv_profile_jdk_ok(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why) {
  if (prof->jdk == NULL) {
    return 1;
  }
  // A malformed range is malformed input, not a non-match: parse
  // it before probing the JDK, so it fails even where no JDK is
  // installed.
  mv_range *ranges = NULL;
  size_t range_count = 0;
  if (mv_is_range_spec(prof->jdk) &&
      mv_parse_ranges(r->arena, prof->jdk, &ranges, &range_count) != 0) {
    mv_diagf(r->diags, "CCB-E3019", coord,
      "profile '%s' has a malformed <jdk> range '%s'",
      prof->id != NULL ? prof->id : "(no id)", prof->jdk);
    return -1;
  }
  const char *version = mv_jdk_version(r);
  if (version == NULL) {
    *why = mv_arena_printf(r->arena,
      "no JDK found, so <jdk>%s</jdk> cannot match (set JAVA_HOME or CCB_JDK_VERSION)",
      prof->jdk);
    return 0;
  }
  int ok = ranges != NULL ?
    mv_version_in_ranges(version, ranges, range_count) :
    mv_jdk_prefix_matches(r->arena, prof->jdk, version);
  if (ok) {
    return 1;
  }
  *why = mv_arena_printf(r->arena, "JDK is %s, not <jdk>%s</jdk>",
    version, prof->jdk);
  return 0;
}

// ---------- <os> ----------

// The os family of a uname sysname: windows, mac, or unix, else
// NULL (an unrecognized host, or a family CCB does not know).
static const char *mv_os_family(const char *sysname) {
  if (mv_contains_ci(sysname, "windows")) {
    return "windows";
  }
  if (mv_contains_ci(sysname, "mac") ||
      mv_contains_ci(sysname, "darwin")) {
    return "mac";
  }
  if (mv_contains_ci(sysname, "linux") ||
      mv_contains_ci(sysname, "unix") ||
      mv_contains_ci(sysname, "sunos") ||
      mv_contains_ci(sysname, "solaris") ||
      mv_contains_ci(sysname, "aix") ||
      mv_contains_ci(sysname, "hp-ux") ||
      mv_contains_ci(sysname, "irix") ||
      mv_contains_ci(sysname, "freebsd") ||
      mv_contains_ci(sysname, "openbsd") ||
      mv_contains_ci(sysname, "netbsd") ||
      mv_contains_ci(sysname, "dragonfly")) {
    return "unix";
  }
  return NULL;
}

// Normalize the two spellings Maven treats as one architecture.
static const char *mv_os_arch_norm(const char *arch) {
  if (mv_streq_ci(arch, "amd64")) {
    return "x86_64";
  }
  if (mv_streq_ci(arch, "arm64")) {
    return "aarch64";
  }
  return arch;
}

static int mv_profile_os_ok(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why) {
  (void)coord;
  if (prof->os_name == NULL && prof->os_family == NULL &&
      prof->os_arch == NULL && prof->os_version == NULL) {
    return 1;
  }
  struct utsname u;
  if (uname(&u) != 0) {
    *why = mv_arena_printf(r->arena,
      "cannot determine the host OS for <os> activation");
    return 0;
  }
  if (prof->os_name != NULL && !mv_contains_ci(u.sysname,
      prof->os_name)) {
    *why = mv_arena_printf(r->arena,
      "OS name is '%s', not '%s'", u.sysname, prof->os_name);
    return 0;
  }
  if (prof->os_family != NULL) {
    const char *family = mv_os_family(u.sysname);
    if (family == NULL || !mv_streq_ci(family, prof->os_family)) {
      *why = mv_arena_printf(r->arena,
        "OS family is '%s', not '%s'",
        family != NULL ? family : "unknown", prof->os_family);
      return 0;
    }
  }
  if (prof->os_arch != NULL &&
      !mv_streq_ci(mv_os_arch_norm(u.machine),
        mv_os_arch_norm(prof->os_arch))) {
    *why = mv_arena_printf(r->arena,
      "OS architecture is '%s', not '%s'", u.machine, prof->os_arch);
    return 0;
  }
  if (prof->os_version != NULL &&
      strncmp(u.release, prof->os_version,
        strlen(prof->os_version)) != 0) {
    *why = mv_arena_printf(r->arena,
      "OS version is '%s', not '%s...'", u.release, prof->os_version);
    return 0;
  }
  return 1;
}

// ---------- <property> ----------

// A property is an environment variable: CCB has no Maven system
// properties, and a POM's own <properties> do not activate its
// profiles (Maven evaluates activation before those exist).
static int mv_profile_prop_ok(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why) {
  (void)coord;
  if (prof->prop_name == NULL) {
    return 1;
  }
  const char *val = getenv(prof->prop_name);
  if (val == NULL) {
    *why = mv_arena_printf(r->arena,
      "property '%s' is not set", prof->prop_name);
    return 0;
  }
  if (prof->prop_value != NULL && strcmp(val, prof->prop_value) != 0) {
    *why = mv_arena_printf(r->arena,
      "property '%s' is '%s', not '%s'", prof->prop_name, val,
      prof->prop_value);
    return 0;
  }
  return 1;
}

// ---------- <file> ----------

// One <file> path against the project root: absolute as written,
// "${basedir}" for the root, else relative to the root.
static char *mv_profile_file_path(mv_resolve *r, const char *root,
    const char *p) {
  if (p[0] == '/') {
    return ccb_arena_strdup(r->arena, p);
  }
  if (memcmp(p, "${basedir}", 10) == 0) {
    return mv_arena_printf(r->arena, "%s%s", root, p + 10);
  }
  return mv_arena_printf(r->arena, "%s/%s", root, p);
}

static int mv_profile_file_ok(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why) {
  (void)coord;
  if (prof->file_exists == NULL && prof->file_missing == NULL) {
    return 1;
  }
  const char *root = r->cfg->project_root;
  if (root == NULL) {
    *why = mv_arena_printf(r->arena,
      "<file> activation needs a project root");
    return 0;
  }
  if (prof->file_exists != NULL) {
    char *path = mv_profile_file_path(r, root, prof->file_exists);
    if (!ccb_path_exists(path)) {
      *why = mv_arena_printf(r->arena, "file '%s' does not exist",
        prof->file_exists);
      return 0;
    }
  }
  if (prof->file_missing != NULL) {
    char *path = mv_profile_file_path(r, root, prof->file_missing);
    if (ccb_path_exists(path)) {
      *why = mv_arena_printf(r->arena, "file '%s' exists",
        prof->file_missing);
      return 0;
    }
  }
  return 1;
}

// ---------- entry point ----------

// True when the profile declares any activation form at all.
static int mv_profile_has_conditions(mv_profile *prof) {
  return prof->jdk != NULL || prof->os_name != NULL ||
    prof->os_family != NULL || prof->os_arch != NULL ||
    prof->os_version != NULL || prof->prop_name != NULL ||
    prof->file_exists != NULL || prof->file_missing != NULL;
}

int mv_profile_auto_active(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why_out) {
  *why_out = NULL;
  if (!mv_profile_has_conditions(prof)) {
    return prof->active_default && r->cfg->maven_profiles_count == 0;
  }
  static int (*checks[])(mv_resolve *, mv_profile *, const char *,
      char **) = {
    mv_profile_jdk_ok,
    mv_profile_os_ok,
    mv_profile_prop_ok,
    mv_profile_file_ok,
  };
  char *why = NULL;
  for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
    int rc = checks[i](r, prof, coord, &why);
    if (rc == 0) {
      *why_out = why;
      return 0;
    }
    if (rc < 0) {
      return -1;
    }
  }
  return 1;
}
