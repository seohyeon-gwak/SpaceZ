#pragma once
#include <stdint.h>
#include <cassert>

struct AssemblyPlan {
  uint32_t dispatch_index;
  uint32_t raw_block;
  uint32_t literal_encoded;
  uint32_t source_size;
  uint32_t raw_block_header_size;
  uint32_t raw_literal_offset, raw_literal_size;
  uint32_t table_offset, table_size;
  uint32_t encoded_offset;
  uint32_t literal_size[4];
  uint32_t sequence_table_offset, sequence_table_size, sequence_size;
};
static_assert(sizeof(AssemblyPlan) == 68, "AssemblyPlan wire ABI changed");

struct PrefixPatch {
  uint32_t index, producer;
  uint32_t line, valid;
  uint8_t bytes[64];
};
static_assert(sizeof(PrefixPatch) == 80, "PrefixPatch ABI requires 80 bytes");

struct BlockHeaderPlan {
  uint32_t compressed_size;
  uint32_t literal_mode;
  uint32_t dispatch_index;
  uint32_t raw_block;
  uint32_t source_size;
  uint32_t raw_literal_size;
  uint32_t table_offset;
  uint32_t table_size;
  uint32_t literal_size[4];
  uint32_t sequence_table_size;
  uint32_t sequence_size;
  uint8_t prefix[32];
  uint8_t jump[6];
  uint8_t sequence_header[4];
  uint8_t prefix_size;
  uint8_t jump_size;
  uint8_t sequence_header_size;
  bool compressed_rejected;
  uint8_t reserved[2];
};



struct BlockEncodingStats {
  uint32_t lit_size, lit_header_size;
  uint32_t ll_hsize, off_hsize, ml_hsize, seq_size, seq_count;
  uint16_t lit_encoded1_size, lit_encoded2_size;
  uint16_t lit_encoded3_size, lit_encoded4_size;
  uint8_t seq_modes, lit_mode;
};

namespace frame_assembly {
constexpr uint32_t TABLE_FSE_OFFSET = 128 + 64;
constexpr uint32_t TABLE_PREFIX = 64;
constexpr uint32_t ENCODED_PREFIX = 64;
constexpr uint32_t RAW_PREFIX = 64;
constexpr uint32_t SEQUENCE_PREFIX = 64;

constexpr uint32_t literal_lane_alignment(uint32_t worst_bytes, uint32_t burst_bytes) {
  uint32_t alignment = burst_bytes < 64 ? 64 : burst_bytes;
  while (alignment < worst_bytes && alignment < 4096) alignment *= 2;
  return alignment;
}

inline void append_le(uint8_t *dst, uint8_t &size, uint64_t value,
                      unsigned count) {
  for (unsigned i = 0; i < count; ++i) {
    dst[size++] = static_cast<uint8_t>(value);
    value >>= 8;
  }
}

inline void frame_header(BlockHeaderPlan &p, uint32_t file_size,
                         uint32_t dict_id, unsigned window_log) {
  const unsigned dict_code = !dict_id ? 0 : dict_id < 256 ? 1
                                            : dict_id < 65536 ? 2 : 3;
  const bool single = (uint64_t(1) << window_log) >= file_size;
  const unsigned size_code = (file_size >= 256) + (file_size >= 65792) +
                             (file_size == UINT32_MAX);
  append_le(p.prefix, p.prefix_size, 0xFD2FB528, 4);
  append_le(p.prefix, p.prefix_size,
            dict_code | (unsigned(single) << 5) | (size_code << 6), 1);
  if (!single)
    append_le(p.prefix, p.prefix_size, (window_log - 10) << 3, 1);
  append_le(p.prefix, p.prefix_size, dict_id,
            dict_code == 3 ? 4 : dict_code);
  if (size_code == 0) {
    if (single) append_le(p.prefix, p.prefix_size, file_size, 1);
  } else {
    append_le(p.prefix, p.prefix_size,
              size_code == 1 ? uint64_t(file_size - 256) : uint64_t(file_size),
              1U << size_code);
  }
}

inline BlockHeaderPlan make_plan(const BlockEncodingStats &m,
                               uint32_t dispatch_index, uint32_t block_size,
                               bool first, bool last, uint32_t file_size,
                               uint32_t dict_id, unsigned window_log,
                               uint32_t max_block_size,
                               uint8_t &whole_table_stale, bool allow_raw_block = true) {
  BlockHeaderPlan p = {};
#pragma HLS ARRAY_PARTITION variable = p.literal_size complete dim = 1
  p.dispatch_index = dispatch_index;
  p.source_size = block_size;
  if (first) {
    whole_table_stale = 0;
    frame_header(p, file_size, dict_id, window_log);
  }
  unsigned mode = m.lit_mode;
  if (whole_table_stale && mode == 3) mode = 0;
  p.literal_mode = mode;
  const bool huffman = mode >= 2;
  const unsigned weight_n = (m.lit_header_size >> 16) & 511;
  const bool raw_weights = (m.lit_header_size >> 25) & 1;
  const uint32_t tree_size = mode == 2
      ? (raw_weights ? (weight_n + 1) / 2 : m.lit_header_size & 65535) : 0;
  const uint32_t jump_size = huffman && m.lit_encoded2_size ? 6 : 0;
  const uint32_t lit_payload = huffman
      ? tree_size + (mode == 2 ? 1 : 0) + jump_size +
        m.lit_encoded1_size + m.lit_encoded2_size +
        m.lit_encoded3_size + m.lit_encoded4_size
      : mode == 1 ? 1 : m.lit_size;
  const unsigned lit_header_size = huffman
      ? 3 + (m.lit_size >= 1024) + (m.lit_size >= 16384)
      : 1 + (m.lit_size > 31) + (m.lit_size > 4095);
  const uint32_t seq_count = m.seq_count;
  const uint32_t seq_header_size = 1 + (seq_count >= 128) +
      (seq_count >= 0x7F00) + (seq_count != 0);
  const uint32_t seq_tables = seq_count
      ? m.ll_hsize + m.off_hsize + m.ml_hsize : 0;
  const uint32_t seq_payload = seq_count ? m.seq_size : 0;
  const uint32_t compressed_size = lit_header_size + lit_payload +
      seq_header_size + seq_tables + seq_payload;
  p.compressed_size = compressed_size;
  const uint32_t min_gain = (block_size >> 6) + 2;
  const uint32_t limit = block_size > min_gain ? block_size - min_gain : 0;
  p.compressed_rejected =
      compressed_size > max_block_size || compressed_size >= limit;
  p.raw_block = allow_raw_block && p.compressed_rejected;
  append_le(p.prefix, p.prefix_size,
            (uint64_t(p.raw_block ? block_size : compressed_size) << 3) |
            (p.raw_block ? 0 : 4) | unsigned(last), 3);
  if (p.raw_block) {
    if (m.lit_mode == 2) whole_table_stale = 1;
    return p;
  }
  if (m.lit_mode == 2) whole_table_stale = 0;

  uint64_t lit_header;
  if (!huffman) {
    const unsigned format = lit_header_size == 1 ? 0
                            : lit_header_size == 2 ? 1 : 3;
    lit_header = mode | (format << 2) |
        (uint64_t(m.lit_size) << (lit_header_size == 1 ? 3 : 4));
    p.raw_literal_size = mode == 1 ? 1 : m.lit_size;
  } else {
    const unsigned format = lit_header_size == 3 ? unsigned(jump_size != 0)
                            : lit_header_size == 4 ? 2 : 3;
    const unsigned compressed_shift = lit_header_size == 3 ? 14
                                       : lit_header_size == 4 ? 18 : 22;
    lit_header = mode | (format << 2) | (uint64_t(m.lit_size) << 4) |
                 (uint64_t(lit_payload) << compressed_shift);
    p.table_size = tree_size;
    p.table_offset = mode == 2 && !raw_weights ? TABLE_FSE_OFFSET : 0;
    p.literal_size[0] = m.lit_encoded1_size;
    p.literal_size[1] = m.lit_encoded2_size;
    p.literal_size[2] = m.lit_encoded3_size;
    p.literal_size[3] = m.lit_encoded4_size;
    if (jump_size) {
      append_le(p.jump, p.jump_size, m.lit_encoded1_size, 2);
      append_le(p.jump, p.jump_size, m.lit_encoded2_size, 2);
      append_le(p.jump, p.jump_size, m.lit_encoded3_size, 2);
    }
  }
  append_le(p.prefix, p.prefix_size, lit_header, lit_header_size);
  if (mode == 2)
    append_le(p.prefix, p.prefix_size, raw_weights ? 127 + weight_n : tree_size, 1);
  if (seq_count < 128) {
    append_le(p.sequence_header, p.sequence_header_size, seq_count, 1);
  } else if (seq_count < 0x7F00) {
    append_le(p.sequence_header, p.sequence_header_size, (seq_count >> 8) + 128, 1);
    append_le(p.sequence_header, p.sequence_header_size, seq_count & 255, 1);
  } else {
    append_le(p.sequence_header, p.sequence_header_size, 255, 1);
    append_le(p.sequence_header, p.sequence_header_size, seq_count - 0x7F00, 2);
  }
  if (seq_count) {
    append_le(p.sequence_header, p.sequence_header_size,
              ((m.seq_modes & 3) << 6) | (((m.seq_modes >> 2) & 3) << 4) |
              (((m.seq_modes >> 4) & 3) << 2), 1);
    p.sequence_table_size = seq_tables;
    p.sequence_size = seq_payload;
  }
  return p;
}
struct PreparedBlock {
  AssemblyPlan output;
  PrefixPatch table, encoded, raw, sequence;
};
inline void patch_range(PrefixPatch &p, uint32_t end,
                         const uint8_t *bytes, uint32_t size) {
  if (!size) return;
  const unsigned offset = end - size;
#ifndef __SYNTHESIS__
  assert(size <= 32 && end >= size && offset % 64 + size <= 64);
  assert(!p.valid || p.line == offset / 64);
#endif
  p.line = offset / 64;
  p.valid = 1;
  const unsigned start = offset % 64;
  for (unsigned i = 0; i < size; ++i)
    p.bytes[start + i] = bytes[i];
}

inline PreparedBlock prepare(const BlockEncodingStats &m, uint32_t encoded_mode,
                              uint32_t slot, uint32_t gid, uint32_t producer,
                              uint32_t block_size, bool first, bool last,
                              uint32_t file_size, uint32_t dict_id,
                              unsigned window_log, uint32_t max_block_size,
                              uint8_t &stale) {
  PreparedBlock r = {};
#pragma HLS ARRAY_PARTITION variable = r.output.literal_size complete dim = 1
  BlockEncodingStats raw_stats = m;
  raw_stats.lit_mode = m.lit_mode == 1 ? 1 : 0;
  uint8_t unused_state = 0;
  const BlockHeaderPlan raw = make_plan(raw_stats, slot, block_size, first, last,
      file_size, dict_id, window_log, max_block_size, unused_state, false);
  BlockEncodingStats encoded_stats = m;
  encoded_stats.lit_mode = encoded_mode >= 2 ? encoded_mode : 2;
  unused_state = 0;
  const BlockHeaderPlan enc = make_plan(encoded_stats, slot, block_size, first, last,
      file_size, dict_id, window_log, max_block_size, unused_state, false);
#pragma HLS ARRAY_PARTITION variable = enc.literal_size complete dim = 1
  if (first) stale = 0;
  const bool use_encoded = m.lit_mode >= 2 && !(stale && m.lit_mode == 3);
  const bool use_raw_block = use_encoded ? enc.compressed_rejected
                                        : raw.compressed_rejected;
  if (m.lit_mode == 2) stale = use_raw_block;
  BlockHeaderPlan raw_block = {};
  if (first) frame_header(raw_block, file_size, dict_id, window_log);
  append_le(raw_block.prefix, raw_block.prefix_size,
            (uint64_t(block_size) << 3) | unsigned(last), 3);

  r.raw.index = gid;
  r.raw.producer = producer;
  patch_range(r.raw, raw_block.prefix_size, raw_block.prefix, raw_block.prefix_size);
  patch_range(r.raw, RAW_PREFIX, raw.prefix, raw.prefix_size);
  r.table.index = r.encoded.index = r.sequence.index = slot;
  r.table.producer = r.encoded.producer = r.sequence.producer = producer;
  if (enc.literal_mode == 2) {
    patch_range(r.table, TABLE_PREFIX + enc.table_offset, enc.prefix, enc.prefix_size);
    patch_range(r.encoded, ENCODED_PREFIX, enc.jump, enc.jump_size);
  } else {
    uint8_t prefix[32] = {};
    for (unsigned i = 0; i < enc.prefix_size; ++i) prefix[i] = enc.prefix[i];
    for (unsigned i = 0; i < enc.jump_size; ++i) prefix[enc.prefix_size+i] = enc.jump[i];
    patch_range(r.encoded, ENCODED_PREFIX, prefix, enc.prefix_size + enc.jump_size);
  }
  patch_range(r.sequence, SEQUENCE_PREFIX, raw.sequence_header, raw.sequence_header_size);

  AssemblyPlan &o = r.output;
  o.dispatch_index = slot;
  o.raw_block = use_raw_block;
  o.literal_encoded = use_encoded;
  o.source_size = block_size;
  o.raw_block_header_size = raw_block.prefix_size;
  o.raw_literal_offset = RAW_PREFIX - raw.prefix_size;
  o.raw_literal_size = raw.prefix_size + raw.raw_literal_size;
  if (enc.literal_mode == 2) {
    o.table_offset = TABLE_PREFIX + enc.table_offset - enc.prefix_size;
    o.table_size = enc.prefix_size + enc.table_size;
  }
  const uint32_t encoded_prefix_size = enc.jump_size +
      (enc.literal_mode == 2 ? 0 : enc.prefix_size);
  o.encoded_offset = ENCODED_PREFIX - encoded_prefix_size;
  o.literal_size[0] = encoded_prefix_size + enc.literal_size[0];
  for (unsigned i = 1; i < 4; ++i) o.literal_size[i] = enc.literal_size[i];
  o.sequence_table_offset = SEQUENCE_PREFIX - raw.sequence_header_size;
  o.sequence_table_size = raw.sequence_header_size + raw.sequence_table_size;
  o.sequence_size = raw.sequence_size;
  return r;
}
}
