// ccb_tui_style: semantic styles, SGR emission, colour quantising.
#include "ccb_tui_style.h"

ccb_tui_color_level ccb_tui_detect_color_level(void) {
  const char *no_color = getenv("NO_COLOR");
  const char *colorterm = getenv("COLORTERM");
  const char *term = getenv("TERM");
  if (no_color != NULL) {
    return CCB_TUI_LEVEL_NONE;
  }
  if (colorterm != NULL &&
      (strstr(colorterm, "truecolor") != NULL ||
       strstr(colorterm, "24bit") != NULL)) {
    return CCB_TUI_LEVEL_RGB;
  }
  if (term != NULL && strstr(term, "256color") != NULL) {
    return CCB_TUI_LEVEL_256;
  }
  if (term == NULL || strcmp(term, "dumb") == 0) {
    return CCB_TUI_LEVEL_NONE;
  }
  return CCB_TUI_LEVEL_16;
}

ccb_tui_style ccb_tui_style_default(void) {
  ccb_tui_style s;
  s.fg = ccb_tui_color_default();
  s.bg = ccb_tui_color_default();
  s.mods = 0;
  return s;
}

int ccb_tui_style_equal(ccb_tui_style a, ccb_tui_style b) {
  return a.mods == b.mods && ccb_tui_color_equal(a.fg, b.fg) &&
    ccb_tui_color_equal(a.bg, b.bg);
}

// Semantic styles as a table, indexed by ccb_tui_style_id.
// fg_ansi is the ANSI palette index, or -1 for default fg.
static const struct {
  uint16_t mods;
  int fg_ansi;
} tui_semantic_styles[CCB_TUI_STYLE_COUNT] = {
  [CCB_TUI_STYLE_DEFAULT] = { 0, -1 },
  [CCB_TUI_STYLE_BORDER] = { 0, -1 },
  [CCB_TUI_STYLE_TITLE] = { CCB_TUI_BOLD, -1 },
  [CCB_TUI_STYLE_SELECTED] = { CCB_TUI_REVERSE, -1 },
  [CCB_TUI_STYLE_ERROR] = { 0, 1 }, // red
  [CCB_TUI_STYLE_DIMMED] = { CCB_TUI_DIM, -1 },
};

ccb_tui_style ccb_tui_style_resolve(ccb_tui_style_id id) {
  ccb_tui_style s = ccb_tui_style_default();
  if (id < 0 || id >= CCB_TUI_STYLE_COUNT) {
    return s; // unknown id resolves to default
  }
  s.mods = tui_semantic_styles[id].mods;
  if (tui_semantic_styles[id].fg_ansi >= 0) {
    s.fg = ccb_tui_color_ansi(
      (unsigned)tui_semantic_styles[id].fg_ansi);
  }
  return s;
}

// The standard xterm 16-colour palette, for RGB->16 quantising.
static const uint8_t tui_ansi_palette[16][3] = {
  { 0, 0, 0 }, { 205, 0, 0 }, { 0, 205, 0 }, { 205, 205, 0 },
  { 0, 0, 238 }, { 205, 0, 205 }, { 0, 205, 205 }, { 229, 229, 229 },
  { 127, 127, 127 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 },
  { 92, 92, 255 }, { 255, 0, 255 }, { 0, 255, 255 },
  { 255, 255, 255 },
};

uint8_t ccb_tui_rgb_to_16(uint8_t r, uint8_t g, uint8_t b) {
  unsigned best = 0;
  unsigned best_d = 0;
  unsigned i = 0;
  for (i = 0; i < 16; i++) {
    int dr = (int)r - tui_ansi_palette[i][0];
    int dg = (int)g - tui_ansi_palette[i][1];
    int db = (int)b - tui_ansi_palette[i][2];
    unsigned d = (unsigned)(dr * dr + dg * dg + db * db);
    if (i == 0 || d < best_d) {
      best = i;
      best_d = d;
    }
  }
  return (uint8_t)best;
}

static uint8_t tui_cube_step(uint8_t v) {
  return (uint8_t)((v * 5 + 127) / 255);
}

uint8_t ccb_tui_rgb_to_256(uint8_t r, uint8_t g, uint8_t b) {
  unsigned mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  unsigned mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  if (mx - mn <= 8) {
    // Near-grey: use the grey ramp (232..255).
    unsigned v = (r + g + b) / 3;
    if (v < 8) {
      return 16;
    }
    if (v > 248) {
      return 231;
    }
    return (uint8_t)(232 + (v - 8) / 10);
  }
  return (uint8_t)(16 + 36 * tui_cube_step(r) +
    6 * tui_cube_step(g) + tui_cube_step(b));
}

// Map a 256-palette index back to RGB (for the 256 -> 16 path).
static void tui_256_to_rgb(uint8_t idx, uint8_t *r, uint8_t *g,
    uint8_t *b) {
  static const uint8_t steps[6] = { 0, 95, 135, 175, 215, 255 };
  uint8_t v = 0;
  if (idx < 16) {
    *r = tui_ansi_palette[idx][0];
    *g = tui_ansi_palette[idx][1];
    *b = tui_ansi_palette[idx][2];
    return;
  }
  if (idx >= 232) {
    v = (uint8_t)(8 + (idx - 232) * 10);
    *r = v;
    *g = v;
    *b = v;
    return;
  }
  idx -= 16;
  *r = steps[idx / 36];
  *g = steps[(idx / 6) % 6];
  *b = steps[idx % 6];
}

// Append one colour as SGR parameters (no ESC[ or m yet): fg uses
// 38, bg uses 48. level NONE emits nothing. `first` tracks whether
// a ';' separator is needed before the next parameter.
static void tui_append_code(ccb_str *out, int code, int *first) {
  ccb_str_appendf(out, "%s%d", *first ? "" : ";", code);
  *first = 0;
}

// Append a 16-colour palette index: 30-37 / 90-97 fg, 40-47 /
// 100-107 bg.
static void tui_append_ansi16(ccb_str *out, uint8_t idx, int is_bg,
    int *first) {
  int code = 0;
  if (idx < 8) {
    code = (is_bg ? 40 : 30) + idx;
  } else {
    code = (is_bg ? 100 : 90) + (idx - 8);
  }
  tui_append_code(out, code, first);
}

static void tui_append_color(ccb_str *out, ccb_tui_color_level level,
    ccb_tui_color c, int is_bg, int *first) {
  int base = is_bg ? 48 : 38;
  uint8_t idx = 0;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  if (level == CCB_TUI_LEVEL_NONE) {
    return;
  }
  if (c.kind == CCB_TUI_COLOR_DEFAULT) {
    tui_append_code(out, base + 1, first);
    return;
  }
  if (c.kind == CCB_TUI_COLOR_ANSI) {
    tui_append_ansi16(out, c.idx, is_bg, first);
    return;
  }
  // 256 / RGB from here: quantise down to the level, then emit
  // one 38;5 / 48;5 sequence — except RGB at RGB level, which
  // goes out as truecolour.
  if (level == CCB_TUI_LEVEL_16) {
    if (c.kind == CCB_TUI_COLOR_RGB) {
      idx = ccb_tui_rgb_to_16(c.r, c.g, c.b);
    } else {
      tui_256_to_rgb(c.idx, &r, &g, &b);
      idx = ccb_tui_rgb_to_16(r, g, b);
    }
    tui_append_ansi16(out, idx, is_bg, first);
    return;
  }
  if (level == CCB_TUI_LEVEL_RGB && c.kind == CCB_TUI_COLOR_RGB) {
    ccb_str_appendf(out, "%s%d;2;%d;%d;%d", *first ? "" : ";", base,
      c.r, c.g, c.b);
    *first = 0;
    return;
  }
  idx = c.kind == CCB_TUI_COLOR_RGB
    ? ccb_tui_rgb_to_256(c.r, c.g, c.b) : c.idx;
  ccb_str_appendf(out, "%s%d;5;%d", *first ? "" : ";", base, idx);
  *first = 0;
}

// Modifier on/off SGR codes. Bold and dim share off code 22,
// so the removed path handles them together below and skips
// them in the table loop.
static const struct {
  uint16_t mask;
  int off;
  int on;
} tui_mod_codes[] = {
  { CCB_TUI_BOLD, 22, 1 },
  { CCB_TUI_DIM, 22, 2 },
  { CCB_TUI_ITALIC, 23, 3 },
  { CCB_TUI_UNDERLINE, 24, 4 },
  { CCB_TUI_REVERSE, 27, 7 },
  { CCB_TUI_STRIKE, 29, 9 },
};

void ccb_tui_sgr_diff(ccb_str *out, ccb_tui_color_level level,
    const ccb_tui_style *from, const ccb_tui_style *to) {
  int first = 1;
  uint16_t removed = 0;
  uint16_t added = 0;
  uint16_t kept = 0;
  size_t i = 0;
  if (out == NULL || from == NULL || to == NULL) {
    return;
  }
  if (ccb_tui_style_equal(*from, *to)) {
    return;
  }
  removed = (uint16_t)(from->mods & ~to->mods);
  added = (uint16_t)(to->mods & ~from->mods);
  kept = (uint16_t)(from->mods & to->mods);
  ccb_str_append(out, "\x1b[");
  if ((removed & (CCB_TUI_BOLD | CCB_TUI_DIM)) != 0) {
    // 22 turns off bold and dim together; re-apply the ones
    // that were already on and are still wanted.
    tui_append_code(out, 22, &first);
    if ((kept & CCB_TUI_BOLD) != 0) {
      tui_append_code(out, 1, &first);
    }
    if ((kept & CCB_TUI_DIM) != 0) {
      tui_append_code(out, 2, &first);
    }
  }
  // Bold/dim are entries 0-1, handled above; the rest have
  // their own off codes.
  for (i = 2; i < CCB_ARRAY_LEN(tui_mod_codes); i++) {
    if ((removed & tui_mod_codes[i].mask) != 0) {
      tui_append_code(out, tui_mod_codes[i].off, &first);
    }
  }
  for (i = 0; i < CCB_ARRAY_LEN(tui_mod_codes); i++) {
    if ((added & tui_mod_codes[i].mask) != 0) {
      tui_append_code(out, tui_mod_codes[i].on, &first);
    }
  }
  if (!ccb_tui_color_equal(from->fg, to->fg)) {
    tui_append_color(out, level, to->fg, 0, &first);
  }
  if (!ccb_tui_color_equal(from->bg, to->bg)) {
    tui_append_color(out, level, to->bg, 1, &first);
  }
  if (first) {
    // Nothing was emitted (e.g. level NONE dropped the colours
    // and only colours differed): remove the bare ESC[ again.
    out->len -= 2;
    out->buf[out->len] = '\0';
    return;
  }
  ccb_str_append_c(out, 'm');
}

void ccb_tui_sgr_reset(ccb_str *out) {
  if (out != NULL) {
    ccb_str_append(out, "\x1b[0m");
  }
}
