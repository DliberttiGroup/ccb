// ccb_maven_internal.h: shared internals for the ccb_maven.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_MAVEN_INTERNAL_H
#define CCB_MAVEN_INTERNAL_H

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_maven.h"
#include "ccb_net.h"
#include "ccb_str.h"
#include <ctype.h>

#define MV_GROW(arena, arr, count, cap, type) do { \
    if ((count) == (cap)) { \
      size_t mv_ncap = (cap) == 0 ? 8 : (cap) * 2; \
      type *mv_narr = ccb_arena_alloc((arena), mv_ncap * sizeof(type)); \
      if ((count) > 0) { \
        memcpy(mv_narr, (arr), (count) * sizeof(type)); \
      } \
      (arr) = mv_narr; \
      (cap) = mv_ncap; \
    } \
  } while (0)

#define MV_GOOGLE_MAVEN "https://dl.google.com/dl/android/maven2/"

#define MV_MAVEN_CENTRAL "https://repo.maven.apache.org/maven2/"

typedef struct {
  char *base;
  char *user; // NULL: no auth
  char *pass; // NULL when user is NULL
} mv_repo;

typedef struct {
  char *group;
  char *artifact;
  char *version; // NULL: every version of the artifact is excluded
} mv_excl;

typedef struct {
  char *group;
  char *artifact;
  char *version;
  char *scope;
  char *optional;
  char *classifier; // NULL: none declared (CCB fetches the base artifact)
  char *type; // NULL: Maven default (jar); only jar/aar/pom are honored
  // Per-dependency <exclusions>: group:artifact pairs (Maven
  // exclusions carry no version) that prune this dependency's
  // subtree. Parsed from <dependency><exclusions> in plain,
  // managed, and profile dependencies alike.
  mv_excl *excls;
  size_t excl_count;
  size_t excl_cap;
} mv_dep;

typedef struct {
  char *key;
  char *val;
} mv_prop;

typedef struct {
  char *id;
  int active_default;
  // <activation> forms, parsed here and evaluated at resolve time
  // (see mv_profile_auto_active). Every present form must match
  // for the profile to auto-activate; a profile with no forms
  // auto-activates only through <activeByDefault>.
  char *jdk; // <activation><jdk>: exact/prefix version or range
  // <activation><os>: every present child must match the host.
  char *os_name;
  char *os_family;
  char *os_arch;
  char *os_version;
  // <activation><property>: the name must be defined in the
  // environment, and equal to value when value is present.
  char *prop_name;
  char *prop_value; // NULL: any value activates
  // <activation><file>: paths relative to the project root (or
  // absolute as written); both must hold when present.
  char *file_exists;
  char *file_missing;
  mv_prop *props;
  size_t props_count;
  size_t props_cap;
  mv_dep *deps;
  size_t deps_count;
  size_t deps_cap;
  mv_dep *mgmt;
  size_t mgmt_count;
  size_t mgmt_cap;
} mv_profile;

typedef struct {
  char *packaging;
  char *group;
  char *artifact;
  char *version;
  char *parent_group;
  char *parent_artifact;
  char *parent_version;
  mv_prop *props;
  size_t props_count;
  size_t props_cap;
  mv_dep *deps;
  size_t deps_count;
  size_t deps_cap;
  mv_dep *mgmt;
  size_t mgmt_count;
  size_t mgmt_cap;
  mv_profile *profiles;
  size_t profiles_count;
  size_t profiles_cap;
} mv_pom;

typedef struct {
  ccb_arena *a;
  const char *p;
  const char *end;
  char stack[32][64];
  int depth;
  mv_pom *pom;
  mv_dep *cur;
  // Which list the open <dependency> belongs to: 0 plain
  // dependencies, 1 dependencyManagement, 2 profile dependencies,
  // 3 profile dependencyManagement.
  int cur_where;
  mv_profile *cur_profile;
  // The <exclusion> currently open inside the current dependency
  // (in_excl != 0), with its groupId/artifactId as parsed so far.
  mv_excl cur_excl;
  int in_excl;
  int failed;
} mv_parser;

typedef struct {
  int is_num; // 1: digit run, 0: qualifier string
  const char *text;
  size_t len;
} mv_vtok;

typedef struct {
  char *low; // NULL: unbounded below
  int low_inc;
  char *high; // NULL: unbounded above
  int high_inc;
} mv_range;

typedef struct {
  char *group;
  char *artifact;
  char *version;
  // Repository directory version: the declared version for a
  // snapshot (its timestamped files live under the -SNAPSHOT
  // directory), else the same as version.
  char *dir_version;
  int depth;
  // Per-edge exclusions inherited along the path that reached this
  // artifact: the union of the <exclusions> declared on each
  // dependency edge above it (plus the dependencyManagement
  // exclusions of the edge that produced it). They prune this
  // artifact's subtree, never the artifact itself, and never leak
  // to sibling branches: each queue item carries its own set.
  mv_excl *excls;
  size_t excl_count;
} mv_qitem;

typedef struct {
  char *key;
  char *version;
} mv_seen;

typedef struct {
  char *group;
  char *artifact;
  char *version;
  char *packaging;
  char *sha256;
} mv_lock_entry;

// ---------- PGP verification (ccb_maven_pgp.c) ----------
//
// One RSA public key: modulus and exponent as little-endian uint32
// limb arrays (arena-allocated), plus the keyid (low 64 bits of the
// v4 fingerprint) the signatures name.
typedef struct {
  uint32_t *n;
  size_t n_len;
  uint32_t *e;
  size_t e_len;
  uint64_t keyid;
} mv_pgp_key;

typedef struct {
  mv_pgp_key *keys;
  size_t count;
  size_t cap;
} mv_pgp_keyring;

// Load the trusted keys from an armored public-key file (one or
// more blocks). Returns NULL with *err_out set (arena string) when
// the file cannot be read or holds no usable RSA key.
mv_pgp_keyring *mv_pgp_load(ccb_arena *a, const char *path,
    char **err_out);
// Verify a downloaded artifact against its detached .asc
// signature, using any key in the ring. Returns 0 on success, -1
// with *err_out set (arena string: no signature, unsupported
// algorithm, no trusted key, or a bad signature).
int mv_pgp_verify(ccb_arena *a, mv_pgp_keyring *ring,
    const char *data_path, const char *asc_path, char **err_out);

#define MV_PARENT_MAX_DEPTH 10

typedef struct {
  ccb_arena *arena;
  const ccb_config *cfg;
  const char *cache;
  mv_repo *repos;
  size_t repos_count;
  int prefetch;
  int readonly;
  int verbose;
  mv_excl *excls;
  size_t excl_count;
  mv_qitem *queue;
  size_t qcount;
  size_t qcap;
  mv_seen *seen;
  size_t seen_count;
  size_t seen_cap;
  size_t res_aars_cap;
  size_t res_jars_cap;
  size_t res_entries_cap;
  // Profile ids from [deps] maven_profiles that matched a profile
  // in some resolved POM. A listed id that never matches is
  // diagnosed verbosely after the walk (usually a typo).
  char **matched_profiles;
  size_t matched_count;
  size_t matched_cap;
  // Lazily probed JDK version for <jdk> profile activation
  // ("17.0.20", or NULL when no java is available). jdk_probed
  // marks the probe done so a missing java is probed once per run.
  char *jdk_version;
  int jdk_probed;
  // Trusted PGP keys for artifact verification (NULL: PGP off,
  // checksums only). Loaded once per run from
  // [deps] maven_pgp_keys.
  mv_pgp_keyring *pgp;
  ccb_maven_result *out;
  ccb_diag_list *diags;
} mv_resolve;

void mv_diag(ccb_diag_list *diags, const char *code, const char *coord,
    const char *msg);
// Formatted diagnostic: the "maven <coord>: " prefix is built here,
// so call sites pass only the message text.
void mv_diagf(ccb_diag_list *diags, const char *code, const char *coord,
    const char *fmt, ...);
// ASCII whitespace, the one definition the trimmers and parsers share.
int mv_is_space(char ch);
// printf into arena memory: the single way to build short derived
// strings (coordinates, leaves, messages) without a ccb_str dance.
char *mv_arena_printf(ccb_arena *a, const char *fmt, ...);
// Repository/cache path: base + group-path + artifact + [version] +
// leaf, with either trailing part omitted when NULL. One builder
// covers cache files, metadata paths, and remote URLs alike.
char *mv_repo_path(ccb_arena *a, const char *base, const char *group,
    const char *artifact, const char *version, const char *leaf);
// Path with a suffix appended (".tmp", ".ccb-sha256", ".checksum").
char *mv_sibling(ccb_arena *a, const char *path, const char *suffix);
// Grow a malloc'd array: doubles the capacity, returns the new base.
void *mv_grow_array(void *arr, size_t *cap, size_t elem_size);
// Append a property, first occurrence wins; with replace != 0 an
// existing key's value is overwritten in place instead.
void mv_prop_put(ccb_arena *a, mv_prop **arr, size_t *count, size_t *cap,
    const char *key, const char *val, int replace);
// First entry whose raw group:artifact matches, or NULL. Entries
// with a NULL group or artifact never match.
mv_dep *mv_dep_find(mv_dep *arr, size_t count, const char *group,
    const char *artifact);
// Union an incoming entry's exclusions into an existing one.
// Maven merges exclusions when two declarations of the same
// group:artifact combine: the winning entry keeps its version and
// scope, but the other side's exclusions still apply.
void mv_dep_union_excls(ccb_arena *a, mv_dep *dst, const mv_dep *src);
// Append a dependency unless its raw group:artifact is already
// present (first occurrence wins; exclusions union into the
// existing entry, see mv_dep_union_excls).
void mv_dep_put_first_wins(ccb_arena *a, mv_dep **arr, size_t *count,
    size_t *cap, const mv_dep *dep);
// Replace the entry with the same raw group:artifact in place, or
// append when there is none.
void mv_dep_put_replace(ccb_arena *a, mv_dep **arr, size_t *count,
    size_t *cap, const mv_dep *dep);
// Append a profile unless its id is already present.
void mv_profile_put_first_wins(ccb_arena *a, mv_profile **arr,
    size_t *count, size_t *cap, const mv_profile *prof);
int mv_part_ok(const char *s, size_t n);
int ccb_maven_parse_coord(const char *s, char **group, char **artifact, char **version);
char *mv_group_path(ccb_arena *a, const char *group);
char *mv_coord_str(ccb_arena *a, const char *group, const char *artifact,
    const char *version);
mv_repo *mv_repos(ccb_arena *a, const ccb_config *cfg,
    size_t *count, ccb_diag_list *diags);
char *ccb_maven_cache_dir(void);
char *mv_cache_file(ccb_arena *a, const char *cache, const char *group,
    const char *artifact, const char *version, const char *leaf);
char *mv_leaf(ccb_arena *a, const char *artifact, const char *version,
    const char *ext);
char *mv_url(ccb_arena *a, const char *base, const char *group,
    const char *artifact, const char *version, const char *leaf);
int mv_verify_downloaded(ccb_arena *a, const char *tmp_path,
    const char *url, const char *user, const char *pass,
    char *sha256_hex);
void mv_write_sidecar(const char *final_path, const char *sha256_hex);
int mv_cache_file_ok(const char *final_path, int readonly);
char *mv_trim(char *s);
int mv_parse_pom(ccb_arena *a, const char *text, size_t len, mv_pom *pom);
char *mv_subst(ccb_arena *a, mv_pom *pom, const char *eff_group,
    const char *eff_artifact, const char *eff_version, const char *value,
    int *bad);
int mv_fetch(ccb_arena *a, const char *cache, mv_repo *repos,
    size_t repos_count, const char *group, const char *artifact,
    const char *version, const char *dir_version, const char *ext,
    int prefetch, int readonly, char **final_out,
    mv_pgp_keyring *pgp, char **pgp_detail_out);
int mv_version_cmp(const char *a, const char *b);
int mv_is_range_spec(const char *s);
int mv_is_snapshot_spec(const char *s);
int mv_parse_ranges(ccb_arena *a, const char *spec, mv_range **out,
    size_t *count);
int mv_version_in_ranges(const char *v, mv_range *ranges, size_t count);
// Evaluate a profile's <activation> forms against this run's host
// (JDK, OS, environment, project root). Returns 1 when the profile
// auto-activates, 0 when it stays inactive, -1 with a diagnostic
// on a malformed activation (a <jdk> range that does not parse).
// *why_out names the first failing condition (arena string) or is
// NULL when the profile has no conditions at all. <activeByDefault>
// applies only when the profile has no other conditions and no
// explicit profile list.
int mv_profile_auto_active(mv_resolve *r, mv_profile *prof,
    const char *coord, char **why_out);
char *mv_resolve_version_ctx(ccb_arena *a, const char *cache,
    mv_repo *repos, size_t repos_count, int prefetch, int readonly,
    ccb_diag_list *diags, const char *group, const char *artifact,
    const char *spec, char **dir_out);
ccb_status mv_fetch_fail(ccb_diag_list *diags, int rc,
    const char *coord, const char *what, const char *detail);
void ccb_maven_result_free(ccb_maven_result *r);
mv_excl *mv_exclusions(ccb_arena *a, const ccb_config *cfg,
    size_t *count);
int mv_lock_enforce(ccb_arena *a, const char *lock_path,
    const ccb_maven_result *resolved, ccb_diag_list *diags);
int mv_seed_queue(mv_resolve *r, const ccb_config *cfg);
int mv_resolve_one(mv_resolve *r, mv_qitem item, int walk,
    char **jar_out);

#endif // CCB_MAVEN_INTERNAL_H
