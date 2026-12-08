#pragma once

#include "../../src/dictionary_layout.hpp"
#include "../../src/io_layout.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace host_bandwidth {

class Traffic {
public:
  void add_frame(uint64_t size) {
    read_bytes_ += align(size, DICT_AXI_WORD_BYTES) + sizeof(uint32_t);
  }

  void add_dictionary(uint64_t size, uint64_t hash_image_bytes) {
    read_bytes_ += DICT_ENTROPY_TABLE_BYTES;
    if (size != 0)
      read_bytes_ += hash_image_bytes + align(size, DICT_AXI_WORD_BYTES);
  }

  void add_block(const AssemblyPlan &plan, const uint8_t *raw_slot) {
    using namespace frame_assembly;
    check(plan.raw_literal_offset <= RAW_PREFIX &&
          plan.encoded_offset <= ENCODED_PREFIX &&
          plan.sequence_table_offset <= SEQUENCE_PREFIX);
    const unsigned raw_prefix = RAW_PREFIX - plan.raw_literal_offset;
    check(raw_prefix > plan.raw_block_header_size);
    const unsigned header_bytes = raw_prefix - plan.raw_block_header_size;
    check(header_bytes <= 3);
    const auto *header = raw_slot + plan.raw_literal_offset + plan.raw_block_header_size;
    uint32_t raw_header = 0;
    for (unsigned i = 0; i < header_bytes; ++i)
      raw_header |= uint32_t(header[i]) << (8 * i);
    check((raw_header & 3) <= 1);
    const uint64_t literals = raw_header >> (header_bytes == 1 ? 3 : 4);
    check(literals <= plan.source_size && plan.source_size <= ZSTD_BLOCK_SIZE);
    add_write(burst_bytes(literals, ZSTD_CFG_RAW_LITERAL_BURST_BEATS * OUTPUT_AXI_BYTES));

    const unsigned encoded_prefix = ENCODED_PREFIX - plan.encoded_offset;
    check(plan.literal_size[0] >= encoded_prefix);
    for (unsigned lane = 0; lane < 4; ++lane) {
      const uint64_t size = plan.literal_size[lane] - (lane == 0 ? encoded_prefix : 0);
      const uint64_t written = burst_bytes(size, ZSTD_CFG_LIT_ENC_BURST_BEATS * OUTPUT_AXI_BYTES);
      check(written <= LIT_ENCODED_STRIDE_BYTES);
      add_write(written);
    }

    const unsigned huf_burst = ZSTD_CFG_LIT_HEADER_BURST_BEATS * OUTPUT_AXI_BYTES;
    if (plan.table_size && plan.table_offset >= TABLE_PREFIX) {
      const uint64_t end = uint64_t(plan.table_offset) + plan.table_size;
      check(end >= TABLE_PREFIX + TABLE_FSE_OFFSET);
      const uint64_t written = burst_bytes(end - TABLE_PREFIX, huf_burst);
      check(written <= LIT_HEADER_STRIDE_BYTES);
      add_write(written);
    } else {
      // The unselected FSE candidate's length is absent from the assembly plan.
      add_write_range(burst_bytes(TABLE_FSE_OFFSET, huf_burst), LIT_HEADER_STRIDE_BYTES);
    }

    const unsigned seq_prefix = SEQUENCE_PREFIX - plan.sequence_table_offset;
    check(seq_prefix >= 1 && seq_prefix <= 4 && plan.sequence_table_size >= seq_prefix);
    const unsigned header_burst = ZSTD_CFG_SEQ_HEADER_BURST_BEATS * OUTPUT_AXI_BYTES;
    const unsigned payload_burst = ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS * SEQ_OUTPUT_AXI_BYTES;
    if (seq_prefix == 1) {
      // A zero-sequence header conceals both writers' payload lengths.
      add_write_range(header_burst, SEQ_HEADER_STRIDE_BYTES);
      add_write_range(payload_burst, SEQ_PAYLOAD_STRIDE_BYTES);
    } else {
      const uint64_t written = burst_bytes(plan.sequence_table_size - seq_prefix, header_burst);
      check(written <= SEQ_HEADER_STRIDE_BYTES);
      add_write(written);
      add_write(std::min<uint64_t>(burst_bytes(plan.sequence_size, payload_burst),
                                   SEQ_PAYLOAD_STRIDE_BYTES));
    }
    const unsigned prefix_writes = 2 + (plan.table_size != 0) + (encoded_prefix != 0);
    add_write(64 * prefix_writes + sizeof(AssemblyPlan));
  }

  uint64_t reads() const { return read_bytes_; }
  uint64_t write_upper() const { return write_upper_; }

private:
  static uint64_t align(uint64_t bytes, uint64_t width) {
    return (bytes + width - 1) / width * width;
  }
  static uint64_t burst_bytes(uint64_t bytes, uint64_t width) {
    // Each writer emits at least one burst even for an empty stream.
    return align(std::max<uint64_t>(bytes, 1), width);
  }
  static void check(bool valid) {
    if (!valid)
      throw std::runtime_error("Cannot reconstruct AXI traffic from the assembly plan");
  }
  void add_write_range(uint64_t lower, uint64_t upper) {
    check(lower <= upper);
    write_upper_ += upper;
  }
  void add_write(uint64_t bytes) { write_upper_ += bytes; }

  uint64_t read_bytes_ = 0;
  uint64_t write_upper_ = 0;
};

} // namespace host_bandwidth
