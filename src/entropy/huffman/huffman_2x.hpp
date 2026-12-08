#pragma once
#include "literal_2x_consumer.hpp"
#include "../../writer/bitstream_writer.hpp"

struct HufLiteralPair {
  ap_uint<16> bytes;
  ap_uint<2> count;
  ap_uint<1> end;
};
constexpr unsigned HUF_PAIR_BITS = 2 * HUF_LANE_BITS_PER_LITERAL;
constexpr unsigned HUF_REPLAY_COUNT_WIDTH = clog2(MAX_LITERALS_SIZE + 1);
using HufReplayCount = ap_uint<HUF_REPLAY_COUNT_WIDTH>;
constexpr unsigned HUF_REPLAY_MAX_PAIRS = (HUF_LANE_MAX_LITERALS + 1) / 2;
constexpr unsigned HUF_REPLAY_PAIR_COUNT_WIDTH = clog2(HUF_REPLAY_MAX_PAIRS + 1);
using HufReplayPairCount = ap_uint<HUF_REPLAY_PAIR_COUNT_WIDTH>;
using HufReplayAddress = ap_uint<clog2(LITERAL_BUFFER_PACK_WORDS + 1)>;
struct HufBitstreamPair {
  ap_uint<HUF_PAIR_BITS> bits;
  ap_uint<clog2(HUF_PAIR_BITS + 1)> length;
  ap_uint<1> end;
  ap_uint<1> is_raw;
};

static void fetch_huf2x_words(hls::read_lock<literal_buffer_t> &buffer,
    HufReplayCount total, ap_uint<8> mode,
    hls::stream<literal_buffer_word_t> &w0, hls::stream<literal_buffer_word_t> &w1,
    hls::stream<literal_buffer_word_t> &w2, hls::stream<literal_buffer_word_t> &w3) {
#pragma HLS INLINE off
  HufReplayAddress address[4], left[4];
#pragma HLS ARRAY_PARTITION variable = address complete
#pragma HLS ARRAY_PARTITION variable = left complete
  const HufReplayCount size = total;
  const HufReplayCount segment = total < 256 ? size : HufReplayCount((size + 3) >> 2);
  for (unsigned s = 0; s < 4; ++s) {
#pragma HLS UNROLL
    const HufReplayCount start = s * segment;
    const HufReplayCount length = mode != set_compressed ? HufReplayCount(0)
        : total < 256 ? (s == 0 ? size : HufReplayCount(0))
        : s == 3 ? HufReplayCount(size - start) : segment;
    address[s] = length != 0 ? HufReplayAddress((start + length - 1) >> 3) : HufReplayAddress(0);
    left[s] = length != 0 ? HufReplayAddress(address[s] - (start >> 3) + 1) : HufReplayAddress(0);
  }
  ap_uint<2> lane = 0;
huf2x_fetch_words:
  while (left[0] != 0 || left[1] != 0 || left[2] != 0 || left[3] != 0) {
#pragma HLS PIPELINE II = 1
    if (left[lane] != 0) {
      const literal_buffer_word_t word = buffer[address[lane]];
      --address[lane]; --left[lane];
      if (lane == 0) w0.write(word);
      else if (lane == 1) w1.write(word);
      else if (lane == 2) w2.write(word);
      else w3.write(word);
    }
    ++lane;
  }
}

template <unsigned LANE>
static void emit_huf2x_pairs(HufReplayCount total, ap_uint<8> mode,
    hls::stream<literal_buffer_word_t> &words, hls::stream<HufLiteralPair> &out) {
#pragma HLS INLINE off
  const HufReplayCount size = total;
  const HufReplayCount segment = total < 256 ? size : HufReplayCount((size + 3) >> 2);
  const HufReplayCount start = LANE * segment;
  const HufReplayCount length = mode != set_compressed ? HufReplayCount(0)
      : total < 256 ? (LANE == 0 ? size : HufReplayCount(0))
      : LANE == 3 ? HufReplayCount(size - start) : segment;
  HufReplayPairCount pairs_left = (length + 1) >> 1;
  const bool odd_tail = length[0];
  ap_uint<3> offset = start + length - 1;
  literal_buffer_word_t current = 0;
  if (length != 0) {
    current = words.read();
  huf2x_emit_pairs:
    while (true) {
#pragma HLS PIPELINE II = 1
      const bool last_pair = pairs_left == 1;
      const ap_uint<2> count = last_pair && odd_tail ? 1 : 2;
      const ap_uint<8> b0 = current >> (ap_uint<6>(offset) << 3);
      ap_uint<8> b1 = 0;
      const bool next_needed = offset < 2 &&
          (!last_pair || (offset == 0 && !odd_tail));
      literal_buffer_word_t next = 0;
      if (next_needed) next = words.read();
      if (count == 2)
        b1 = offset == 0 ? ap_uint<8>(next >> 56)
            : ap_uint<8>(current >> (ap_uint<6>(offset - 1) << 3));
      if (next_needed) current = next;
      offset -= 2;
      --pairs_left;
      out.write(HufLiteralPair{ap_uint<16>(b0) | (ap_uint<16>(b1) << 8), count, 0});
      if (last_pair) break;
    }
  }
  out.write(HufLiteralPair{0, 0, 1});
}

static void replay_literal_buffer_huf2x(
    hls::read_lock<literal_buffer_t> &buffer, HufReplayCount total,
    ap_uint<8> mode, hls::stream<HufLiteralPair> &out0,
    hls::stream<HufLiteralPair> &out1, hls::stream<HufLiteralPair> &out2,
    hls::stream<HufLiteralPair> &out3) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
  hls::stream<literal_buffer_word_t> w0, w1, w2, w3;
#pragma HLS STREAM variable = w0 depth = 4
#pragma HLS STREAM variable = w1 depth = 4
#pragma HLS STREAM variable = w2 depth = 4
#pragma HLS STREAM variable = w3 depth = 4
  fetch_huf2x_words(buffer, total, mode, w0, w1, w2, w3);
  emit_huf2x_pairs<0>(total, mode, w0, out0);
  emit_huf2x_pairs<1>(total, mode, w1, out1);
  emit_huf2x_pairs<2>(total, mode, w2, out2);
  emit_huf2x_pairs<3>(total, mode, w3, out3);
}

template <int I, int N> struct ReplayHuf2x {
  static void go(const LitReplay2xContext &c,
      hls::stream_of_blocks<literal_buffer_t> buffers[N],
      hls::stream<HufLiteralPair> &r0, hls::stream<HufLiteralPair> &r1,
      hls::stream<HufLiteralPair> &r2, hls::stream<HufLiteralPair> &r3) {
#pragma HLS INLINE
    if (c.producer == I) {
      hls::read_lock<literal_buffer_t> buffer(buffers[I]);
      replay_literal_buffer_huf2x(buffer, c.context.total_count, c.mode, r0, r1, r2, r3);
    } else ReplayHuf2x<I+1, N>::go(c, buffers, r0, r1, r2, r3);
  }
};
template <int N> struct ReplayHuf2x<N, N> {
  static void go(const LitReplay2xContext &, hls::stream_of_blocks<literal_buffer_t>[N],
      hls::stream<HufLiteralPair> &, hls::stream<HufLiteralPair> &,
      hls::stream<HufLiteralPair> &, hls::stream<HufLiteralPair> &) {}
};
template <int N>
void reverse_literals_huf2x(ap_uint<32> blocks, hls::stream<LitReplay2xContext> &contexts,
    hls::stream_of_blocks<literal_buffer_t> buffers[N],
    hls::stream<HufLiteralPair> &r0, hls::stream<HufLiteralPair> &r1,
    hls::stream<HufLiteralPair> &r2, hls::stream<HufLiteralPair> &r3,
    hls::stream<ap_uint<32>> &sizes) {
#pragma HLS INLINE off
    for (ap_uint<32> b = 0; b < blocks; ++b) {
      const LitReplay2xContext c = contexts.read();
      ReplayHuf2x<0, N>::go(c, buffers, r0, r1, r2, r3);
      sizes.write(c.context.total_count);
    }
}

void literal_encoded_writer_huf2x(ap_uint<32> blocks,
    hls::stream<HufBitstreamPair> &input, hls::stream<ap_uint<32>> &sizes,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &words) {
#pragma HLS INLINE off
  static_assert(HUF_PAIR_BITS <= OUTPUT_AXI_BITS, "At most one output word per pair");
  static_assert(BIT_BUFFER_BITS >= OUTPUT_AXI_BITS - 1 + HUF_PAIR_BITS,
                "accumulator too narrow for remainder and pair");
  for (ap_uint<32> b = 0; b < blocks; ++b) {
    BitBufferWord buffer = 0;
    BitBufferLen length = 0;
    ap_uint<32> total = 0, word_count = 0;
    OutputAxiWord pending = 0;
    ap_uint<1> has_pending = 0;
  huf2x_pack:
    while (true) {
#pragma HLS PIPELINE II = 1
      const HufBitstreamPair p = input.read();
      if (p.end) {
        if (!p.is_raw && total != 0) { buffer[length] = 1; ++length; ++total; }
        break;
      }
      if (p.length != 0) {
        const BitBufferWord mask = (BitBufferWord(1) << p.length) - 1;
        buffer |= (BitBufferWord(p.bits) & mask) << length;
        length += p.length; total += p.length;
      }
      if (length >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(words, buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending, has_pending, word_count);
        buffer >>= OUTPUT_AXI_BITS; length -= OUTPUT_AXI_BITS;
      }
    }
    if (length != 0)
      emit_out_word<OUTPUT_AXI_BITS>(words, buffer.range(OUTPUT_AXI_BITS - 1, 0),
          pending, has_pending, word_count);
    emit_last_out_word<OUTPUT_AXI_BITS, LIT_ENC_BURST_BEATS>(words, pending, has_pending, word_count);
    sizes.write((total + 7) >> 3);
  }
}
