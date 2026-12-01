// ccb_cli_apk: `ccb apk <file>` command handler.
// Thin: argument check, inspect, format (text or JSON), exit code.
// Exit 0 clean, 1 defects found, 2 cannot read the file at all.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_json.h"
#include "ccb_apk.h"
#include "ccb_cli_internal.h"

// Share of total as a percentage (0 when the total is 0).
static double apk_share(uint64_t bytes, uint64_t total) {
  if (total == 0) {
    return 0.0;
  }
  return (double)bytes * 100.0 / (double)total;
}

// One breakdown bucket as a JSON object: {"bytes":N,"share":X.Y}.
static void apk_json_bucket(ccb_str *s, int *first, const char *key,
    uint64_t bytes, uint64_t total) {
  ccb_json_comma(s, first);
  ccb_str_appendf(s, "\"%s\":{\"bytes\":%llu,\"share\":%.1f}", key,
    (unsigned long long)bytes, apk_share(bytes, total));
}

// One string array as a JSON array.
static void apk_json_str_array(ccb_str *s, int *first, const char *key,
    char **items, size_t n) {
  ccb_json_comma(s, first);
  ccb_str_appendf(s, "\"%s\":[", key);
  for (size_t i = 0; i < n; i++) {
    if (i > 0) {
      ccb_str_append_c(s, ',');
    }
    ccb_json_escape(s, items[i]);
  }
  ccb_str_append_c(s, ']');
}

// One breakdown line: "  dex: 8000 bytes (64.8%)".
static void apk_print_bucket(const char *label, uint64_t bytes,
    uint64_t total) {
  printf("  %s: %llu bytes (%.1f%%)\n", label,
    (unsigned long long)bytes, apk_share(bytes, total));
}

// One "name, name, ..." list, or "none" when empty.
static void apk_print_names(const char *label, char **items,
    size_t n) {
  printf("  %s: ", label);
  if (n == 0) {
    printf("none\n");
    return;
  }
  for (size_t i = 0; i < n; i++) {
    if (i > 0) {
      printf(", ");
    }
    printf("%s", items[i]);
  }
  printf("\n");
}

static void apk_print_human(const ccb_apk_report *r) {
  printf("apk: %s (%llu bytes, %zu entries)\n", r->path,
    (unsigned long long)r->file_size, r->entries);
  apk_print_bucket("dex", r->dex_bytes, r->file_size);
  apk_print_bucket("resources", r->res_bytes, r->file_size);
  apk_print_bucket("native libs", r->lib_bytes, r->file_size);
  apk_print_bucket("assets", r->asset_bytes, r->file_size);
  apk_print_bucket("other", r->other_bytes, r->file_size);
  apk_print_bucket("zip overhead", r->overhead_bytes, r->file_size);
  if (r->has_manifest) {
    printf("  manifest: %s, minSdk ", r->package == NULL ? "(no package)"
      : r->package);
    if (r->min_sdk < 0) {
      printf("?");
    } else {
      printf("%ld", r->min_sdk);
    }
    printf(", targetSdk ");
    if (r->target_sdk < 0) {
      printf("?");
    } else {
      printf("%ld", r->target_sdk);
    }
    printf("\n");
  } else {
    printf("  manifest: missing or unreadable\n");
  }
  apk_print_names("permissions", r->permissions, r->npermissions);
  printf("  signature: ");
  if (r->signed_v1 || r->signed_v2 || r->signed_v3) {
    printf("signed (");
    int first = 1;
    if (r->signed_v1) {
      printf("v1");
      first = 0;
    }
    if (r->signed_v2) {
      printf("%sv2", first ? "" : "+");
      first = 0;
    }
    if (r->signed_v3) {
      printf("%sv3", first ? "" : "+");
    }
    printf(")");
    if (r->signer != NULL) {
      printf(", signer %s", r->signer);
    }
    printf("\n");
  } else {
    printf("unsigned\n");
  }
  printf("  alignment: 16KB page size, %zu native libs, %zu misaligned\n",
    r->lib_count, r->nmisaligned);
  if (r->nmisaligned > 0) {
    apk_print_names("misaligned libs", r->misaligned, r->nmisaligned);
  }
  if (r->dex_error != NULL) {
    printf("  dex: error: %s\n", r->dex_error);
  } else {
    printf("  dex: %zu files, %zu missing classes\n", r->dex_count,
      r->ndex_missing);
    if (r->ndex_missing > 0) {
      apk_print_names("missing classes", r->dex_missing,
        r->ndex_missing);
    }
  }
  apk_print_names("duplicates", r->duplicates, r->nduplicates);
  if (r->noversized == 0) {
    printf("  oversized assets: none\n");
  } else {
    printf("  oversized assets:\n");
    for (size_t i = 0; i < r->noversized; i++) {
      printf("    %s (%llu bytes)\n", r->oversized[i].name,
        (unsigned long long)r->oversized[i].bytes);
    }
  }
}

static void apk_print_json(const ccb_apk_report *r) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append_c(&s, '{');
  int first = 1;
  ccb_json_field_str(&s, &first, "event", "apk");
  ccb_json_field_str(&s, &first, "file", r->path);
  ccb_json_field_int(&s, &first, "size", (long)r->file_size);
  ccb_json_field_int(&s, &first, "entries", (long)r->entries);
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"breakdown\":{");
  int bfirst = 1;
  apk_json_bucket(&s, &bfirst, "dex", r->dex_bytes, r->file_size);
  apk_json_bucket(&s, &bfirst, "resources", r->res_bytes, r->file_size);
  apk_json_bucket(&s, &bfirst, "native_libs", r->lib_bytes, r->file_size);
  apk_json_bucket(&s, &bfirst, "assets", r->asset_bytes, r->file_size);
  apk_json_bucket(&s, &bfirst, "other", r->other_bytes, r->file_size);
  apk_json_bucket(&s, &bfirst, "zip_overhead", r->overhead_bytes,
    r->file_size);
  ccb_str_append_c(&s, '}');
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"manifest\":{");
  int mfirst = 1;
  ccb_json_field_bool(&s, &mfirst, "present", r->has_manifest);
  ccb_json_field_str(&s, &mfirst, "package", r->package);
  ccb_json_field_int(&s, &mfirst, "min_sdk", r->min_sdk);
  ccb_json_field_int(&s, &mfirst, "target_sdk", r->target_sdk);
  apk_json_str_array(&s, &mfirst, "permissions", r->permissions,
    r->npermissions);
  ccb_str_append_c(&s, '}');
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"signature\":{");
  int sfirst = 1;
  ccb_json_field_bool(&s, &sfirst, "signed",
    r->signed_v1 || r->signed_v2 || r->signed_v3);
  ccb_json_field_bool(&s, &sfirst, "v1", r->signed_v1);
  ccb_json_field_bool(&s, &sfirst, "v2", r->signed_v2);
  ccb_json_field_bool(&s, &sfirst, "v3", r->signed_v3);
  ccb_json_field_str(&s, &sfirst, "signer", r->signer);
  ccb_str_append_c(&s, '}');
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"alignment\":{");
  int afirst = 1;
  ccb_json_field_int(&s, &afirst, "page_size", CCB_APK_PAGE_SIZE);
  apk_json_str_array(&s, &afirst, "misaligned", r->misaligned,
    r->nmisaligned);
  ccb_str_append_c(&s, '}');
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"dex\":{");
  int dfirst = 1;
  ccb_json_field_int(&s, &dfirst, "files", (long)r->dex_count);
  apk_json_str_array(&s, &dfirst, "missing", r->dex_missing,
    r->ndex_missing);
  ccb_json_field_str(&s, &dfirst, "error", r->dex_error);
  ccb_str_append_c(&s, '}');
  apk_json_str_array(&s, &first, "duplicates", r->duplicates,
    r->nduplicates);
  ccb_json_comma(&s, &first);
  ccb_str_append(&s, "\"oversized_assets\":[");
  for (size_t i = 0; i < r->noversized; i++) {
    int ofirst = 1;
    if (i > 0) {
      ccb_str_append_c(&s, ',');
    }
    ccb_str_append_c(&s, '{');
    ccb_json_field_str(&s, &ofirst, "name", r->oversized[i].name);
    ccb_json_field_int(&s, &ofirst, "bytes",
      (long)r->oversized[i].bytes);
    ccb_str_append_c(&s, '}');
  }
  ccb_str_append_c(&s, ']');
  ccb_str_append(&s, "}\n");
  fputs(s.buf, stdout);
  ccb_str_free(&s);
}

int ccb_cmd_apk(ccb_args *a) {
  ccb_apk_report *r = NULL;
  char *err = NULL;
  int rc = 0;
  if (a->positional == NULL) {
    fprintf(stderr, "error: apk needs an APK file\n");
    return 2;
  }
  if (ccb_apk_inspect(a->positional, &r, &err) != CCB_OK) {
    fprintf(stderr, "error: %s\n", err != NULL ? err : "cannot inspect APK");
    free(err);
    return 2;
  }
  if (a->json) {
    apk_print_json(r);
  } else {
    apk_print_human(r);
  }
  rc = ccb_apk_has_defect(r) ? 1 : 0;
  ccb_apk_report_free(r);
  return rc;
}
