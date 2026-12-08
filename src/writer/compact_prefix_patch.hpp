#pragma once
#include "../frame_assembly.hpp"
#include "../zstd_config.hpp"
#include <ap_int.h>
#include <cassert>

namespace compact_prefix {
constexpr unsigned bits_for(unsigned n) {
  return n <= 1 ? 1 : 1 + bits_for(n >> 1);
}
constexpr uint64_t max_file_bytes = MAX_FILE_LOG >= 32
    ? uint64_t(UINT32_MAX) : (uint64_t(1) << MAX_FILE_LOG);
constexpr bool max_file_single = WINDOW_LOG >= 32 ||
    max_file_bytes <= (uint64_t(1) << WINDOW_LOG);
constexpr unsigned fcs_bytes = max_file_bytes == UINT32_MAX ? 8
    : max_file_bytes >= 65792 ? 4 : max_file_bytes >= 256 ? 2
    : max_file_single ? 1 : 0;
constexpr unsigned frame_bytes = 5 + !max_file_single +
    (ZSTD_DICTIONARY_ENABLED ? 4 : 0) + fcs_bytes;
constexpr uint64_t block_bytes = uint64_t(1) << BLOCK_LOG;
constexpr unsigned huf_literal_bytes = 3 + (block_bytes >= 1024) +
    (block_bytes >= 16384);
constexpr unsigned raw_literal_bytes = 1 + (block_bytes > 31) +
    (block_bytes > 4095);
constexpr unsigned sequence_bytes = 2 + (block_bytes >= 128) +
    (block_bytes >= 0x7F00);
enum Kind { Table, Encoded, Raw, Sequence };

template<Kind K> struct Patch {
  static constexpr unsigned HEAD = K == Raw ? frame_bytes + 3 : 0;
  static constexpr unsigned TAIL = K == Table ? frame_bytes + 3 + huf_literal_bytes + 1
      : K == Encoded ? frame_bytes + 3 + huf_literal_bytes + 6
      : K == Raw ? frame_bytes + 3 + raw_literal_bytes : sequence_bytes;
  static constexpr unsigned PRODUCER_BITS = K == Raw ? bits_for(LZ_MAX_SET_SIZE - 1) : 0;
  static constexpr unsigned LINE_BITS = K == Table ? 1 : 0;
  static constexpr unsigned PAYLOAD_BITS = 8 * (HEAD + TAIL);
  static constexpr unsigned WIDTH = PAYLOAD_BITS + 32 + 1 + PRODUCER_BITS + LINE_BITS;
  static_assert(HEAD + TAIL <= 64, "compact prefix regions overlap");
  ap_uint<WIDTH> bits;

  ap_uint<32> index() const {
#pragma HLS INLINE
    return bits.range(PAYLOAD_BITS + 31, PAYLOAD_BITS);
  }
  ap_uint<1> valid() const {
#pragma HLS INLINE
    return bits[PAYLOAD_BITS + 32];
  }
  unsigned producer() const {
#pragma HLS INLINE
    return K == Raw ? unsigned((bits >> (PAYLOAD_BITS + 33)) &
        ((ap_uint<WIDTH>(1) << PRODUCER_BITS) - 1)) : 0;
  }
  unsigned line() const {
#pragma HLS INLINE
    return K == Table && bits[WIDTH - 1] ? 3 : 0;
  }
  ap_uint<8> byte_at(unsigned i) const {
#pragma HLS INLINE
    ap_uint<8> value = 0;
    for (unsigned j = 0; j < HEAD + TAIL; ++j) {
#pragma HLS UNROLL
      const unsigned src = j < HEAD ? j : 64 - TAIL + j - HEAD;
      if (i == src) value |= ap_uint<8>(bits.range(j * 8 + 7, j * 8));
    }
    return value;
  }
  static Patch pack(const PrefixPatch &p) {
#pragma HLS INLINE
    Patch r;
    r.bits = 0;
    r.bits.range(PAYLOAD_BITS + 31, PAYLOAD_BITS) = p.index;
    r.bits[PAYLOAD_BITS + 32] = p.valid != 0;
    if (K == Raw) r.bits |= ap_uint<WIDTH>(p.producer) << (PAYLOAD_BITS + 33);
    if (K == Table) r.bits[WIDTH - 1] = p.line != 0;
    for (unsigned i = 0; i < HEAD + TAIL; ++i) {
#pragma HLS UNROLL
      const unsigned src = i < HEAD ? i : 64 - TAIL + i - HEAD;
      r.bits.range(i * 8 + 7, i * 8) = p.bytes[src];
    }
#ifndef __SYNTHESIS__
    assert(p.valid <= 1);
    assert(!p.valid || (K == Table ? p.line == 0 || p.line == 3 : p.line == 0));
    assert(K != Raw || p.producer < LZ_MAX_SET_SIZE);
    for (unsigned i = HEAD; i < 64 - TAIL; ++i) assert(p.bytes[i] == 0);
#endif
    return r;
  }
};
}
using TablePrefixPatch = compact_prefix::Patch<compact_prefix::Table>;
using EncodedPrefixPatch = compact_prefix::Patch<compact_prefix::Encoded>;
using RawPrefixPatch = compact_prefix::Patch<compact_prefix::Raw>;
using SequencePrefixPatch = compact_prefix::Patch<compact_prefix::Sequence>;
