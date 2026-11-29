#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_analyze_internal.h"

// ccb_analyze_names: Android class-name matching for the analysis
// core. Screen and nav-target names arrive in many spellings
// (simple, qualified, ".Relative", with an Activity/Fragment
// suffix); these helpers collapse them to one comparison so flow,
// real-layout extraction, and the assembler agree on what names
// the same screen.

// Normalize an Android class name for comparison: strip a leading
// '.', strip the project package prefix + '.', then take the simple
// name (after the last '.').
char *an_normalize_class(const char *package, const char *name) {
  const char *s = NULL;
  const char *dot = NULL;
  size_t plen = 0;
  if (name == NULL) {
    return NULL;
  }
  s = name;
  if (s[0] == '.') {
    s++;
  }
  if (package != NULL && package[0] != '\0') {
    plen = strlen(package);
    if (strncmp(s, package, plen) == 0 && s[plen] == '.') {
      s += plen + 1;
    }
  }
  dot = strrchr(s, '.');
  if (dot != NULL) {
    s = dot + 1;
  }
  return ccb_xstrdup(s);
}

// Length of s without one trailing "Activity" or "Fragment", or the
// full length when it has neither. A bare "Activity" or "Fragment"
// is a name, not a suffix, so it is kept whole.
static size_t an_stripped_len(const char *s) {
  size_t n = strlen(s);
  if (n > 8 && strcmp(s + n - 8, "Activity") == 0) {
    return n - 8;
  }
  if (n > 8 && strcmp(s + n - 8, "Fragment") == 0) {
    return n - 8;
  }
  return n;
}

// True when two names denote the same screen: equal after
// normalization, or equal once one side's Activity/Fragment suffix
// is stripped.
int an_names_match(const char *package, const char *a, const char *b) {
  char *na = NULL;
  char *nb = NULL;
  size_t la = 0;
  size_t lb = 0;
  int match = 0;
  if (a == NULL || b == NULL) {
    return 0;
  }
  na = an_normalize_class(package, a);
  nb = an_normalize_class(package, b);
  if (na == NULL || nb == NULL) {
    free(na);
    free(nb);
    return 0;
  }
  la = strlen(na);
  lb = strlen(nb);
  match = strcmp(na, nb) == 0 ||
    (an_stripped_len(na) != la && an_stripped_len(na) == lb &&
      memcmp(na, nb, lb) == 0) ||
    (an_stripped_len(nb) != lb && an_stripped_len(nb) == la &&
      memcmp(na, nb, la) == 0);
  free(na);
  free(nb);
  return match;
}

// Find a screen by target name: an exact normalized match wins over
// a suffix match, so a "Detail" screen always beats a
// "DetailActivity" screen for target "Detail".
an_screen *an_screen_find(an_analysis *p, const char *target) {
  char *tnorm = NULL;
  size_t i = 0;
  if (p == NULL || target == NULL) {
    return NULL;
  }
  tnorm = an_normalize_class(p->package, target);
  if (tnorm == NULL) {
    return NULL;
  }
  for (i = 0; i < p->nscreens; i++) {
    char *norm = NULL;
    int eq = 0;
    if (p->screens[i]->name == NULL) {
      continue;
    }
    norm = an_normalize_class(p->package, p->screens[i]->name);
    eq = norm != NULL && strcmp(norm, tnorm) == 0;
    free(norm);
    if (eq) {
      free(tnorm);
      return p->screens[i];
    }
  }
  free(tnorm);
  for (i = 0; i < p->nscreens; i++) {
    if (p->screens[i]->name != NULL &&
        an_names_match(p->package, p->screens[i]->name, target)) {
      return p->screens[i];
    }
  }
  return NULL;
}

// True when a nav target names a manifest activity (normalized +
// suffix match, same as screens). Manifest activities are known
// targets, not screens: they exempt an edge from CCB-P1005 but
// never create a node.
int an_manifest_has(an_analysis *p, const char *target) {
  size_t i = 0;
  if (p == NULL || target == NULL) {
    return 0;
  }
  for (i = 0; i < p->nmanifest_activities; i++) {
    if (an_names_match(p->package, p->manifest_activities[i],
        target)) {
      return 1;
    }
  }
  return 0;
}
