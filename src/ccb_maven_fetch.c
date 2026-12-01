// ccb_maven_fetch: artifact/metadata fetching + Maven version ranges.
// Split from ccb_maven.c: downloads, maven-metadata.xml, and the
// range/snapshot version resolution context live here.

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_maven.h"
#include "ccb_net.h"
#include "ccb_str.h"
#include <ctype.h>
#include "ccb_maven_internal.h"

// ---------- fetching ----------

static char *mv_cache_dir_for(ccb_arena *a, const char *cache, const char *group,
    const char *artifact, const char *version) {
  return mv_repo_path(a, cache, group, artifact, version, NULL);
}

static int mv_verify_pgp(ccb_arena *a, mv_pgp_keyring *pgp,
    const char *final_path, mv_repo *repos, size_t repos_count,
    const char *group, const char *artifact, const char *dir_version,
    const char *leaf, int served, int prefetch, char **detail_out);

// Fetch one repository file into the cache.
// Returns 0 (usable, *final_out set), 1 (not found anywhere),
// 2 (checksum mismatch), 3 (cached file corrupt), 4 (cache-only
// miss), 5 (cannot store the download), 6 (PGP verification
// failed; *pgp_detail_out names the reason when non-NULL).
// prefetch != 0 may download; prefetch == 0 never touches the
// network. When pgp is not NULL, aar/jar artifacts are verified
// against their .asc signature (POMs are not: their integrity is
// the published checksum plus the lockfile hash).
int mv_fetch(ccb_arena *a, const char *cache, mv_repo *repos,
    size_t repos_count, const char *group, const char *artifact,
    const char *version, const char *dir_version, const char *ext,
    int prefetch, int readonly, char **final_out,
    mv_pgp_keyring *pgp, char **pgp_detail_out) {
  char *leaf = mv_leaf(a, artifact, version, ext);
  char *final_path = mv_cache_file(a, cache, group, artifact, version, leaf);
  int need_download = 0;
  if (ccb_path_exists(final_path)) {
    if (!mv_cache_file_ok(final_path, readonly)) {
      if (!prefetch) {
        return 3;
      }
      remove(final_path);
      remove(mv_sibling(a, final_path, ".ccb-sha256"));
      need_download = 1;
    }
  } else if (!prefetch) {
    return 4;
  } else {
    need_download = 1;
  }
  int downloaded = 0;
  int served = -1;
  if (need_download) {
    char *dir = mv_cache_dir_for(a, cache, group, artifact, version);
    if (ccb_mkdir_p(dir) != CCB_OK) {
      return 5;
    }
    char *tmp = mv_sibling(a, final_path, ".tmp");
    for (size_t i = 0; i < repos_count; i++) {
      // The remote directory is the declared version: a snapshot's
      // timestamped files live under its -SNAPSHOT directory, while
      // the leaf and the cache path use the concrete version.
      char *url = mv_url(a, repos[i].base, group, artifact, dir_version,
        leaf);
      if (ccb_net_download_auth(url, tmp, repos[i].user, repos[i].pass) != 0) {
        remove(tmp);
        continue;
      }
      char sha256_hex[65];
      int vr = mv_verify_downloaded(a, tmp, url, repos[i].user,
        repos[i].pass, sha256_hex);
      if (vr != 0) {
        remove(tmp);
        return 2;
      }
      if (rename(tmp, final_path) != 0) {
        remove(tmp);
        return 5;
      }
      mv_write_sidecar(final_path, sha256_hex);
      downloaded = 1;
      served = (int)i;
      break;
    }
    if (!downloaded) {
      return 1;
    }
  }
  if (pgp != NULL &&
      (strcmp(ext, "aar") == 0 || strcmp(ext, "jar") == 0)) {
    if (mv_verify_pgp(a, pgp, final_path, repos, repos_count, group,
        artifact, dir_version, leaf, served, prefetch,
        pgp_detail_out) != 0) {
      // A freshly downloaded artifact that fails verification
      // never sits in the cache; a cache hit stays put (the next
      // setup re-downloads it) and keeps failing until then.
      if (downloaded) {
        remove(final_path);
        remove(mv_sibling(a, final_path, ".ccb-sha256"));
      }
      return 6;
    }
  }
  *final_out = final_path;
  return 0;
}

// Download one repo's .asc for an artifact leaf into tmp_path.
// Returns 0 on success.
static int mv_download_asc(ccb_arena *a, mv_repo *repo,
    const char *group, const char *artifact, const char *dir_version,
    const char *leaf, const char *tmp_path) {
  char *url = mv_arena_printf(a, "%s.asc",
    mv_url(a, repo->base, group, artifact, dir_version, leaf));
  return ccb_net_download_auth(url, tmp_path, repo->user, repo->pass);
}

// Download the .asc for an artifact leaf from the repo that served
// the artifact first, then the rest in order. Returns 1 when a
// download succeeded (tmp_path holds it), 0 otherwise.
static int mv_fetch_asc_fresh(ccb_arena *a, mv_repo *repos,
    size_t repos_count, const char *group, const char *artifact,
    const char *dir_version, const char *leaf, int served,
    const char *tmp_path) {
  if (served >= 0 && mv_download_asc(a, &repos[served], group, artifact,
      dir_version, leaf, tmp_path) == 0) {
    return 1;
  }
  for (size_t i = 0; i < repos_count; i++) {
    if ((int)i == served) {
      continue;
    }
    if (mv_download_asc(a, &repos[i], group, artifact, dir_version,
        leaf, tmp_path) == 0) {
      return 1;
    }
  }
  return 0;
}

// Verify a cached or freshly downloaded artifact against its
// detached .asc signature. Prefetch re-downloads the .asc fresh;
// when no repo serves one, a cached .asc is reused, mirroring the
// metadata fallback. Cache-only mode uses the cached .asc, failing
// when there is none. Returns 0 on success, -1 with *detail_out
// set (when non-NULL).
static int mv_verify_pgp(ccb_arena *a, mv_pgp_keyring *pgp,
    const char *final_path, mv_repo *repos, size_t repos_count,
    const char *group, const char *artifact, const char *dir_version,
    const char *leaf, int served, int prefetch, char **detail_out) {
  char *asc_path = mv_sibling(a, final_path, ".asc");
  if (prefetch) {
    char *tmp = mv_sibling(a, asc_path, ".tmp");
    int got = mv_fetch_asc_fresh(a, repos, repos_count, group, artifact,
      dir_version, leaf, served, tmp);
    if (got) {
      if (rename(tmp, asc_path) != 0) {
        remove(tmp);
        if (detail_out != NULL) {
          *detail_out = mv_arena_printf(a,
            "downloaded .asc signature cannot be stored in the local cache");
        }
        return -1;
      }
    } else {
      remove(tmp);
      if (!ccb_path_exists(asc_path)) {
        if (detail_out != NULL) {
          *detail_out = mv_arena_printf(a,
            "no .asc signature published for %s:%s; the artifact cannot be PGP-verified (remove [deps] maven_pgp_keys to fall back to checksums)",
            group, artifact);
        }
        return -1;
      }
    }
  } else if (!ccb_path_exists(asc_path)) {
    if (detail_out != NULL) {
      *detail_out = mv_arena_printf(a,
        "signature is not in the local cache; run `ccb setup` to prefetch it");
    }
    return -1;
  }
  return mv_pgp_verify(a, pgp, final_path, asc_path, detail_out);
}

// ---------- version metadata, ranges, snapshots ----------
//
// Version specs beyond an exact version resolve through
// maven-metadata.xml: artifact-level metadata lists every published
// version plus <latest>/<release>; snapshot metadata under a
// -SNAPSHOT version directory carries the timestamp/buildNumber of
// the newest snapshot build. Prefetch (setup) always re-downloads
// metadata fresh, so ranges and snapshots float; cache-only builds
// use the cached copy, so a build never downloads and a range pins
// to whatever setup last resolved (the lockfile records the concrete
// version). A range or snapshot that resolves to a concrete version
// behaves exactly like an exact version from there on: cache layout,
// checksums, and the lockfile all key on the concrete version.

// Find one <tag>...</tag> at or after `from`: *content_start/end
// bracket the inner text. Returns 0 when the tag is absent or
// unterminated. The tag text is matched literally (metadata files
// are machine-generated, never namespaced).
static int mv_xml_find(const char *text, size_t len, const char *tag,
    const char *from, const char **content_start,
    const char **content_end) {
  char open[64];
  char close[64];
  int on = snprintf(open, sizeof(open), "<%s>", tag);
  int cn = snprintf(close, sizeof(close), "</%s>", tag);
  if (on < 0 || cn < 0 || (size_t)on >= sizeof(open) ||
      (size_t)cn >= sizeof(close)) {
    return 0;
  }
  const char *end = text + len;
  for (const char *p = from; p + (size_t)on <= end; p++) {
    if (memcmp(p, open, (size_t)on) != 0) {
      continue;
    }
    const char *start = p + on;
    for (const char *q = start; q + (size_t)cn <= end; q++) {
      if (memcmp(q, close, (size_t)cn) == 0) {
        *content_start = start;
        *content_end = q;
        return 1;
      }
    }
    return 0;
  }
  return 0;
}

// Text of the first <tag>...</tag> in an XML document, trimmed, as
// an arena string; NULL when the tag is absent or empty.
static char *mv_xml_tag(ccb_arena *a, const char *text, size_t len,
    const char *tag) {
  const char *start = NULL;
  const char *stop = NULL;
  if (!mv_xml_find(text, len, tag, text, &start, &stop) || stop <= start) {
    return NULL;
  }
  char *raw = ccb_arena_strndup(a, start, (size_t)(stop - start));
  char *trimmed = mv_trim(raw);
  return trimmed[0] != '\0' ? trimmed : NULL;
}

// Every <tag>...</tag> text in a document, in order (arena strings).
static void mv_xml_tag_all(ccb_arena *a, const char *text, size_t len,
    const char *tag, char ***out, size_t *count) {
  char **vals = NULL;
  size_t n = 0;
  size_t cap = 0;
  const char *p = text;
  const char *start = NULL;
  const char *stop = NULL;
  while (mv_xml_find(text, len, tag, p, &start, &stop)) {
    if (stop > start) {
      char *raw = ccb_arena_strndup(a, start, (size_t)(stop - start));
      char *trimmed = mv_trim(raw);
      if (trimmed[0] != '\0') {
        MV_GROW(a, vals, n, cap, char *);
        vals[n++] = trimmed;
      }
    }
    p = stop + strlen(tag) + 3; // past "</tag>"
  }
  *out = vals;
  *count = n;
}

static char *mv_metadata_path(ccb_arena *a, const char *cache,
    const char *group, const char *artifact, const char *version) {
  return mv_repo_path(a, cache, group, artifact, version,
    "maven-metadata.xml");
}

static char *mv_metadata_url(ccb_arena *a, const char *base,
    const char *group, const char *artifact, const char *version) {
  return mv_repo_path(a, base, group, artifact, version,
    "maven-metadata.xml");
}

// Fetch maven-metadata.xml for an artifact (version == NULL) or for
// a snapshot version directory. Return codes mirror mv_fetch: 0
// usable (*path_out set), 1 not found anywhere, 3 cached file
// corrupt, 4 cache-only miss, 5 cannot store. Prefetch always
// re-downloads fresh (ranges and snapshots float at setup time);
// cache-only never touches the network. When every repository fails
// to serve fresh metadata during prefetch, the cached copy is
// reused when it exists and its recorded checksum still verifies,
// so setup still works offline for ranges and snapshots it already
// resolved; a cached copy that fails its checksum reports 3.
static int mv_fetch_metadata(ccb_arena *a, const char *cache,
    mv_repo *repos, size_t repos_count, const char *group,
    const char *artifact, const char *version, int prefetch,
    int readonly, char **path_out) {
  char *final_path = mv_metadata_path(a, cache, group, artifact, version);
  if (!prefetch) {
    if (!ccb_path_exists(final_path)) {
      return 4;
    }
    if (!mv_cache_file_ok(final_path, readonly)) {
      return 3;
    }
    *path_out = final_path;
    return 0;
  }
  char *dir = ccb_dirname(final_path);
  if (ccb_mkdir_p(dir) != CCB_OK) {
    free(dir);
    return 5;
  }
  free(dir);
  char *tmp = mv_sibling(a, final_path, ".tmp");
  for (size_t i = 0; i < repos_count; i++) {
    char *url = mv_metadata_url(a, repos[i].base, group, artifact,
      version);
    if (ccb_net_download_auth(url, tmp, repos[i].user,
        repos[i].pass) != 0) {
      remove(tmp);
      continue;
    }
    char hex[65];
    if (ccb_sha256_file(tmp, hex) != CCB_OK) {
      remove(tmp);
      return 5;
    }
    if (rename(tmp, final_path) != 0) {
      remove(tmp);
      return 5;
    }
    mv_write_sidecar(final_path, hex);
    *path_out = final_path;
    return 0;
  }
  // Every repository failed to serve fresh metadata: fall back to
  // the cached copy when one exists and its recorded checksum still
  // verifies. A cached copy that fails its checksum reports
  // corrupt (3) instead of missing (1).
  if (ccb_path_exists(final_path)) {
    if (mv_cache_file_ok(final_path, readonly)) {
      *path_out = final_path;
      return 0;
    }
    return 3;
  }
  return 1;
}

// ---------- version ranges ----------

// Parse a range spec ("[1.0,2.0)", "[1.0]", "[1.0,)", "(,2.0]",
// "[1.0,2.0),[3.0,4.0)") into arena ranges. Returns 0 on success,
// -1 on malformed input.
int mv_parse_ranges(ccb_arena *a, const char *spec,
    mv_range **out, size_t *count) {
  mv_range *ranges = NULL;
  size_t n = 0;
  size_t cap = 0;
  const char *p = spec;
  while (*p != '\0') {
    while (*p == ' ' || *p == ',') {
      p++;
    }
    if (*p == '\0') {
      break;
    }
    if (*p != '[' && *p != '(') {
      return -1;
    }
    int low_inc = *p == '[';
    p++;
    const char *close = p;
    while (*close != '\0' && *close != ']' && *close != ')') {
      close++;
    }
    if (*close == '\0') {
      return -1;
    }
    int high_inc = *close == ']';
    const char *comma = memchr(p, ',', (size_t)(close - p));
    char *low = NULL;
    char *high = NULL;
    if (comma == NULL) {
      // "[1.0]": exactly one version.
      char *v = ccb_arena_strndup(a, p, (size_t)(close - p));
      char *t = mv_trim(v);
      if (t[0] == '\0' || !low_inc || !high_inc) {
        return -1;
      }
      low = t;
      high = t;
    } else {
      char *l = ccb_arena_strndup(a, p, (size_t)(comma - p));
      char *h = ccb_arena_strndup(a, comma + 1,
        (size_t)(close - (comma + 1)));
      char *lt = mv_trim(l);
      char *ht = mv_trim(h);
      if (lt[0] != '\0') {
        low = lt;
      }
      if (ht[0] != '\0') {
        high = ht;
      }
    }
    MV_GROW(a, ranges, n, cap, mv_range);
    ranges[n].low = low;
    ranges[n].low_inc = low_inc;
    ranges[n].high = high;
    ranges[n].high_inc = high_inc;
    n++;
    p = close + 1;
  }
  if (n == 0) {
    return -1;
  }
  *out = ranges;
  *count = n;
  return 0;
}

int mv_version_in_ranges(const char *v, mv_range *ranges,
    size_t count) {
  for (size_t i = 0; i < count; i++) {
    int ok = 1;
    if (ranges[i].low != NULL) {
      int c = mv_version_cmp(v, ranges[i].low);
      if (c < 0 || (c == 0 && !ranges[i].low_inc)) {
        ok = 0;
      }
    }
    if (ok && ranges[i].high != NULL) {
      int c = mv_version_cmp(v, ranges[i].high);
      if (c > 0 || (c == 0 && !ranges[i].high_inc)) {
        ok = 0;
      }
    }
    if (ok) {
      return 1;
    }
  }
  return 0;
}

int mv_is_range_spec(const char *s) {
  return s[0] == '[' || s[0] == '(';
}

int mv_is_snapshot_spec(const char *s) {
  size_t n = strlen(s);
  return n >= 9 && memcmp(s + n - 9, "-SNAPSHOT", 9) == 0;
}

// A snapshot timestamp/buildNumber is digits and dots only, so it
// can never smuggle a path separator into a cache path or URL.
static int mv_snapshot_part_ok(const char *s) {
  if (s[0] == '\0') {
    return 0;
  }
  for (const char *p = s; *p != '\0'; p++) {
    if (!(*p >= '0' && *p <= '9') && *p != '.') {
      return 0;
    }
  }
  return 1;
}

// Read a fetched metadata file. Returns 1 on success, 0 with a
// diagnostic naming the metadata kind ("snapshot metadata" or
// "maven metadata").
static int mv_read_metadata(ccb_diag_list *diags, const char *coord,
    const char *what, const char *meta_path, char **text, size_t *len) {
  if (ccb_read_file(meta_path, text, len) == CCB_OK) {
    return 1;
  }
  mv_diagf(diags, "CCB-E3019", coord, "cached %s cannot be read", what);
  return 0;
}

// A -SNAPSHOT spec resolves through the snapshot metadata to the
// newest timestamped build: "1.0-SNAPSHOT" + timestamp + buildNumber.
static char *mv_resolve_snapshot(ccb_arena *a, const char *cache,
    mv_repo *repos, size_t repos_count, int prefetch, int readonly,
    ccb_diag_list *diags, const char *group, const char *artifact,
    const char *spec) {
  char *coord = mv_coord_str(a, group, artifact, spec);
  char *meta_path = NULL;
  int rc = mv_fetch_metadata(a, cache, repos, repos_count, group,
    artifact, spec, prefetch, readonly, &meta_path);
  if (rc != 0) {
    mv_fetch_fail(diags, rc, coord, "snapshot metadata", NULL);
    return NULL;
  }
  char *text = NULL;
  size_t len = 0;
  if (!mv_read_metadata(diags, coord, "snapshot metadata", meta_path,
      &text, &len)) {
    return NULL;
  }
  char *ts = mv_xml_tag(a, text, len, "timestamp");
  char *bn = mv_xml_tag(a, text, len, "buildNumber");
  free(text);
  if (ts == NULL || bn == NULL || !mv_snapshot_part_ok(ts) ||
      !mv_snapshot_part_ok(bn)) {
    mv_diag(diags, "CCB-E3019", coord,
      "snapshot metadata has no usable timestamp/buildNumber");
    return NULL;
  }
  return mv_arena_printf(a, "%.*s-%s-%s", (int)(strlen(spec) - 9), spec,
    ts, bn);
}

// LATEST and RELEASE read <latest>/<release> from the artifact
// metadata; a range picks the highest published version inside it.
static char *mv_resolve_from_metadata(ccb_arena *a, const char *cache,
    mv_repo *repos, size_t repos_count, int prefetch, int readonly,
    ccb_diag_list *diags, const char *group, const char *artifact,
    const char *spec) {
  char *coord = mv_coord_str(a, group, artifact, spec);
  char *meta_path = NULL;
  int rc = mv_fetch_metadata(a, cache, repos, repos_count, group,
    artifact, NULL, prefetch, readonly, &meta_path);
  if (rc != 0) {
    mv_fetch_fail(diags, rc, coord, "maven metadata", NULL);
    return NULL;
  }
  char *text = NULL;
  size_t len = 0;
  if (!mv_read_metadata(diags, coord, "maven metadata", meta_path,
      &text, &len)) {
    return NULL;
  }
  if (strcmp(spec, "LATEST") == 0 || strcmp(spec, "RELEASE") == 0) {
    const char *tag = strcmp(spec, "LATEST") == 0 ? "latest" : "release";
    char *v = mv_xml_tag(a, text, len, tag);
    free(text);
    if (v == NULL || !mv_part_ok(v, strlen(v))) {
      mv_diagf(diags, "CCB-E3019", coord,
        "maven metadata has no <%s> version", tag);
      return NULL;
    }
    return v;
  }
  mv_range *ranges = NULL;
  size_t ranges_count = 0;
  if (mv_parse_ranges(a, spec, &ranges, &ranges_count) != 0) {
    free(text);
    mv_diag(diags, "CCB-E3019", coord, "malformed version range");
    return NULL;
  }
  char **versions = NULL;
  size_t versions_count = 0;
  mv_xml_tag_all(a, text, len, "version", &versions, &versions_count);
  free(text);
  char *best = NULL;
  for (size_t i = 0; i < versions_count; i++) {
    if (!mv_part_ok(versions[i], strlen(versions[i]))) {
      continue;
    }
    if (mv_version_in_ranges(versions[i], ranges, ranges_count) &&
        (best == NULL ||
          mv_version_cmp(versions[i], best) > 0)) {
      best = versions[i];
    }
  }
  if (best == NULL) {
    mv_diagf(diags, "CCB-E3019", coord,
      "no published version of %s:%s matches range %s", group, artifact,
      spec);
    return NULL;
  }
  return best;
}

// Resolve a version spec to a concrete version (arena string), or
// NULL with a diagnostic. Exact versions pass through unchanged;
// ranges, LATEST, and RELEASE read the artifact-level metadata;
// -SNAPSHOT versions read the snapshot metadata and resolve to the
// newest timestamped build. A range, LATEST, or RELEASE that lands
// on a -SNAPSHOT version resolves through the snapshot metadata
// too: a literal "<artifact>-2.0-SNAPSHOT.jar" is never published,
// so fetching it 404s. *dir_out is the directory version the
// timestamped files live under: the -SNAPSHOT base for snapshots,
// else the concrete version.
char *mv_resolve_version_ctx(ccb_arena *a, const char *cache,
    mv_repo *repos, size_t repos_count, int prefetch, int readonly,
    ccb_diag_list *diags, const char *group, const char *artifact,
    const char *spec, char **dir_out) {
  if (!mv_is_range_spec(spec) && strcmp(spec, "LATEST") != 0 &&
      strcmp(spec, "RELEASE") != 0 && !mv_is_snapshot_spec(spec)) {
    *dir_out = ccb_arena_strdup(a, spec);
    return ccb_arena_strdup(a, spec);
  }
  if (mv_is_snapshot_spec(spec)) {
    *dir_out = ccb_arena_strdup(a, spec);
    return mv_resolve_snapshot(a, cache, repos, repos_count, prefetch,
      readonly, diags, group, artifact, spec);
  }
  char *best = mv_resolve_from_metadata(a, cache, repos, repos_count,
    prefetch, readonly, diags, group, artifact, spec);
  if (best == NULL) {
    return NULL;
  }
  if (mv_is_snapshot_spec(best)) {
    *dir_out = best;
    return mv_resolve_snapshot(a, cache, repos, repos_count, prefetch,
      readonly, diags, group, artifact, best);
  }
  *dir_out = best;
  return best;
}
