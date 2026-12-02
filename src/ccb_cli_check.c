// ccb_cli_check: `ccb check` / `ccb build` command handlers.
// Split from ccb_cli.c.

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_json.h"
#include "ccb_net.h"
#include "ccb_maven.h"
#include "ccb_diag.h"
#include "ccb_analyze.h"
#include "ccb_log.h"
#include "ccb_proc.h"
#include "ccb_config.h"
#include "ccb_daemon.h"
#include "ccb_deps.h"
#include "ccb_sdk.h"
#include "ccb_pipeline.h"
#include "ccb_zip.h"
#include "ccb_cli.h"
#include <unistd.h>
#include <sys/stat.h>
#include "ccb_cli_internal.h"

// ---------- `ccb check` library report ----------

// AAR contents summary for `ccb check` library lines.

// Non-empty lines in text (R.txt has one symbol per line).
static size_t ccb_count_lines(const char *text, size_t len) {
  size_t count = 0;
  size_t at = 0;
  while (at < len) {
    size_t end = at;
    while (end < len && text[end] != '\n') {
      end++;
    }
    int nonempty = 0;
    for (size_t k = at; k < end; k++) {
      if (text[k] != '\r' && text[k] != ' ' && text[k] != '\t') {
        nonempty = 1;
        break;
      }
    }
    if (nonempty) {
      count++;
    }
    at = end + 1;
  }
  return count;
}

static void ccb_aar_summarize(const char *path, ccb_aar_summary *s) {
  memset(s, 0, sizeof(*s));
  if (path == NULL || !ccb_path_exists(path)) {
    return;
  }
  ccb_zip_archive *a = NULL;
  if (ccb_zip_open(path, &a) != CCB_OK) {
    return;
  }
  s->exists = 1;
  for (size_t i = 0; i < a->count; i++) {
    const char *name = a->entries[i].name;
    if (strcmp(name, "classes.jar") == 0) {
      s->has_classes = 1;
    } else if (strncmp(name, "res/", 4) == 0) {
      s->res_files++;
    } else if (strncmp(name, "assets/", 7) == 0) {
      s->assets++;
    }
  }
  const ccb_zip_entry *rtxt = ccb_zip_find(a, "R.txt");
  if (rtxt != NULL) {
    void *data = NULL;
    size_t len = 0;
    if (ccb_zip_read_entry(a, rtxt, &data, &len) == CCB_OK) {
      s->r_symbols = ccb_count_lines(data, len);
      free(data);
    }
  }
  ccb_zip_close(a);
}

// "(classes.jar, 3 res files, 2 R symbols)" or "(not built yet)".
static void ccb_aar_summary_text(const ccb_aar_summary *s, ccb_str *out) {
  if (!s->exists) {
    ccb_str_append(out, "(not built yet)");
    return;
  }
  ccb_str_append(out, "(");
  ccb_str_append(out, s->has_classes ? "classes.jar" : "no classes.jar");
  ccb_str_appendf(out, ", %zu res files, %zu R symbols", s->res_files,
    s->r_symbols);
  if (s->assets > 0) {
    ccb_str_appendf(out, ", %zu assets", s->assets);
  }
  ccb_str_append(out, ")");
}

// Human check lines for one library: header line + AAR summary line.
static void ccb_check_print_library(const char *header,
    const char *aar_path) {
  ccb_aar_summary sum;
  ccb_aar_summarize(aar_path, &sum);
  ccb_str t;
  ccb_str_init(&t);
  ccb_aar_summary_text(&sum, &t);
  printf("  library %s\n    aar: %s %s\n", header, aar_path, t.buf);
  ccb_str_free(&t);
}

// One JSON library object (no surrounding comma handling: the caller
// tracks it).
static void ccb_check_json_library(ccb_str *s, const char *name,
    const char *version, const char *package, const char *source,
    const char *ref, const char *aar_path) {
  ccb_aar_summary sum;
  ccb_aar_summarize(aar_path, &sum);
  ccb_str_append_c(s, '{');
  int first = 1;
  ccb_json_field_str(s, &first, "name", name);
  ccb_json_field_str(s, &first, "version", version);
  ccb_json_field_str(s, &first, "package", package);
  ccb_json_field_str(s, &first, "source", source);
  ccb_json_field_str(s, &first, "ref", ref);
  ccb_json_field_str(s, &first, "aar", aar_path);
  ccb_json_field_bool(s, &first, "built", sum.exists);
  ccb_json_field_bool(s, &first, "classes", sum.has_classes);
  ccb_json_field_int(s, &first, "res_files", (long)sum.res_files);
  ccb_json_field_int(s, &first, "r_symbols", (long)sum.r_symbols);
  ccb_str_append_c(s, '}');
}

// "name [version] [(package)]" header for one library line.
static void library_header(ccb_str *h, const char *name,
    const char *version, const char *package) {
  ccb_str_append(h, name);
  if (version != NULL) {
    ccb_str_append_c(h, ' ');
    ccb_str_append(h, version);
  }
  if (package != NULL) {
    ccb_str_append(h, " (");
    ccb_str_append(h, package);
    ccb_str_append_c(h, ')');
  }
}

// Output AAR of a library project: build/<name>-<version>.aar.
static char *ccb_check_library_aar_path(const ccb_config *cfg) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "%s/%s-%s.aar", cfg->build_dir, cfg->name,
    cfg->version);
  return ccb_str_steal(&s);
}

// Built AAR of a consumed path library:
// build/intermediates/libraries/<name>/<name>.aar.
static char *ccb_check_pathlib_aar_path(const ccb_config *cfg,
    const char *name) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "%s/intermediates/libraries/%s/%s.aar",
    cfg->build_dir, name, name);
  return ccb_str_steal(&s);
}

// Print the analysis diagnostics (if any) and free the analysis.
// Used on the early-return paths so warnings survive a toolchain
// failure, and at the end of a successful check.
static void ccb_check_free_analysis(ccb_args *a,
    an_analysis **analysis_io) {
  if (analysis_io == NULL || *analysis_io == NULL) {
    return;
  }
  ccb_print_diags(a, &(*analysis_io)->diags);
  an_project_free(*analysis_io);
  *analysis_io = NULL;
}

int ccb_cmd_check(ccb_args *a) {
  ccb_diag_list diags;
  ccb_config *cfg = NULL;
  ccb_diag_list_init(&diags);
  cfg = ccb_load_config_or_die(a, &diags);
  if (cfg == NULL) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  // Project warnings (Phase B): the analysis runs on the static
  // project model only, so it needs no toolchain and runs before
  // SDK resolution — warnings print even when the toolchain is
  // missing. Errors fail (exit 1); warnings do not, unless
  // --warnings-as-errors is set (strict CI: any warning fails).
  // A project with no flow sketches and no Kotlin sources is not
  // applicable,
  // not a failure, and stays silent.
  an_analysis *analysis = NULL;
  long analysis_errors = 0;
  long analysis_warnings = 0;
  if (an_preview_applicable(cfg)) {
    ccb_diag_list adl;
    ccb_diag_list_init(&adl);
    if (ccb_analyze_project(cfg, &adl, &analysis) == CCB_OK &&
        analysis != NULL) {
      analysis_errors = an_project_diagnose(analysis);
      // Every diagnostic is an error (P1005/P1008) or a warning;
      // the count after diagnose is final (nothing appends to the
      // analysis list later in this command).
      analysis_warnings =
        (long)analysis->diags.count - analysis_errors;
    } else {
      ccb_diag_list_free(&adl);
    }
  }
  ccb_sdk *sdk = NULL;
  ccb_diag_list warnings;
  ccb_diag_list_init(&warnings);
  ccb_status src = ccb_sdk_resolve(cfg, &sdk, &diags, &warnings);
  // Toolchain fallback warnings print even when the resolve
  // succeeds, and stay out of the analysis warning count below:
  // they are environment facts, not project warnings, so they
  // must not fail a --warnings-as-errors run.
  ccb_print_warnings(a, &warnings);
  ccb_diag_list_free(&warnings);
  if (src != CCB_OK) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    ccb_config_free(cfg);
    ccb_check_free_analysis(a, &analysis);
    return 3;
  }
  // Maven dependencies (cache-only): a missing prefetch is reported
  // here, not as a surprise at build time. The counts print with the
  // rest of the report below, after the ok line. The result stays
  // alive until the report is printed (library lines need the AAR
  // entries), so it is freed at the exits below.
  size_t mv_aars = 0;
  size_t mv_jars = 0;
  int have_maven = 0;
  ccb_maven_result mv;
  memset(&mv, 0, sizeof(mv));
  if (cfg->maven_count > 0) {
    if (ccb_maven_resolve(cfg, 0, a->verbose, 0, &mv, &diags) != CCB_OK) {
      ccb_print_diags(a, &diags);
      ccb_sdk_free(sdk);
      ccb_config_free(cfg);
      ccb_diag_list_free(&diags);
      ccb_check_free_analysis(a, &analysis);
      return 3;
    }
    mv_aars = mv.aars_count;
    mv_jars = mv.jars_count;
    have_maven = 1;
  }
  // Compiler plugins (cache-only): same treatment as Maven deps.
  size_t nplugins = 0;
  int have_plugins = 0;
  if (cfg->kotlin_plugins_count > 0) {
    char **pjars = NULL;
    if (ccb_maven_resolve_plugins(cfg, 0, a->verbose, 0, &pjars,
        &nplugins, &diags) != CCB_OK) {
      ccb_print_diags(a, &diags);
      ccb_sdk_free(sdk);
      ccb_config_free(cfg);
      ccb_diag_list_free(&diags);
      ccb_maven_result_free(&mv);
      ccb_check_free_analysis(a, &analysis);
      return 3;
    }
    have_plugins = 1;
    ccb_free_str_array(pjars, nplugins);
  }
  if (a->json) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append_c(&s, '{');
    int first = 1;
    ccb_json_field_str(&s, &first, "event", "check");
    ccb_json_field_bool(&s, &first, "ok", analysis_errors == 0 &&
      !(a->warnings_as_errors && analysis_warnings > 0));
    ccb_json_field_str(&s, &first, "project", cfg->name);
    ccb_json_field_str(&s, &first, "package", cfg->package);
    ccb_json_field_str(&s, &first, "variant", cfg->variant);
    ccb_json_field_str(&s, &first, "sdk", sdk->sdk_home);
    ccb_json_field_str(&s, &first, "build_tools", sdk->build_tools_version);
    {
      ccb_str pf;
      ccb_str_init(&pf);
      ccb_str_appendf(&pf, "android-%ld", sdk->platform_sdk);
      ccb_json_field_str(&s, &first, "platform", pf.buf);
      ccb_str_free(&pf);
    }
    ccb_json_field_str(&s, &first, "aapt2", sdk->aapt2);
    ccb_json_field_str(&s, &first, "aapt2_source",
      sdk->aapt2_source == NULL ? "default" : sdk->aapt2_source);
    ccb_json_field_str(&s, &first, "zipalign", sdk->zipalign);
    ccb_json_field_str(&s, &first, "zipalign_source",
      sdk->zipalign_source == NULL ? "default" : sdk->zipalign_source);
    ccb_json_field_str(&s, &first, "kotlin",
      sdk->kotlin_version[0] == '\0' ? NULL : sdk->kotlin_version);
    ccb_json_field_int(&s, &first, "java", sdk->java_major);
    if (cfg->is_library) {
      char *aar_path = ccb_check_library_aar_path(cfg);
      ccb_json_comma(&s, &first);
      ccb_str_append(&s, "\"library\":");
      ccb_check_json_library(&s, cfg->name, cfg->version, cfg->package,
        "self", cfg->project_root, aar_path);
      free(aar_path);
    }
    {
      int lib_first = 1;
      ccb_json_comma(&s, &first);
      ccb_str_append(&s, "\"libraries\":[");
      for (size_t i = 0; i < cfg->libraries_count; i++) {
        ccb_module *m = &cfg->libraries[i];
        char *aar_path = m->is_file ? ccb_xstrdup(m->dir)
          : ccb_check_pathlib_aar_path(cfg, m->name);
        ccb_json_comma(&s, &lib_first);
        ccb_check_json_library(&s, m->name, m->version, m->package,
          m->is_file ? "file" : "path", m->dir, aar_path);
        free(aar_path);
      }
      if (have_maven) {
        for (size_t i = 0; i < mv.entries_count; i++) {
          ccb_maven_entry *e = &mv.entries[i];
          if (strcmp(e->packaging, "aar") != 0) {
            continue;
          }
          ccb_str coord;
          ccb_str_init(&coord);
          ccb_str_appendf(&coord, "%s:%s:%s", e->group, e->artifact,
            e->version);
          ccb_json_comma(&s, &lib_first);
          ccb_check_json_library(&s, e->artifact, e->version, NULL,
            "maven", coord.buf, e->path);
          ccb_str_free(&coord);
        }
      }
      for (size_t i = 0; i < cfg->aars_count; i++) {
        char *base = ccb_basename(cfg->aars[i]);
        char *dot = strrchr(base, '.');
        if (dot != NULL) {
          *dot = '\0';
        }
        ccb_json_comma(&s, &lib_first);
        ccb_check_json_library(&s, base, NULL, NULL, "file",
          cfg->aars[i], cfg->aars[i]);
        free(base);
      }
      ccb_str_append_c(&s, ']');
    }
    if (have_maven && cfg->maven_exclude_count > 0) {
      int ex_first = 1;
      ccb_json_comma(&s, &first);
      ccb_str_append(&s, "\"maven_excluded\":[");
      for (size_t i = 0; i < cfg->maven_exclude_count; i++) {
        ccb_json_comma(&s, &ex_first);
        ccb_json_escape(&s, cfg->maven_exclude[i]);
      }
      ccb_str_append_c(&s, ']');
    }
    if (analysis != NULL) {
      int dfirst = 1;
      ccb_json_comma(&s, &first);
      ccb_str_append(&s, "\"diagnostics\":[");
      for (size_t i = 0; i < analysis->diags.count; i++) {
        ccb_diag *d = &analysis->diags.items[i];
        int ffirst = 1;
        ccb_json_comma(&s, &dfirst);
        ccb_str_append_c(&s, '{');
        ccb_json_field_str(&s, &ffirst, "code", d->code);
        ccb_json_field_str(&s, &ffirst, "phase", d->phase);
        ccb_json_field_str(&s, &ffirst, "message", d->message);
        ccb_json_field_str(&s, &ffirst, "file", d->file);
        ccb_json_field_int(&s, &ffirst, "line", d->line);
        ccb_str_append_c(&s, '}');
      }
      ccb_str_append_c(&s, ']');
    }
    ccb_str_append_c(&s, '}');
    printf("%s\n", s.buf);
    ccb_str_free(&s);
    // JSON mode carries the diagnostics in the object above; the
    // list itself is freed without printing.
    if (analysis != NULL) {
      an_project_free(analysis);
      analysis = NULL;
    }
  } else {
    printf("ok: %s (%s, variant %s)\n", cfg->name, cfg->package, cfg->variant);
    printf("  sdk: %s\n  build-tools: %s\n  platform: android-%ld\n  aapt2: %s (%s)\n  zipalign: %s (%s)\n  kotlinc: %s\n  java: %d\n",
      sdk->sdk_home, sdk->build_tools_version, sdk->platform_sdk,
      sdk->aapt2, sdk->aapt2_source == NULL ? "default" : sdk->aapt2_source,
      sdk->zipalign, sdk->zipalign_source == NULL ? "default" : sdk->zipalign_source,
      sdk->kotlin_version[0] == '\0' ? "none" : sdk->kotlin_version,
      sdk->java_major);
    if (sdk->platform_sdk != cfg->compile_sdk) {
      printf("  note: compile_sdk %ld is not installed; using newest installed platform android-%ld\n",
        cfg->compile_sdk, sdk->platform_sdk);
    }
    if (cfg->has_ndk) {
      printf("  ndk: %s\n", sdk->ndk_home);
    }
    if (have_maven) {
      printf("  maven: %zu artifacts (%zu aar, %zu jar)\n",
        mv_aars + mv_jars, mv_aars, mv_jars);
    }
    if (have_plugins) {
      printf("  kotlin plugins: %zu jars\n", nplugins);
    }
    if (have_maven && cfg->maven_exclude_count > 0) {
      printf("  maven: excluded ");
      for (size_t i = 0; i < cfg->maven_exclude_count; i++) {
        if (i > 0) {
          printf(", ");
        }
        printf("%s", cfg->maven_exclude[i]);
      }
      printf("\n");
    }
    if (cfg->is_library) {
      char *aar_path = ccb_check_library_aar_path(cfg);
      ccb_str h;
      ccb_str_init(&h);
      library_header(&h, cfg->name, cfg->version, cfg->package);
      ccb_check_print_library(h.buf, aar_path);
      ccb_str_free(&h);
      free(aar_path);
    }
    for (size_t i = 0; i < cfg->libraries_count; i++) {
      ccb_module *m = &cfg->libraries[i];
      ccb_str h;
      ccb_str_init(&h);
      library_header(&h, m->name, m->version, m->package);
      if (m->is_file) {
        ccb_str_append(&h, " file ");
        ccb_str_append(&h, m->dir);
        ccb_check_print_library(h.buf, m->dir);
      } else {
        ccb_str_append(&h, " path ");
        ccb_str_append(&h, m->dir);
        char *aar_path = ccb_check_pathlib_aar_path(cfg, m->name);
        ccb_check_print_library(h.buf, aar_path);
        free(aar_path);
      }
      ccb_str_free(&h);
    }
    if (have_maven) {
      for (size_t i = 0; i < mv.entries_count; i++) {
        ccb_maven_entry *e = &mv.entries[i];
        if (strcmp(e->packaging, "aar") != 0) {
          continue;
        }
        ccb_str h;
        ccb_str_init(&h);
        ccb_str_appendf(&h, "%s:%s:%s maven", e->group, e->artifact,
          e->version);
        ccb_check_print_library(h.buf, e->path);
        ccb_str_free(&h);
      }
    }
    for (size_t i = 0; i < cfg->aars_count; i++) {
      char *base = ccb_basename(cfg->aars[i]);
      char *dot = strrchr(base, '.');
      if (dot != NULL) {
        *dot = '\0';
      }
      ccb_str h;
      ccb_str_init(&h);
      ccb_str_appendf(&h, "%s file %s", base, cfg->aars[i]);
      ccb_check_print_library(h.buf, cfg->aars[i]);
      ccb_str_free(&h);
      free(base);
    }
    // Human mode prints the analysis diagnostics after the report
    // (stderr, like every other diagnostic surface).
    ccb_check_free_analysis(a, &analysis);
  }
  ccb_sdk_free(sdk);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  ccb_maven_result_free(&mv);
  return analysis_errors > 0 ||
      (a->warnings_as_errors && analysis_warnings > 0) ? 1 : 0;
}

int ccb_cmd_build(ccb_args *a) {
  ccb_build_opts opts;
  if (a->kotlinc_daemon_on && a->kotlinc_daemon_off) {
    fprintf(stderr, "error: --kotlinc-daemon cannot be combined with "
      "--no-kotlinc-daemon\n");
    return 2;
  }
  memset(&opts, 0, sizeof(opts));
  opts.json = a->json;
  opts.verbose = a->verbose;
  opts.dry_run = a->dry_run;
  opts.explain = a->explain;
  opts.profile = a->profile;
  opts.aab = a->aab;
  opts.kotlinc_daemon_on = a->kotlinc_daemon_on;
  opts.kotlinc_daemon_off = a->kotlinc_daemon_off;
  opts.variant_override = a->variant;
  opts.config_path = a->config_path;
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_build_result result;
  ccb_status rc = ccb_pipeline_build(&opts, &result, &diags);
  if (rc != CCB_OK) {
    // In JSON mode the machine-readable build summary goes out even
    // on failure: it names the failed task and the cancelled ones.
    if (a->json && result.task_summary != NULL) {
      printf("{\"event\":\"build_summary\",\"tasks\":%s",
        result.task_summary);
      if (result.profile_json != NULL) {
        printf(",\"profile\":%s", result.profile_json);
      }
      printf("}\n");
    } else if (!a->json && result.profile_text != NULL) {
      fputs(result.profile_text, stdout);
    }
    ccb_print_diags(a, &diags);
    ccb_build_result_free(&result);
    ccb_diag_list_free(&diags);
    return ccb_exit_code(rc);
  }
  if (!a->dry_run && !a->explain) {
    if (a->json) {
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_append_c(&s, '{');
      int first = 1;
      ccb_json_field_str(&s, &first, "event", "build_done");
      ccb_json_field_str(&s, &first,
        result.is_library ? "aar" : result.aab ? "aab" : "apk",
        result.apk_path);
      ccb_json_field_int(&s, &first, "steps_run", result.steps_run);
      ccb_json_field_int(&s, &first, "steps_skipped", result.steps_skipped);
      ccb_json_field_bool(&s, &first, "up_to_date", result.up_to_date);
      // Machine-readable build summary (Phase 1): per-task state,
      // duration, and skip flag, in plan order.
      if (result.task_summary != NULL) {
        ccb_json_field_raw(&s, &first, "tasks", result.task_summary);
      }
      // Profile table (--profile): same rows as the human table,
      // as a JSON array (see docs/profiler.md).
      if (result.profile_json != NULL) {
        ccb_json_field_raw(&s, &first, "profile",
          result.profile_json);
      }
      ccb_str_append(&s, "}");
      printf("%s\n", s.buf);
      ccb_str_free(&s);
    } else if (result.up_to_date) {
      printf("up to date: %s\n", result.apk_path);
    } else {
      printf("built %s\n", result.apk_path);
    }
    if (!a->json && result.profile_text != NULL) {
      fputs(result.profile_text, stdout);
    }
  }
  ccb_build_result_free(&result);
  ccb_diag_list_free(&diags);
  return 0;
}

// `ccb graph`: print the build plan — the task graph in execution
// order with each task's dependencies, inputs, and outputs — without
// building anything. Human table by default, one build_plan JSON
// object with --json. --aab shows the AAB plan (package-aab, no
// align). With --affected INPUT, list the tasks that input
// invalidates instead (human list, or one affected JSON object
// with --json). The config is loaded read-only; no SDK resolution
// happens, so this works without a toolchain installed.
int ccb_cmd_graph(ccb_args *a) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = ccb_load_config_or_die(a, &diags);
  if (cfg == NULL) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_graph *g = ccb_pipeline_graph_build(cfg, a->aab, &diags);
  if (g == NULL) {
    ccb_print_diags(a, &diags);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_status rc;
  if (a->graph_affected != NULL) {
    // Declared file inputs are project-root-resolved absolute
    // paths; a relative --affected path is resolved against the
    // project root when it names a declared input that way.
    // Logical names ("dex", "project-model") and env var names
    // pass through unchanged.
    const char *changed = a->graph_affected;
    char *resolved = NULL;
    if (!ccb_graph_has_input(g, changed) && changed[0] != '/' &&
        cfg->project_root != NULL) {
      resolved = ccb_path_join(cfg->project_root, changed);
      if (ccb_graph_has_input(g, resolved)) {
        changed = resolved;
      }
    }
    if (a->json) {
      rc = ccb_graph_emit_affected_json(g, changed, stdout);
    } else {
      rc = ccb_graph_emit_affected_human(g, changed, stdout);
    }
    free(resolved);
  } else if (a->json) {
    rc = ccb_graph_emit_plan_json(g, stdout);
  } else {
    rc = ccb_graph_emit_plan_human(g, stdout);
  }
  ccb_graph_free(g);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  return rc == CCB_OK ? 0 : 2;
}

// `ccb deps [--why COORD]`: resolved dependency tree, conflicts, and
// heaviest dependency. Cache-only: fails with CCB-E3021 when the
// project was never prefetched (`ccb setup` first). --json is not
// supported yet (the JSON form lands with the MCP server, Phase I).
int ccb_cmd_deps(ccb_args *a) {
  ccb_diag_list diags;
  ccb_config *cfg = NULL;
  ccb_status rc = CCB_OK;
  int code = 0;
  ccb_diag_list_init(&diags);
  if (a->json) {
    fprintf(stderr, "error: ccb deps --json is not supported yet\n");
    ccb_diag_list_free(&diags);
    return 2;
  }
  cfg = ccb_load_config_or_die(a, &diags);
  if (cfg == NULL) {
    ccb_print_diags(a, &diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  rc = ccb_deps_run(cfg, a->deps_why, stdout, &diags);
  if (rc != CCB_OK) {
    ccb_print_diags(a, &diags);
  }
  code = ccb_exit_code(rc);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  return code;
}
