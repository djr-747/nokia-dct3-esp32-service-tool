#pragma once
/*
 * DCT3 compressed transfer framing and LZ4 block codec.
 *
 * Shared by the ESP32 bridge, the ARM resident service, emulator programs
 * and host tests. Keep this header C11 and freestanding friendly: the ARM
 * resident is built with -ffreestanding -fno-builtin -nostdlib.
 *
 * Wire frame (all words big endian):
 *   0..3   "C3B1" container prefix (also keeps the emulator D3FP loader happy)
 *   4..7   "C3Z1" frame magic
 *   8..11  codec: 0 = raw, 1 = LZ4 block
 *   12..15 uncompressed length (must be <= DCT3_XFER_MAX_RAW)
 *   16..19 wire payload length (bytes following this 28-byte header)
 *   20..23 uncompressed CRC-32 (reflected, zlib convention)
 *   24..27 wire payload CRC-32
 *   28..   wire payload
 *
 * A raw frame (codec 0) still carries both lengths and both CRCs so every
 * block has the same integrity envelope. LZ4 uses the standard block format:
 * token (literal nibble high, match-4 nibble low), 255-continued lengths,
 * literals, two-byte little-endian offset, and an optional final literals-only
 * sequence. Offsets are bounded by the decompressed bytes already produced.
 */
#include <stddef.h>
#include <stdint.h>

#define DCT3_XFER_PREFIX 0x43334231u /* "C3B1" */
#define DCT3_XFER_MAGIC 0x43335a31u  /* "C3Z1" */
#define DCT3_XFER_RAW 0u
#define DCT3_XFER_LZ4 1u
#define DCT3_XFER_HEADER 28u
#define DCT3_XFER_MAX_RAW (16u + 6u * 4128u)
#define DCT3_XFER_PAGE 4096u
#define DCT3_XFER_HASH 4096u

static inline void dct3_xfer_put32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static inline uint32_t dct3_xfer_get32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline uint32_t dct3_xfer_crc32(const uint8_t* p, size_t n) {
  uint32_t c = ~0u;
  while (n--) {
    c ^= *p++;
    for (unsigned i = 0; i < 8; ++i) c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
  }
  return ~c;
}

/* Fill the fixed 28-byte frame header. No payload is copied. */
static inline void dct3_xfer_header(uint8_t* out, uint32_t codec, uint32_t raw_len,
                                    uint32_t wire_len, uint32_t raw_crc, uint32_t wire_crc) {
  dct3_xfer_put32(out, DCT3_XFER_PREFIX);
  dct3_xfer_put32(out + 4, DCT3_XFER_MAGIC);
  dct3_xfer_put32(out + 8, codec);
  dct3_xfer_put32(out + 12, raw_len);
  dct3_xfer_put32(out + 16, wire_len);
  dct3_xfer_put32(out + 20, raw_crc);
  dct3_xfer_put32(out + 24, wire_crc);
}

static inline uint16_t dct3_xfer_rd16le(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t dct3_xfer_rd32le(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/*
 * Decompress one standard LZ4 block. Returns 1 on exact input consumption and
 * output <= dst_cap; writes the produced length to *out_len. All output and
 * offset checks occur before any byte is emitted past the caller's bound.
 */
static inline int dct3_lz4_decompress(const uint8_t* src, size_t src_len, uint8_t* dst,
                                      size_t dst_cap, size_t* out_len) {
  size_t ip = 0, op = 0;
  while (ip < src_len) {
    const uint8_t token = src[ip++];
    size_t lit = token >> 4;
    if (lit == 15) {
      uint8_t more;
      do {
        if (ip >= src_len) return 0;
        more = src[ip++];
        lit += more;
        if (lit > dst_cap) return 0;
      } while (more == 255);
    }
    if (lit > src_len - ip || lit > dst_cap - op) return 0;
    for (size_t i = 0; i < lit; ++i) dst[op++] = src[ip++];
    if (ip == src_len) break;
    if (src_len - ip < 2) return 0;
    const uint32_t off = dct3_xfer_rd16le(src + ip);
    ip += 2;
    if (!off || off > op) return 0;
    size_t match = (token & 15u) + 4u;
    if ((token & 15u) == 15u) {
      uint8_t more;
      do {
        if (ip >= src_len) return 0;
        more = src[ip++];
        match += more;
        if (match > dst_cap) return 0;
      } while (more == 255);
    }
    if (match > dst_cap - op) return 0;
    for (size_t i = 0; i < match; ++i) {
      dst[op] = dst[op - off];
      ++op;
    }
  }
  *out_len = op;
  return ip == src_len;
}

/*
 * Compress one LZ4 block with a bounded hash table (4096 entries, supplied by
 * the caller and zeroed by this function). Returns compressed length, or 0 if
 * the result would exceed dst_cap. src_len should be <= 65535 so 16-bit
 * offsets always suffice; callers enforce that bound before compression.
 */
static inline size_t dct3_lz4_compress(const uint8_t* src, size_t src_len, uint8_t* dst,
                                       size_t dst_cap, uint16_t* hash) {
  if (!hash || src_len > 65535u) return 0;
  for (size_t i = 0; i < DCT3_XFER_HASH; ++i) hash[i] = 0;
  size_t ip = 0, anchor = 0, op = 0;
  while (ip + 12 <= src_len) {
    const uint32_t v = dct3_xfer_rd32le(src + ip);
    const size_t h = ((v * 2654435761u) >> 20) & (DCT3_XFER_HASH - 1u);
    const size_t ref = hash[h] ? (size_t)(hash[h] - 1u) : (size_t)-1;
    hash[h] = (uint16_t)(ip + 1u);
    if (ref == (size_t)-1 || ip - ref > 65535u ||
        dct3_xfer_rd32le(src + ref) != v) {
      ++ip;
      continue;
    }
    size_t match = 4;
    while (ip + match < src_len && src[ref + match] == src[ip + match]) ++match;
    const size_t lit = ip - anchor;
    const size_t mcode = match - 4;
    const uint8_t token = (uint8_t)((lit < 15 ? lit : 15) << 4) | (uint8_t)(mcode < 15 ? mcode : 15);
    if (op >= dst_cap) return 0;
    dst[op++] = token;
    if (lit >= 15) {
      size_t rem = lit - 15;
      while (rem >= 255) {
        if (op >= dst_cap) return 0;
        dst[op++] = 255;
        rem -= 255;
      }
      if (op >= dst_cap) return 0;
      dst[op++] = (uint8_t)rem;
    }
    if (lit > dst_cap - op || lit > src_len - anchor) return 0;
    for (size_t i = 0; i < lit; ++i) dst[op++] = src[anchor + i];
    if (dst_cap - op < 2) return 0;
    const uint16_t off = (uint16_t)(ip - ref);
    dst[op++] = (uint8_t)off;
    dst[op++] = (uint8_t)(off >> 8);
    if (mcode >= 15) {
      size_t rem = mcode - 15;
      while (rem >= 255) {
        if (op >= dst_cap) return 0;
        dst[op++] = 255;
        rem -= 255;
      }
      if (op >= dst_cap) return 0;
      dst[op++] = (uint8_t)rem;
    }
    ip += match;
    anchor = ip;
  }
  /* Literals-only final sequence. */
  const size_t lit = src_len - anchor;
  if (op >= dst_cap) return 0;
  dst[op++] = (uint8_t)((lit < 15 ? lit : 15) << 4);
  if (lit >= 15) {
    size_t rem = lit - 15;
    while (rem >= 255) {
      if (op >= dst_cap) return 0;
      dst[op++] = 255;
      rem -= 255;
    }
    if (op >= dst_cap) return 0;
    dst[op++] = (uint8_t)rem;
  }
  if (lit > dst_cap - op) return 0;
  for (size_t i = 0; i < lit; ++i) dst[op++] = src[anchor + i];
  return op;
}

/*
 * Build a complete framed block: LZ4 when it is strictly smaller, otherwise
 * an uncompressed frame. Both forms keep the same 28-byte header and CRCs.
 * Returns the total frame length, or 0 if the caller's buffer is too small.
 */
static inline size_t dct3_xfer_build(const uint8_t* raw, size_t raw_len, uint8_t* frame,
                                     size_t frame_cap, uint16_t* hash) {
  if (raw_len > DCT3_XFER_MAX_RAW || frame_cap < DCT3_XFER_HEADER ||
      raw_len > frame_cap - DCT3_XFER_HEADER)
    return 0;
  const uint32_t raw_crc = dct3_xfer_crc32(raw, raw_len);
  const size_t comp = dct3_lz4_compress(raw, raw_len, frame + DCT3_XFER_HEADER,
                                        frame_cap - DCT3_XFER_HEADER, hash);
  if (comp && comp < raw_len) {
    dct3_xfer_header(frame, DCT3_XFER_LZ4, (uint32_t)raw_len, (uint32_t)comp, raw_crc,
                     dct3_xfer_crc32(frame + DCT3_XFER_HEADER, comp));
    return DCT3_XFER_HEADER + comp;
  }
  for (size_t i = 0; i < raw_len; ++i) frame[DCT3_XFER_HEADER + i] = raw[i];
  dct3_xfer_header(frame, DCT3_XFER_RAW, (uint32_t)raw_len, (uint32_t)raw_len, raw_crc, raw_crc);
  return DCT3_XFER_HEADER + raw_len;
}

/*
 * Validate and decode one complete frame (including header). Returns 1 when
 * framing, both CRCs, codec and exact lengths are all valid. On success
 * *out_len is written. The output is never written beyond out_cap.
 */
static inline int dct3_xfer_parse(const uint8_t* frame, size_t frame_len, uint8_t* out,
                                  size_t out_cap, size_t* out_len, uint32_t* codec_out,
                                  uint32_t* wire_len_out) {
  if (!frame || !out || frame_len < DCT3_XFER_HEADER) return 0;
  if (dct3_xfer_get32(frame) != DCT3_XFER_PREFIX ||
      dct3_xfer_get32(frame + 4) != DCT3_XFER_MAGIC)
    return 0;
  const uint32_t codec = dct3_xfer_get32(frame + 8);
  const uint32_t raw_len = dct3_xfer_get32(frame + 12);
  const uint32_t wire_len = dct3_xfer_get32(frame + 16);
  const uint32_t raw_crc = dct3_xfer_get32(frame + 20);
  const uint32_t wire_crc = dct3_xfer_get32(frame + 24);
  if (raw_len > out_cap || wire_len > DCT3_XFER_MAX_RAW + 64u ||
      frame_len != DCT3_XFER_HEADER + wire_len)
    return 0;
  if (dct3_xfer_crc32(frame + DCT3_XFER_HEADER, wire_len) != wire_crc) return 0;
  size_t produced = 0;
  if (codec == DCT3_XFER_LZ4) {
    if (!dct3_lz4_decompress(frame + DCT3_XFER_HEADER, wire_len, out, out_cap, &produced) ||
        produced != raw_len)
      return 0;
  } else if (codec == DCT3_XFER_RAW && wire_len == raw_len) {
    for (uint32_t i = 0; i < raw_len; ++i) out[i] = frame[DCT3_XFER_HEADER + i];
    produced = raw_len;
  } else {
    return 0;
  }
  if (dct3_xfer_crc32(out, produced) != raw_crc) return 0;
  if (out_len) *out_len = produced;
  if (codec_out) *codec_out = codec;
  if (wire_len_out) *wire_len_out = wire_len;
  return 1;
}
