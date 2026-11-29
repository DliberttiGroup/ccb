// ccb_bundle: hand-encoded BundleConfig.pb (see ccb_bundle.h).
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_bundle.h"

// Append a protobuf varint (base-128, little-endian groups of 7 bits).
// Returns 0 on success, -1 if the output would overflow (cannot happen
// for size_t values, but the check keeps the arithmetic honest).
static int ccb_varint_append(uint8_t *buf, size_t cap, size_t *pos, size_t v) {
  do {
    if (*pos >= cap) {
      return -1;
    }
    uint8_t b = (uint8_t)(v & 0x7Fu);
    v >>= 7;
    if (v != 0) {
      b |= 0x80u;
    }
    buf[(*pos)++] = b;
  } while (v != 0);
  return 0;
}

// Length of a varint encoding of v.
static size_t ccb_varint_len(size_t v) {
  size_t n = 1;
  while (v >= 0x80u) {
    v >>= 7;
    n++;
  }
  return n;
}

// Read one varint. Returns 0 on success, -1 on truncation/overflow.
static int ccb_varint_read(const uint8_t *data, size_t len, size_t *pos, size_t *v) {
  size_t result = 0;
  int shift = 0;
  while (*pos < len) {
    uint8_t b = data[(*pos)++];
    if (shift == (int)(sizeof(size_t) * 8 - 7) && b >= 0x02u) {
      return -1;  // would overflow size_t
    }
    result |= (size_t)(b & 0x7Fu) << shift;
    if ((b & 0x80u) == 0) {
      *v = result;
      return 0;
    }
    shift += 7;
    if (shift >= (int)(sizeof(size_t) * 8)) {
      return -1;
    }
  }
  return -1;  // truncated
}

// Checked size addition for the encoded message size. Returns 0 or -1.
static int bundle_add(size_t a, size_t b, size_t *out) {
  return __builtin_add_overflow(a, b, out) ? -1 : 0;
}

// Append one length-delimited field: tag byte + varint length.
// Returns 0 on success, -1 if the output would overflow.
static int bundle_put_field(uint8_t *buf, size_t cap, size_t *pos,
    uint8_t tag, size_t len) {
  if (*pos >= cap) {
    return -1;
  }
  buf[(*pos)++] = tag;
  return ccb_varint_append(buf, cap, pos, len);
}

ccb_status ccb_bundle_config_encode(const char *version, uint8_t **out, size_t *out_len) {
  if (version == NULL || out == NULL || out_len == NULL) {
    return CCB_ERR_IO;
  }
  size_t vlen = strlen(version);
  // Inner message: tag (1) + varint(vlen) + version bytes.
  size_t inner_len = 0;
  if (bundle_add(1, ccb_varint_len(vlen), &inner_len) != 0 ||
      bundle_add(inner_len, vlen, &inner_len) != 0) {
    return CCB_ERR_IO;
  }
  // Outer message: tag (1) + varint(inner_len) + inner bytes.
  size_t total = 0;
  if (bundle_add(1, ccb_varint_len(inner_len), &total) != 0 ||
      bundle_add(total, inner_len, &total) != 0) {
    return CCB_ERR_IO;
  }
  uint8_t *buf = ccb_xmalloc(total);
  size_t pos = 0;
  if (bundle_put_field(buf, total, &pos, 0x0Au, inner_len) != 0 ||
      bundle_put_field(buf, total, &pos, 0x12u, vlen) != 0) {
    free(buf);
    return CCB_ERR_IO;
  }
  memcpy(buf + pos, version, vlen);
  pos += vlen;
  if (pos != total) {
    free(buf);
    return CCB_ERR_IO;
  }
  *out = buf;
  *out_len = total;
  return CCB_OK;
}

// Read one length-delimited field: the expected tag byte, then a
// varint length. *pos must stay inside end. Returns 0 or -1.
static int bundle_read_field(const uint8_t *buf, size_t end, size_t *pos,
    uint8_t tag, size_t *len_out) {
  if (*pos >= end || buf[(*pos)++] != tag) {
    return -1;
  }
  return ccb_varint_read(buf, end, pos, len_out);
}

ccb_status ccb_bundle_config_decode_version(const void *data, size_t len, char **version_out) {
  if (data == NULL || version_out == NULL) {
    return CCB_ERR_IO;
  }
  const uint8_t *buf = data;
  size_t pos = 0;
  size_t outer_len = 0;
  // Outer: tag 0x0A, length-delimited bundletool message.
  if (bundle_read_field(buf, len, &pos, 0x0Au, &outer_len) != 0) {
    return CCB_ERR_IO;
  }
  if (outer_len > len - pos) {
    return CCB_ERR_IO;
  }
  size_t inner_end = pos + outer_len;
  // Inner: tag 0x12, length-delimited version string.
  size_t vlen = 0;
  if (bundle_read_field(buf, inner_end, &pos, 0x12u, &vlen) != 0) {
    return CCB_ERR_IO;
  }
  if (vlen > inner_end - pos) {
    return CCB_ERR_IO;
  }
  pos += vlen;
  // Strict: the outer message must end exactly at the version string.
  if (pos != inner_end || inner_end != len) {
    return CCB_ERR_IO;
  }
  char *ver = ccb_xmalloc(vlen + 1);
  memcpy(ver, buf + pos - vlen, vlen);
  ver[vlen] = '\0';
  *version_out = ver;
  return CCB_OK;
}
