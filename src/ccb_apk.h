// ccb_apk: APK doctor (`ccb apk <file>`).
//
// Reads one APK (a ZIP) and reports size breakdown, manifest facts,
// signature status, 16KB page alignment of native libs, dex health,
// duplicate entries, and oversized assets. Prints nothing: the CLI
// formats the report as text or JSON.
//
// Reuses ccb_zip (listing + entry reads), ccb_dexcheck (missing
// classes over the dex entries, in memory), and the ZIP-magic rule
// from the sign step (a non-empty ZIP starting with PK\x03\x04).
// The binary-XML manifest parser and the signing-block /
// certificate readers live here: no other module parses AXML or DER.
//
// Size breakdown is by compressed (on-disk) bytes; the buckets plus
// zip overhead sum to the file size exactly. A bucket holds the
// compressed bytes of its entries:
//   dex: classes*.dex; resources: res/, resources.arsc,
//     AndroidManifest.xml; native libs: lib/; assets: assets/;
//     other: everything else (META-INF/, ...).
// zip overhead is the rest: local headers, central directory,
// EOCD, and the APK Signing Block when present.
//
// A report is defective (exit 1 for the CLI) when the manifest is
// missing or unreadable, a dex entry is malformed, a dex class is
// missing, a native lib is misaligned or compressed, or an entry
// name repeats. An unsigned APK is reported, not defective: signing
// is the release step's job, and an unsigned APK is still
// inspectable.
#ifndef CCB_APK_H
#define CCB_APK_H

#include "ccb_common.h"

// 16KB page size: the alignment native libs need for direct
// loading (Android 15+ 16KB devices). One constant, one place.
#define CCB_APK_PAGE_SIZE 16384

// Oversized-asset threshold: assets larger than 1 MiB are listed
// individually.
#define CCB_APK_BIG_ASSET (1024u * 1024u)

typedef struct {
  char *name; // entry name, owned
  uint64_t bytes; // uncompressed size
} ccb_apk_big;

typedef struct {
  char *path; // inspected file, owned
  uint64_t file_size;
  size_t entries;
  // Compressed bytes per bucket; buckets + overhead == file_size.
  uint64_t dex_bytes;
  uint64_t res_bytes;
  uint64_t lib_bytes;
  uint64_t asset_bytes;
  uint64_t other_bytes;
  uint64_t overhead_bytes;
  size_t dex_count;
  size_t res_count;
  size_t lib_count;
  size_t asset_count;
  size_t other_count;
  // Manifest (binary XML). has_manifest is false when the entry is
  // absent or unparseable; package is NULL then, sdk fields are -1.
  int has_manifest;
  char *package;
  long min_sdk;
  long target_sdk;
  char **permissions;
  size_t npermissions;
  size_t permissions_cap; // growth cap, internal
  // Signature: v1 is META-INF JAR signing, v2/v3 the APK Signing
  // Block ids. signer is the v1 certificate subject CN, or NULL
  // when no certificate could be read.
  int signed_v1;
  int signed_v2;
  int signed_v3;
  char *signer;
  // Native libs whose data does not start on a 16KB boundary
  // (compressed libs included: they cannot be page-aligned).
  char **misaligned;
  size_t nmisaligned;
  size_t misaligned_cap; // growth cap, internal
  // Dex health over all classes*.dex entries, merged: a class
  // defined in any dex satisfies a reference from any other.
  // dex_error names the first unreadable or malformed dex entry.
  char **dex_missing;
  size_t ndex_missing;
  char *dex_error;
  // Entry names that appear more than once in the central
  // directory, as "name (N)".
  char **duplicates;
  size_t nduplicates;
  size_t duplicates_cap; // growth cap, internal
  // assets/ entries over CCB_APK_BIG_ASSET.
  ccb_apk_big *oversized;
  size_t noversized;
  size_t oversized_cap; // growth cap, internal
} ccb_apk_report;

// Inspect path. On success returns CCB_OK with *out set (free with
// ccb_apk_report_free). When the file is missing or not a ZIP,
// returns CCB_ERR_IO with *err_out set to a malloc'd message.
ccb_status ccb_apk_inspect(const char *path, ccb_apk_report **out,
    char **err_out);

void ccb_apk_report_free(ccb_apk_report *r);

// True when the report carries a defect: no usable manifest, a dex
// error, a missing dex class, a misaligned native lib, or a
// duplicate entry name.
int ccb_apk_has_defect(const ccb_apk_report *r);

#endif
