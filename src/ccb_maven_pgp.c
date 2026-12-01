// OpenPGP verification for Maven artifacts: armored public keys,
// detached .asc signatures, RSA (algorithm 1) with SHA-1, SHA-256
// or SHA-512. Only what the resolver needs: v4 signatures, type
// 0x00, no key-server or web-of-trust handling. Keys are trusted
// exactly when the user lists them in [deps] maven_pgp_keys; any
// signature that cannot be checked against those keys fails the
// resolve with CCB-E3026, never silently.
//
// Layout: SHA-512 lives here (ccb_hash has only SHA-1 and SHA-256);
// base64/armor, packets, bignum and the verify entry points below.
#include "ccb_maven_internal.h"

#include <string.h>
#include <stdio.h>

#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_hash.h"

// ---------- SHA-512 ----------
// K: first 64 bits of the fractional parts of the cube roots of the
// first 80 primes; H: same for the square roots of the first 8.
// Both were generated from the definitions, not transcribed, and
// the implementation was checked against sha512sum.
typedef struct {
  uint64_t h[8];
  uint64_t len;
  unsigned char buf[128];
  size_t buf_len;
} mv_sha512_ctx;

static const uint64_t mv_sha512_k[80] = {
  0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL,
  0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
  0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL,
  0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
  0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
  0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
  0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL,
  0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
  0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL,
  0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
  0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL,
  0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
  0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL,
  0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
  0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
  0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
  0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL,
  0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
  0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL,
  0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
  0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL,
  0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
  0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL,
  0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
  0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
  0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
  0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

#define MV_ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void mv_sha512_block(mv_sha512_ctx *c, const unsigned char *p) {
  uint64_t w[80];
  for (int i = 0; i < 16; i++) {
    w[i] = 0;
    for (int j = 0; j < 8; j++) {
      w[i] = (w[i] << 8) | p[i * 8 + j];
    }
  }
  for (int i = 16; i < 80; i++) {
    uint64_t s0 = MV_ROR64(w[i - 15], 1) ^ MV_ROR64(w[i - 15], 8) ^
      (w[i - 15] >> 7);
    uint64_t s1 = MV_ROR64(w[i - 2], 19) ^ MV_ROR64(w[i - 2], 61) ^
      (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint64_t a = c->h[0];
  uint64_t b = c->h[1];
  uint64_t d = c->h[3];
  uint64_t e = c->h[4];
  uint64_t f = c->h[5];
  uint64_t g = c->h[6];
  uint64_t h = c->h[7];
  uint64_t cc = c->h[2];
  for (int i = 0; i < 80; i++) {
    uint64_t s1 = MV_ROR64(e, 14) ^ MV_ROR64(e, 18) ^ MV_ROR64(e, 41);
    uint64_t ch = (e & f) ^ (~e & g);
    uint64_t t1 = h + s1 + ch + mv_sha512_k[i] + w[i];
    uint64_t s0 = MV_ROR64(a, 28) ^ MV_ROR64(a, 34) ^ MV_ROR64(a, 39);
    uint64_t maj = (a & b) ^ (a & cc) ^ (b & cc);
    uint64_t t2 = s0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = cc;
    cc = b;
    b = a;
    a = t1 + t2;
  }
  c->h[0] += a;
  c->h[1] += b;
  c->h[2] += cc;
  c->h[3] += d;
  c->h[4] += e;
  c->h[5] += f;
  c->h[6] += g;
  c->h[7] += h;
}

static void mv_sha512_init(mv_sha512_ctx *c) {
  static const uint64_t h0[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
    0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
  };
  memcpy(c->h, h0, sizeof(h0));
  c->len = 0;
  c->buf_len = 0;
}

static void mv_sha512_update(mv_sha512_ctx *c, const unsigned char *data,
    size_t len) {
  c->len += len;
  while (len > 0) {
    size_t take = 128 - c->buf_len;
    if (take > len) {
      take = len;
    }
    memcpy(c->buf + c->buf_len, data, take);
    c->buf_len += take;
    data += take;
    len -= take;
    if (c->buf_len == 128) {
      mv_sha512_block(c, c->buf);
      c->buf_len = 0;
    }
  }
}

static void mv_sha512_final(mv_sha512_ctx *c, unsigned char *out) {
  uint64_t bits = c->len * 8;
  unsigned char pad = 0x80;
  mv_sha512_update(c, &pad, 1);
  unsigned char zero = 0;
  while (c->buf_len != 112) {
    mv_sha512_update(c, &zero, 1);
  }
  unsigned char lenbuf[16];
  memset(lenbuf, 0, 8);
  for (int i = 0; i < 8; i++) {
    lenbuf[8 + i] = (unsigned char)(bits >> (56 - 8 * i));
  }
  // Feed the length directly: mv_sha512_update would count it, but
  // the count is already captured above.
  size_t saved_len = c->len;
  mv_sha512_update(c, lenbuf, 16);
  c->len = saved_len;
  for (int i = 0; i < 8; i++) {
    for (int j = 0; j < 8; j++) {
      out[i * 8 + j] = (unsigned char)(c->h[i] >> (56 - 8 * j));
    }
  }
}

// ---------- hash dispatch ----------
// OpenPGP hash algorithm ids: 2 SHA-1, 8 SHA-256, 10 SHA-512.
// Returns the digest length, or 0 for an unsupported algorithm.
static size_t mv_hash_len(unsigned algo) {
  switch (algo) {
    case 2: return 20;
    case 8: return 32;
    case 10: return 64;
    default: return 0;
  }
}

static const char *mv_hash_name(unsigned algo) {
  switch (algo) {
    case 2: return "SHA-1";
    case 8: return "SHA-256";
    case 10: return "SHA-512";
    default: return "unknown";
  }
}

typedef struct {
  unsigned algo;
  ccb_sha1 s1;
  ccb_sha256 s256;
  mv_sha512_ctx s512;
} mv_hash_ctx;

static void mv_hash_init(mv_hash_ctx *c, unsigned algo) {
  c->algo = algo;
  switch (algo) {
    case 2: ccb_sha1_init(&c->s1); break;
    case 8: ccb_sha256_init(&c->s256); break;
    default: mv_sha512_init(&c->s512); break;
  }
}

static void mv_hash_update(mv_hash_ctx *c, const unsigned char *data,
    size_t len) {
  switch (c->algo) {
    case 2: ccb_sha1_update(&c->s1, data, len); break;
    case 8: ccb_sha256_update(&c->s256, data, len); break;
    default: mv_sha512_update(&c->s512, data, len); break;
  }
}

static void mv_hash_final(mv_hash_ctx *c, unsigned char *out) {
  switch (c->algo) {
    case 2: ccb_sha1_final(&c->s1, out); break;
    case 8: ccb_sha256_final(&c->s256, out); break;
    default: mv_sha512_final(&c->s512, out); break;
  }
}

// ---------- base64 / armor ----------
// Decode one base64 character, or -1. Whitespace is skipped by the
// caller; '=' is handled by the caller.
static int mv_b64_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + 26;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + 52;
  }
  if (c == '+') {
    return 62;
  }
  if (c == '/') {
    return 63;
  }
  return -1;
}

// Decode base64 text (whitespace skipped) into out. Returns the
// number of bytes written, or -1 on bad input.
static int mv_b64_decode(const char *text, size_t len, unsigned char *out) {
  int out_len = 0;
  int vals[4];
  int nvals = 0;
  int pad = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      continue;
    }
    if (c == '=') {
      pad++;
      vals[nvals++] = 0;
    } else {
      int v = mv_b64_val(c);
      if (v < 0) {
        return -1;
      }
      if (pad > 0) {
        return -1;
      }
      vals[nvals++] = v;
    }
    if (nvals == 4) {
      if (pad > 2) {
        return -1;
      }
      out[out_len++] = (unsigned char)((vals[0] << 2) | (vals[1] >> 4));
      if (pad < 2) {
        out[out_len++] = (unsigned char)((vals[1] << 4) | (vals[2] >> 2));
      }
      if (pad < 1) {
        out[out_len++] = (unsigned char)((vals[2] << 6) | vals[3]);
      }
      nvals = 0;
      pad = 0;
    }
  }
  if (nvals != 0) {
    return -1;
  }
  return out_len;
}

// Extract every armored block of the given type ("PUBLIC KEY BLOCK"
// or "SIGNATURE") from text, concatenating the decoded bytes into
// the arena. A block with no armor is treated as raw binary when
// type is NULL. Returns NULL on malformed input.
static unsigned char *mv_armor_extract(ccb_arena *a, const char *text,
    size_t len, const char *type, size_t *out_len) {
  *out_len = 0;
  if (type == NULL) {
    // Raw binary: copy as-is.
    unsigned char *buf = ccb_arena_alloc(a, len);
    memcpy(buf, text, len);
    *out_len = len;
    return buf;
  }
  char *begin = mv_arena_printf(a, "-----BEGIN PGP %s-----", type);
  char *end = mv_arena_printf(a, "-----END PGP %s-----", type);
  size_t begin_len = strlen(begin);
  size_t end_len = strlen(end);
  size_t cap = 0;
  unsigned char *buf = NULL;
  size_t pos = 0;
  while (pos < len) {
    const char *b = NULL;
    for (size_t i = pos; i + begin_len <= len; i++) {
      if (memcmp(text + i, begin, begin_len) == 0) {
        b = text + i + begin_len;
        break;
      }
    }
    if (b == NULL) {
      break;
    }
    const char *e = NULL;
    for (size_t i = (size_t)(b - text); i + end_len <= len; i++) {
      if (memcmp(text + i, end, end_len) == 0) {
        e = text + i;
        break;
      }
    }
    if (e == NULL) {
      return NULL;
    }
    // The payload starts after the header lines (the first blank
    // line); the checksum line ('=...') ends the payload.
    const char *p = b;
    const char *blank = NULL;
    while (p < e) {
      const char *nl = memchr(p, '\n', (size_t)(e - p));
      if (nl == NULL) {
        break;
      }
      if (nl == p || (nl == p + 1 && p[0] == '\r')) {
        blank = nl + 1;
        break;
      }
      p = nl + 1;
    }
    if (blank == NULL) {
      return NULL;
    }
    const char *payload_end = blank;
    while (payload_end < e) {
      const char *nl = memchr(payload_end, '\n',
        (size_t)(e - payload_end));
      const char *line_end = nl != NULL ? nl : e;
      if (line_end > payload_end && payload_end[0] == '=') {
        break;
      }
      payload_end = nl != NULL ? nl + 1 : e;
    }
    size_t max_decoded = (size_t)(payload_end - blank) * 3 / 4 + 4;
    if (*out_len + max_decoded > cap) {
      size_t ncap = (*out_len + max_decoded) * 2;
      unsigned char *nbuf = ccb_arena_alloc(a, ncap);
      if (buf != NULL) {
        memcpy(nbuf, buf, *out_len);
      }
      buf = nbuf;
      cap = ncap;
    }
    int decoded = mv_b64_decode(blank, (size_t)(payload_end - blank),
      buf + *out_len);
    if (decoded < 0) {
      return NULL;
    }
    *out_len += (size_t)decoded;
    pos = (size_t)(e - text) + end_len;
  }
  return buf;
}

// ---------- packet reader ----------
// OpenPGP packets, old and new format, definite lengths only.
// Partial body lengths are rejected: a signature or key file using
// them is malformed for our purposes.
typedef struct {
  const unsigned char *p;
  size_t len;
  size_t pos;
} mv_reader;

static int mv_read_byte(mv_reader *r, unsigned *out) {
  if (r->pos >= r->len) {
    return -1;
  }
  *out = r->p[r->pos++];
  return 0;
}

static int mv_read_bytes(mv_reader *r, unsigned char *out, size_t n) {
  if (r->len - r->pos < n) {
    return -1;
  }
  memcpy(out, r->p + r->pos, n);
  r->pos += n;
  return 0;
}

static uint32_t mv_be16(const unsigned char *p) {
  return (uint32_t)((p[0] << 8) | p[1]);
}

static uint32_t mv_be32(const unsigned char *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
    ((uint32_t)p[2] << 8) | p[3];
}

// Read one packet header. Returns 0 with *tag and the body slice,
// -1 on malformed input.
static int mv_read_packet(mv_reader *r, unsigned *tag_out,
    const unsigned char **body_out, size_t *body_len_out) {
  unsigned first = 0;
  if (mv_read_byte(r, &first) != 0 || (first & 0x80) == 0) {
    return -1;
  }
  unsigned tag = 0;
  size_t body_len = 0;
  if ((first & 0x40) != 0) {
    tag = first & 0x3f;
    unsigned b0 = 0;
    if (mv_read_byte(r, &b0) != 0) {
      return -1;
    }
    if (b0 < 192) {
      body_len = b0;
    } else if (b0 < 224) {
      unsigned b1 = 0;
      if (mv_read_byte(r, &b1) != 0) {
        return -1;
      }
      body_len = ((b0 - 192) << 8) + b1 + 192;
    } else if (b0 == 255) {
      unsigned char lb[4];
      if (mv_read_bytes(r, lb, 4) != 0) {
        return -1;
      }
      body_len = mv_be32(lb);
    } else {
      // Partial body length: not supported.
      return -1;
    }
  } else {
    tag = (first >> 2) & 0x0f;
    unsigned len_type = first & 0x03;
    if (len_type == 0) {
      unsigned b0 = 0;
      if (mv_read_byte(r, &b0) != 0) {
        return -1;
      }
      body_len = b0;
    } else if (len_type == 1) {
      unsigned char lb[2];
      if (mv_read_bytes(r, lb, 2) != 0) {
        return -1;
      }
      body_len = mv_be16(lb);
    } else if (len_type == 2) {
      unsigned char lb[4];
      if (mv_read_bytes(r, lb, 4) != 0) {
        return -1;
      }
      body_len = mv_be32(lb);
    } else {
      return -1;
    }
  }
  if (r->len - r->pos < body_len) {
    return -1;
  }
  *tag_out = tag;
  *body_out = r->p + r->pos;
  *body_len_out = body_len;
  r->pos += body_len;
  return 0;
}

// Read one MPI (multi-precision integer): 2-byte bit count, then
// the big-endian bytes. Returns 0 with the slice, -1 on malformed
// input.
static int mv_read_mpi(mv_reader *r, const unsigned char **bytes_out,
    size_t *len_out) {
  unsigned char lb[2];
  if (mv_read_bytes(r, lb, 2) != 0) {
    return -1;
  }
  unsigned bits = mv_be16(lb);
  size_t n = (bits + 7) / 8;
  if (r->len - r->pos < n) {
    return -1;
  }
  *bytes_out = r->p + r->pos;
  *len_out = n;
  r->pos += n;
  return 0;
}

// ---------- bignum ----------
// Little-endian uint32 limbs; len is the significant length, with
// len == 0 meaning zero. Temporaries live in the arena.
static size_t mv_bn_trim(const uint32_t *a, size_t len) {
  while (len > 0 && a[len - 1] == 0) {
    len--;
  }
  return len;
}

static size_t mv_bn_mul(ccb_arena *a, const uint32_t *av, size_t an,
    const uint32_t *bv, size_t bn, uint32_t **out) {
  if (an == 0 || bn == 0) {
    *out = NULL;
    return 0;
  }
  uint32_t *r = ccb_arena_alloc(a, (an + bn) * sizeof(uint32_t));
  memset(r, 0, (an + bn) * sizeof(uint32_t));
  for (size_t i = 0; i < an; i++) {
    uint64_t carry = 0;
    for (size_t j = 0; j < bn; j++) {
      uint64_t t = (uint64_t)av[i] * bv[j] + r[i + j] + carry;
      r[i + j] = (uint32_t)t;
      carry = t >> 32;
    }
    r[i + bn] = (uint32_t)carry;
  }
  *out = r;
  return mv_bn_trim(r, an + bn);
}

// Divide a (an limbs) by d (dn limbs). Writes the quotient and
// remainder (trimmed). Returns 0 on success, -1 when d is zero.
// Knuth TAOCP 4.3.1 Algorithm D after normalization; a one-limb
// divisor takes the short path.
static int mv_bn_divmod(ccb_arena *a, const uint32_t *av, size_t an,
    const uint32_t *dv, size_t dn, uint32_t **q_out, size_t *qn_out,
    uint32_t **r_out, size_t *rn_out) {
  dn = mv_bn_trim(dv, dn);
  an = mv_bn_trim(av, an);
  if (dn == 0) {
    return -1;
  }
  if (an < dn) {
    *q_out = NULL;
    *qn_out = 0;
    uint32_t *r = ccb_arena_alloc(a, an * sizeof(uint32_t));
    memcpy(r, av, an * sizeof(uint32_t));
    *r_out = r;
    *rn_out = an;
    return 0;
  }
  if (dn == 1) {
    uint32_t *q = ccb_arena_alloc(a, an * sizeof(uint32_t));
    uint64_t rem = 0;
    for (size_t i = an; i-- > 0;) {
      uint64_t cur = (rem << 32) | av[i];
      q[i] = (uint32_t)(cur / dv[0]);
      rem = cur % dv[0];
    }
    *q_out = q;
    *qn_out = mv_bn_trim(q, an);
    uint32_t *r = ccb_arena_alloc(a, sizeof(uint32_t));
    r[0] = (uint32_t)rem;
    *r_out = r;
    *rn_out = mv_bn_trim(r, 1);
    return 0;
  }
  // Normalize: shift d until its top limb's top bit is set.
  unsigned shift = 0;
  uint32_t top = dv[dn - 1];
  while ((top & 0x80000000u) == 0) {
    top <<= 1;
    shift++;
  }
  size_t un = an + 1;
  uint32_t *u = ccb_arena_alloc(a, un * sizeof(uint32_t));
  uint32_t *v = ccb_arena_alloc(a, dn * sizeof(uint32_t));
  memset(u, 0, un * sizeof(uint32_t));
  for (size_t i = 0; i < an; i++) {
    u[i] = av[i];
  }
  if (shift > 0) {
    uint32_t carry = 0;
    for (size_t i = 0; i < an; i++) {
      uint32_t ncarry = u[i] >> (32 - shift);
      u[i] = (u[i] << shift) | carry;
      carry = ncarry;
    }
    u[an] = carry;
    carry = 0;
    for (size_t i = 0; i < dn; i++) {
      uint32_t ncarry = dv[i] >> (32 - shift);
      v[i] = (dv[i] << shift) | carry;
      carry = ncarry;
    }
  } else {
    memcpy(v, dv, dn * sizeof(uint32_t));
  }
  size_t qn = an - dn + 1;
  uint32_t *q = ccb_arena_alloc(a, qn * sizeof(uint32_t));
  memset(q, 0, qn * sizeof(uint32_t));
  for (size_t j = qn; j-- > 0;) {
    uint64_t num = ((uint64_t)u[j + dn] << 32) | u[j + dn - 1];
    uint64_t qhat = num / v[dn - 1];
    uint64_t rhat = num % v[dn - 1];
    while (qhat >= (1ULL << 32) ||
        qhat * v[dn - 2] > ((rhat << 32) | u[j + dn - 2])) {
      qhat--;
      rhat += v[dn - 1];
      if (rhat >= (1ULL << 32)) {
        break;
      }
    }
    uint64_t borrow = 0;
    for (size_t i = 0; i < dn; i++) {
      uint64_t p = qhat * v[i];
      uint64_t need = borrow + (p & 0xffffffffu);
      uint32_t old = u[i + j];
      uint64_t sub = (uint64_t)old - need;
      u[i + j] = (uint32_t)sub;
      // The deficit need - old can reach 2^33 (need holds the
      // previous borrow as well as the product's low half), so the
      // borrow out is p_hi plus 1 or 2, not just 0 or 1.
      borrow = p >> 32;
      if (need > old) {
        borrow += (need - old + 0xffffffffULL) >> 32;
      }
    }
    uint64_t top_sub = (uint64_t)u[j + dn] - borrow;
    u[j + dn] = (uint32_t)top_sub;
    if (top_sub >> 32) {
      // qhat was one too big: add the divisor back.
      qhat--;
      uint64_t carry = 0;
      for (size_t i = 0; i < dn; i++) {
        uint64_t t = (uint64_t)u[i + j] + v[i] + carry;
        u[i + j] = (uint32_t)t;
        carry = t >> 32;
      }
      u[j + dn] = (uint32_t)((uint64_t)u[j + dn] + carry);
    }
    q[j] = (uint32_t)qhat;
  }
  // Denormalize the remainder.
  if (shift > 0) {
    for (size_t i = 0; i + 1 < dn; i++) {
      u[i] = (u[i] >> shift) | (u[i + 1] << (32 - shift));
    }
    u[dn - 1] >>= shift;
  }
  *q_out = q;
  *qn_out = mv_bn_trim(q, qn);
  *r_out = u;
  *rn_out = mv_bn_trim(u, dn);
  return 0;
}

// out = a mod m. Returns 0 on success, -1 when m is zero.
static int mv_bn_mod(ccb_arena *a, const uint32_t *av, size_t an,
    const uint32_t *mv, size_t mn, uint32_t **out, size_t *out_len) {
  uint32_t *q = NULL;
  size_t qn = 0;
  uint32_t *r = NULL;
  size_t rn = 0;
  if (mv_bn_divmod(a, av, an, mv, mn, &q, &qn, &r, &rn) != 0) {
    return -1;
  }
  (void)q;
  (void)qn;
  *out = r;
  *out_len = rn;
  return 0;
}

// out = base^exp mod m. exp is big-endian bytes.
static int mv_bn_modexp(ccb_arena *a, const uint32_t *base, size_t bn,
    const unsigned char *exp, size_t exp_len, const uint32_t *mv,
    size_t mn, uint32_t **out, size_t *out_len) {
  uint32_t *b = NULL;
  size_t blen = 0;
  if (mv_bn_mod(a, base, bn, mv, mn, &b, &blen) != 0) {
    return -1;
  }
  uint32_t *res = ccb_arena_alloc(a, sizeof(uint32_t));
  res[0] = 1;
  size_t rlen = 1;
  for (size_t i = 0; i < exp_len; i++) {
    for (int bit = 7; bit >= 0; bit--) {
      uint32_t *sq = NULL;
      size_t sqlen = mv_bn_mul(a, res, rlen, res, rlen, &sq);
      if (mv_bn_mod(a, sq, sqlen, mv, mn, &res, &rlen) != 0) {
        return -1;
      }
      if ((exp[i] >> bit) & 1) {
        uint32_t *prod = NULL;
        size_t prodlen = mv_bn_mul(a, res, rlen, b, blen, &prod);
        if (mv_bn_mod(a, prod, prodlen, mv, mn, &res, &rlen) != 0) {
          return -1;
        }
      }
    }
  }
  *out = res;
  *out_len = rlen;
  return 0;
}

// Big-endian bytes to limbs (trimmed).
static size_t mv_bn_from_bytes(ccb_arena *a, const unsigned char *bytes,
    size_t len, uint32_t **out) {
  size_t n = (len + 3) / 4;
  if (n == 0) {
    *out = NULL;
    return 0;
  }
  uint32_t *r = ccb_arena_alloc(a, n * sizeof(uint32_t));
  memset(r, 0, n * sizeof(uint32_t));
  for (size_t i = 0; i < len; i++) {
    size_t limb = (len - 1 - i) / 4;
    unsigned shift = (unsigned)((len - 1 - i) % 4) * 8;
    r[limb] |= (uint32_t)bytes[i] << shift;
  }
  *out = r;
  return mv_bn_trim(r, n);
}

// Limbs to big-endian bytes, zero-padded to out_len.
static void mv_bn_to_bytes(const uint32_t *v, size_t len,
    unsigned char *out, size_t out_len) {
  memset(out, 0, out_len);
  for (size_t i = 0; i < len; i++) {
    for (unsigned b = 0; b < 4; b++) {
      size_t pos = i * 4 + b;
      if (pos >= out_len) {
        break;
      }
      out[out_len - 1 - pos] = (unsigned char)(v[i] >> (8 * b));
    }
  }
}

// ---------- key loading ----------
// Parse one RSA public-key packet body (tag 6 or 14) into a key.
// Returns 0 on success, -1 when the body is not a v4 RSA key.
static int mv_parse_pubkey(ccb_arena *a, const unsigned char *body,
    size_t body_len, mv_pgp_key *key) {
  mv_reader r = { body, body_len, 0 };
  unsigned version = 0;
  if (mv_read_byte(&r, &version) != 0 || version != 4) {
    return -1;
  }
  unsigned char created[4];
  if (mv_read_bytes(&r, created, 4) != 0) {
    return -1;
  }
  unsigned algo = 0;
  if (mv_read_byte(&r, &algo) != 0 || algo != 1) {
    return -1;
  }
  const unsigned char *nbytes = NULL;
  size_t nlen = 0;
  const unsigned char *ebytes = NULL;
  size_t elen = 0;
  if (mv_read_mpi(&r, &nbytes, &nlen) != 0 ||
      mv_read_mpi(&r, &ebytes, &elen) != 0) {
    return -1;
  }
  key->n_len = mv_bn_from_bytes(a, nbytes, nlen, &key->n);
  key->e_len = mv_bn_from_bytes(a, ebytes, elen, &key->e);
  if (key->n_len == 0 || key->e_len == 0) {
    return -1;
  }
  // Keyid: low 64 bits of the v4 fingerprint, the SHA-1 of
  // 0x99 || uint16be(body length) || body.
  mv_hash_ctx h;
  mv_hash_init(&h, 2);
  unsigned char hdr[3];
  hdr[0] = 0x99;
  hdr[1] = (unsigned char)(body_len >> 8);
  hdr[2] = (unsigned char)body_len;
  mv_hash_update(&h, hdr, 3);
  mv_hash_update(&h, body, body_len);
  unsigned char digest[20];
  mv_hash_final(&h, digest);
  key->keyid = 0;
  for (int i = 0; i < 8; i++) {
    key->keyid = (key->keyid << 8) | digest[12 + i];
  }
  return 0;
}

mv_pgp_keyring *mv_pgp_load(ccb_arena *a, const char *path,
    char **err_out) {
  *err_out = NULL;
  char *text = NULL;
  size_t text_len = 0;
  ccb_status st = ccb_read_file(path, &text, &text_len);
  if (st != CCB_OK) {
    *err_out = mv_arena_printf(a, "cannot read %s", path);
    return NULL;
  }
  size_t bin_len = 0;
  unsigned char *bin = mv_armor_extract(a, text, text_len,
    "PUBLIC KEY BLOCK", &bin_len);
  if (bin == NULL) {
    // No armor: maybe raw binary.
    if (text_len >= 2 && (unsigned char)text[0] == 0x99) {
      bin = mv_armor_extract(a, text, text_len, NULL, &bin_len);
    }
    if (bin == NULL) {
      *err_out = mv_arena_printf(a,
        "no PGP PUBLIC KEY BLOCK found in %s", path);
      free(text);
      return NULL;
    }
  }
  // The decoded bytes live in the arena now; the file buffer is dead.
  free(text);
  mv_pgp_keyring *ring = ccb_arena_alloc(a, sizeof(mv_pgp_keyring));
  ring->keys = NULL;
  ring->count = 0;
  ring->cap = 0;
  mv_reader r = { bin, bin_len, 0 };
  while (r.pos < r.len) {
    unsigned tag = 0;
    const unsigned char *body = NULL;
    size_t body_len = 0;
    if (mv_read_packet(&r, &tag, &body, &body_len) != 0) {
      *err_out = mv_arena_printf(a, "malformed packet in %s", path);
      return NULL;
    }
    if (tag != 6 && tag != 14) {
      continue;
    }
    mv_pgp_key key;
    memset(&key, 0, sizeof(key));
    if (mv_parse_pubkey(a, body, body_len, &key) != 0) {
      continue;
    }
    if (ring->count == ring->cap) {
      size_t ncap = ring->cap == 0 ? 4 : ring->cap * 2;
      mv_pgp_key *nkeys = ccb_arena_alloc(a,
        ncap * sizeof(mv_pgp_key));
      if (ring->keys != NULL) {
        memcpy(nkeys, ring->keys, ring->count * sizeof(mv_pgp_key));
      }
      ring->keys = nkeys;
      ring->cap = ncap;
    }
    ring->keys[ring->count++] = key;
  }
  if (ring->count == 0) {
    *err_out = mv_arena_printf(a,
      "no usable RSA (algorithm 1) v4 public key in %s", path);
    return NULL;
  }
  return ring;
}

// ---------- signature verification ----------
// Read one subpacket area. Calls fn(type, data, len, ctx) for each
// subpacket; stops and returns -1 when fn does. Returns 0.
typedef int (*mv_sub_fn)(unsigned type, const unsigned char *data,
  size_t len, void *ctx);

static int mv_walk_subpackets(const unsigned char *p, size_t len,
    mv_sub_fn fn, void *ctx) {
  size_t pos = 0;
  while (pos < len) {
    size_t slen = 0;
    unsigned first = p[pos++];
    if (first < 192) {
      slen = first;
    } else if (first < 255) {
      if (pos >= len) {
        return -1;
      }
      slen = ((first - 192) << 8) + p[pos++] + 192;
    } else {
      if (len - pos < 4) {
        return -1;
      }
      slen = mv_be32(p + pos);
      pos += 4;
    }
    if (slen == 0 || len - pos < slen) {
      return -1;
    }
    unsigned type = p[pos];
    if (fn(type, p + pos + 1, slen - 1, ctx) != 0) {
      return -1;
    }
    pos += slen;
  }
  return 0;
}

typedef struct {
  uint64_t keyid;
  int have_keyid;
} mv_issuer_ctx;

static int mv_issuer_sub(unsigned type, const unsigned char *data,
    size_t len, void *ctx) {
  mv_issuer_ctx *c = ctx;
  if (type == 16 && len == 8 && !c->have_keyid) {
    c->keyid = 0;
    for (int i = 0; i < 8; i++) {
      c->keyid = (c->keyid << 8) | data[i];
    }
    c->have_keyid = 1;
  }
  if (type == 33 && len == 21 && data[0] == 4 && !c->have_keyid) {
    // Issuer fingerprint: version byte, then the fingerprint;
    // the keyid is its low 64 bits.
    c->keyid = 0;
    for (int i = 0; i < 8; i++) {
      c->keyid = (c->keyid << 8) | data[13 + i];
    }
    c->have_keyid = 1;
  }
  return 0;
}

// DigestInfo prefixes for EMSA PKCS#1 v1.5 (RFC 8017).
static const unsigned char mv_di_sha1[] = {
  0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a,
  0x05, 0x00, 0x04, 0x14,
};
static const unsigned char mv_di_sha256[] = {
  0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
  0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20,
};
static const unsigned char mv_di_sha512[] = {
  0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
  0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40,
};

// Check one v4 signature packet body against the digest computed
// for it (data bytes, then the version-through-hashed-subpackets
// prefix, then 0x04 0xFF and the prefix length). Returns 0 when
// this signature verifies under key, -1 otherwise.
static int mv_verify_sig(ccb_arena *a, mv_pgp_key *key,
    const unsigned char *body, size_t body_len,
    const unsigned char *digest, unsigned hash_algo) {
  mv_reader r = { body, body_len, 0 };
  unsigned version = 0;
  unsigned type = 0;
  unsigned pub_algo = 0;
  if (mv_read_byte(&r, &version) != 0 || version != 4) {
    return -1;
  }
  if (mv_read_byte(&r, &type) != 0 || type != 0x00) {
    return -1;
  }
  if (mv_read_byte(&r, &pub_algo) != 0 || pub_algo != 1) {
    return -1;
  }
  unsigned sig_hash_algo = 0;
  if (mv_read_byte(&r, &sig_hash_algo) != 0 ||
      sig_hash_algo != hash_algo) {
    return -1;
  }
  unsigned char hlen_buf[2];
  if (mv_read_bytes(&r, hlen_buf, 2) != 0) {
    return -1;
  }
  size_t hashed_len = mv_be16(hlen_buf);
  if (r.len - r.pos < hashed_len) {
    return -1;
  }
  r.pos += hashed_len;
  unsigned char ulen_buf[2];
  if (mv_read_bytes(&r, ulen_buf, 2) != 0) {
    return -1;
  }
  size_t unhashed_len = mv_be16(ulen_buf);
  if (r.len - r.pos < unhashed_len) {
    return -1;
  }
  r.pos += unhashed_len;
  unsigned char left2[2];
  if (mv_read_bytes(&r, left2, 2) != 0) {
    return -1;
  }
  if (left2[0] != digest[0] || left2[1] != digest[1]) {
    return -1;
  }
  const unsigned char *sig_bytes = NULL;
  size_t sig_len = 0;
  if (mv_read_mpi(&r, &sig_bytes, &sig_len) != 0) {
    return -1;
  }
  // RSA public operation: m = s^e mod n.
  uint32_t *s = NULL;
  size_t slen = mv_bn_from_bytes(a, sig_bytes, sig_len, &s);
  uint32_t *m = NULL;
  size_t mlen = 0;
  unsigned char *e_bytes = ccb_arena_alloc(a, key->e_len * 4);
  mv_bn_to_bytes(key->e, key->e_len, e_bytes, key->e_len * 4);
  if (mv_bn_modexp(a, s, slen, e_bytes, key->e_len * 4, key->n,
      key->n_len, &m, &mlen) != 0) {
    return -1;
  }
  size_t em_len = key->n_len * 4;
  unsigned char *em = ccb_arena_alloc(a, em_len);
  mv_bn_to_bytes(m, mlen, em, em_len);
  // EMSA PKCS#1 v1.5: 0x00 0x01 PS(0xff) 0x00 DigestInfo || H.
  const unsigned char *di = NULL;
  size_t di_len = 0;
  switch (hash_algo) {
    case 2: di = mv_di_sha1; di_len = sizeof(mv_di_sha1); break;
    case 8: di = mv_di_sha256; di_len = sizeof(mv_di_sha256); break;
    default: di = mv_di_sha512; di_len = sizeof(mv_di_sha512); break;
  }
  size_t hlen = mv_hash_len(hash_algo);
  if (em_len < di_len + hlen + 11 || em[0] != 0x00 || em[1] != 0x01) {
    return -1;
  }
  size_t i = 2;
  while (i < em_len && em[i] == 0xff) {
    i++;
  }
  if (i < 10 || i >= em_len || em[i] != 0x00) {
    return -1;
  }
  i++;
  if (em_len - i != di_len + hlen ||
      memcmp(em + i, di, di_len) != 0 ||
      memcmp(em + i + di_len, digest, hlen) != 0) {
    return -1;
  }
  return 0;
}

// Hash the data file, then the v4 signature trailer: the packet
// body from the version octet through the hashed subpackets, plus
// 0x04 0xFF and that prefix length as a big-endian uint32.
// Returns 0 with the digest in out, -1 with *err_out set.
static int mv_sig_digest(ccb_arena *a, const char *data_path,
    const unsigned char *body, size_t prefix_len, unsigned hash_algo,
    unsigned char *out, char **err_out) {
  FILE *f = fopen(data_path, "rb");
  if (f == NULL) {
    *err_out = mv_arena_printf(a, "cannot read %s", data_path);
    return -1;
  }
  mv_hash_ctx h;
  mv_hash_init(&h, hash_algo);
  unsigned char chunk[8192];
  size_t nread = 0;
  while ((nread = fread(chunk, 1, sizeof(chunk), f)) > 0) {
    mv_hash_update(&h, chunk, nread);
  }
  fclose(f);
  mv_hash_update(&h, body, prefix_len);
  unsigned char trailer[6] = { 0x04, 0xff, 0, 0, 0, 0 };
  trailer[2] = (unsigned char)(prefix_len >> 24);
  trailer[3] = (unsigned char)(prefix_len >> 16);
  trailer[4] = (unsigned char)(prefix_len >> 8);
  trailer[5] = (unsigned char)prefix_len;
  mv_hash_update(&h, trailer, 6);
  mv_hash_final(&h, out);
  return 0;
}

int mv_pgp_verify(ccb_arena *a, mv_pgp_keyring *ring,
    const char *data_path, const char *asc_path, char **err_out) {
  *err_out = NULL;
  char *text = NULL;
  size_t text_len = 0;
  ccb_status st = ccb_read_file(asc_path, &text, &text_len);
  if (st != CCB_OK) {
    *err_out = mv_arena_printf(a, "cannot read signature %s", asc_path);
    return -1;
  }
  size_t bin_len = 0;
  unsigned char *bin = mv_armor_extract(a, text, text_len, "SIGNATURE",
    &bin_len);
  if (bin == NULL) {
    *err_out = mv_arena_printf(a,
      "no PGP SIGNATURE block found in %s", asc_path);
    free(text);
    return -1;
  }
  // The decoded bytes live in the arena now; the file buffer is dead.
  free(text);
  mv_reader r = { bin, bin_len, 0 };
  while (r.pos < r.len) {
    unsigned tag = 0;
    const unsigned char *body = NULL;
    size_t body_len = 0;
    if (mv_read_packet(&r, &tag, &body, &body_len) != 0) {
      *err_out = mv_arena_printf(a, "malformed packet in %s", asc_path);
      return -1;
    }
    if (tag != 2) {
      continue;
    }
    // Parse the header far enough to learn the hash algorithm.
    mv_reader s = { body, body_len, 0 };
    unsigned version = 0;
    unsigned type = 0;
    unsigned pub_algo = 0;
    unsigned hash_algo = 0;
    int ok = mv_read_byte(&s, &version) == 0 && version == 4 &&
      mv_read_byte(&s, &type) == 0 && type == 0x00 &&
      mv_read_byte(&s, &pub_algo) == 0 && pub_algo == 1 &&
      mv_read_byte(&s, &hash_algo) == 0;
    if (!ok) {
      *err_out = mv_arena_printf(a,
        "unsupported signature in %s: only v4 RSA binary-document signatures are verified",
        asc_path);
      return -1;
    }
    if (mv_hash_len(hash_algo) == 0) {
      *err_out = mv_arena_printf(a,
        "unsupported hash algorithm %u (%s) in %s; re-sign with SHA-256",
        hash_algo, mv_hash_name(hash_algo), asc_path);
      return -1;
    }
    // The digest covers the data bytes plus the v4 trailer for
    // this packet; it is computed once per signature, then tried
    // against each candidate key.
    mv_reader s2 = s;
    unsigned char hlen_buf[2];
    if (mv_read_bytes(&s2, hlen_buf, 2) != 0) {
      *err_out = mv_arena_printf(a, "malformed subpackets in %s",
        asc_path);
      return -1;
    }
    size_t hashed_len = mv_be16(hlen_buf);
    if (s2.len - s2.pos < hashed_len) {
      *err_out = mv_arena_printf(a, "malformed subpackets in %s",
        asc_path);
      return -1;
    }
    size_t prefix_len = 6 + hashed_len;
    unsigned char digest[64];
    if (mv_sig_digest(a, data_path, body, prefix_len, hash_algo,
        digest, err_out) != 0) {
      return -1;
    }
    // Which keys may have made this signature: the issuer keyid
    // from the hashed fingerprint subpacket, else the unhashed
    // issuer subpacket, else every key in the ring.
    mv_issuer_ctx issuer = { 0, 0 };
    if (mv_walk_subpackets(s2.p + s2.pos, hashed_len, mv_issuer_sub,
        &issuer) != 0) {
      *err_out = mv_arena_printf(a, "malformed subpackets in %s",
        asc_path);
      return -1;
    }
    s2.pos += hashed_len;
    if (!issuer.have_keyid && mv_read_bytes(&s2, hlen_buf, 2) == 0) {
      size_t unhashed_len = mv_be16(hlen_buf);
      if (s2.len - s2.pos >= unhashed_len) {
        if (mv_walk_subpackets(s2.p + s2.pos, unhashed_len,
            mv_issuer_sub, &issuer) != 0) {
          *err_out = mv_arena_printf(a, "malformed subpackets in %s",
            asc_path);
          return -1;
        }
      }
    }
    int verified = 0;
    int any_key = 0;
    for (size_t i = 0; i < ring->count; i++) {
      if (issuer.have_keyid && ring->keys[i].keyid != issuer.keyid) {
        continue;
      }
      any_key = 1;
      if (mv_verify_sig(a, &ring->keys[i], body, body_len, digest,
          hash_algo) == 0) {
        verified = 1;
        break;
      }
    }
    if (verified) {
      return 0;
    }
    if (!any_key) {
      *err_out = mv_arena_printf(a,
        "signature in %s was made by key %016llx, which is not in the trusted key file",
        asc_path, (unsigned long long)issuer.keyid);
      return -1;
    }
    *err_out = mv_arena_printf(a,
      "signature in %s does not verify against the trusted keys",
      asc_path);
    return -1;
  }
  *err_out = mv_arena_printf(a, "no signature packet found in %s",
    asc_path);
  return -1;
}
