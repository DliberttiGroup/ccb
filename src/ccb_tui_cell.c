// ccb_tui_cell: the cell, UTF-8 codec, and the width table.
#include "ccb_tui_cell.h"

// Clamp to one byte: palette indices and RGB channels share it,
// ANSI indices clamp tighter (15) via tui_color_indexed.
static uint8_t tui_clamp_u8(unsigned v) {
  return v > 255 ? 255 : (uint8_t)v;
}

ccb_tui_color ccb_tui_color_default(void) {
  // All-zero is the default colour: kind DEFAULT, no index, no RGB.
  return (ccb_tui_color){ 0 };
}

static ccb_tui_color tui_color_indexed(ccb_tui_color_kind kind,
    unsigned idx, unsigned max) {
  ccb_tui_color c = ccb_tui_color_default();
  c.kind = kind;
  c.idx = (uint8_t)(idx > max ? max : idx);
  return c;
}

ccb_tui_color ccb_tui_color_ansi(unsigned idx) {
  return tui_color_indexed(CCB_TUI_COLOR_ANSI, idx, 15);
}

ccb_tui_color ccb_tui_color_256(unsigned idx) {
  return tui_color_indexed(CCB_TUI_COLOR_256, idx, 255);
}

ccb_tui_color ccb_tui_color_rgb(unsigned r, unsigned g, unsigned b) {
  ccb_tui_color c = ccb_tui_color_default();
  c.kind = CCB_TUI_COLOR_RGB;
  c.r = tui_clamp_u8(r);
  c.g = tui_clamp_u8(g);
  c.b = tui_clamp_u8(b);
  return c;
}

int ccb_tui_color_equal(ccb_tui_color a, ccb_tui_color b) {
  return a.kind == b.kind && a.idx == b.idx && a.r == b.r &&
    a.g == b.g && a.b == b.b;
}

ccb_tui_cell ccb_tui_cell_blank(void) {
  // " " inits text[0]; the rest zeroes: width 1, default colours,
  // no modifiers. The fg/bg structs are all-zero, i.e. DEFAULT.
  return (ccb_tui_cell){ .text = " ", .width = 1 };
}

int ccb_tui_cell_equal(const ccb_tui_cell *a, const ccb_tui_cell *b) {
  if (a == NULL || b == NULL) {
    return a == b;
  }
  return a->width == b->width && a->mods == b->mods &&
    memcmp(a->text, b->text, sizeof(a->text)) == 0 &&
    ccb_tui_color_equal(a->fg, b->fg) &&
    ccb_tui_color_equal(a->bg, b->bg);
}

int ccb_tui_cell_is_blank(const ccb_tui_cell *c) {
  if (c == NULL || c->width != 1 || c->mods != 0) {
    return 0;
  }
  return c->text[0] == ' ' && c->text[1] == '\0' &&
    c->fg.kind == CCB_TUI_COLOR_DEFAULT &&
    c->bg.kind == CCB_TUI_COLOR_DEFAULT;
}

// Multi-byte lead bytes: mask/pattern to recognise the length,
// the value bits kept from the lead byte, and the smallest
// codepoint that length may encode (shorter is an overlong form).
typedef struct {
  unsigned char mask;
  unsigned char pattern;
  size_t len;
  uint32_t bits;
  uint32_t min;
} tui_utf8_lead;

static const tui_utf8_lead tui_utf8_leads[] = {
  { 0xE0, 0xC0, 2, 0x1F, 0x80 },
  { 0xF0, 0xE0, 3, 0x0F, 0x800 },
  { 0xF8, 0xF0, 4, 0x07, 0x10000 },
};

size_t ccb_tui_utf8_decode(const char *s, size_t n, uint32_t *cp) {
  unsigned char c = 0;
  size_t len = 0;
  uint32_t min = 0;
  uint32_t v = 0;
  size_t i = 0;
  if (s == NULL || cp == NULL || n == 0) {
    return 0;
  }
  c = (unsigned char)s[0];
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  for (i = 0; i < CCB_ARRAY_LEN(tui_utf8_leads); i++) {
    if ((c & tui_utf8_leads[i].mask) == tui_utf8_leads[i].pattern) {
      len = tui_utf8_leads[i].len;
      v = c & tui_utf8_leads[i].bits;
      min = tui_utf8_leads[i].min;
      break;
    }
  }
  if (len == 0) {
    return (size_t)-1; // continuation byte or 0xF8+ lead: invalid
  }
  if (n < len) {
    return 0;
  }
  for (i = 1; i < len; i++) {
    unsigned char cc = (unsigned char)s[i];
    if ((cc & 0xC0) != 0x80) {
      return (size_t)-1;
    }
    v = (v << 6) | (cc & 0x3F);
  }
  if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
    return (size_t)-1;
  }
  *cp = v;
  return len;
}

size_t ccb_tui_utf8_encode(uint32_t cp, char out[4]) {
  // Largest codepoint per length; the lead byte is the length's
  // prefix ORed with the top bits left after the continuations.
  static const uint32_t tui_utf8_max[4] = {
    0x7F, 0x7FF, 0xFFFF, 0x10FFFF,
  };
  static const unsigned char tui_utf8_lead[4] = {
    0x00, 0xC0, 0xE0, 0xF0,
  };
  size_t len = 1;
  size_t i = 0;
  if (out == NULL) {
    return 0;
  }
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
    return 0;
  }
  while (cp > tui_utf8_max[len - 1]) {
    len++;
  }
  for (i = len; i > 1; i--) {
    out[i - 1] = (char)(0x80 | (cp & 0x3F));
    cp >>= 6;
  }
  out[0] = (char)(tui_utf8_lead[len - 1] | cp);
  return len;
}

// Width ranges, sorted by first codepoint for binary search.
// Width 0: controls, combining marks, format chars, jamo.
// Width 2: East Asian Wide + Fullwidth (CJK, fullwidth forms,
// most emoji). Everything not listed is width 1, including
// East Asian Ambiguous (treated as narrow).
typedef struct {
  uint32_t first;
  uint32_t last;
  uint8_t width;
} tui_width_range;

static const tui_width_range tui_width_table[] = {
  { 0x0000, 0x001F, 0 }, { 0x007F, 0x009F, 0 },
  { 0x0300, 0x036F, 0 }, { 0x0483, 0x0489, 0 },
  { 0x0591, 0x05BD, 0 }, { 0x0610, 0x061A, 0 },
  { 0x064B, 0x065F, 0 }, { 0x0670, 0x0670, 0 },
  { 0x06D6, 0x06DC, 0 }, { 0x0E31, 0x0E31, 0 },
  { 0x0E34, 0x0E3A, 0 }, { 0x0E47, 0x0E4E, 0 },
  { 0x1100, 0x115F, 2 }, { 0x1160, 0x11FF, 0 },
  { 0x1AB0, 0x1AFF, 0 }, { 0x1DC0, 0x1DFF, 0 },
  { 0x20D0, 0x20FF, 0 }, { 0x2E80, 0x303E, 2 },
  { 0x3041, 0x33FF, 2 }, { 0x3400, 0x4DBF, 2 },
  { 0x4E00, 0x9FFF, 2 }, { 0xA000, 0xA4CF, 2 },
  { 0xAC00, 0xD7A3, 2 }, { 0xF900, 0xFAFF, 2 },
  { 0xFE00, 0xFE0F, 0 }, { 0xFE20, 0xFE2F, 0 },
  { 0xFE30, 0xFE4F, 2 }, { 0xFF00, 0xFF60, 2 },
  { 0xFFE0, 0xFFE6, 2 }, { 0x1F300, 0x1F64F, 2 },
  { 0x1F900, 0x1F9FF, 2 }, { 0x20000, 0x2FFFD, 2 },
  { 0x30000, 0x3FFFD, 2 }, { 0xE0100, 0xE01EF, 0 },
};

int ccb_tui_char_width(uint32_t cp) {
  size_t lo = 0;
  size_t hi = CCB_ARRAY_LEN(tui_width_table);
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const tui_width_range *r = &tui_width_table[mid];
    if (cp < r->first) {
      hi = mid;
    } else if (cp > r->last) {
      lo = mid + 1;
    } else {
      return r->width;
    }
  }
  return 1;
}
