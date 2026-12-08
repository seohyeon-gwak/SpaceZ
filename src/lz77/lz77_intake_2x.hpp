#pragma once
#include "lz77_2x.hpp"
#include "../entropy/entropy_preprocess.hpp"
#include "../writer/bitstream_writer.hpp"

static void increment_literal_2x(hls::write_lock<literal_counts_t> &hist,
    ap_uint<8> symbol, ap_uint<256> &seen, ap_uint<8> recent_symbol[4],
    ap_uint<LITERAL_COUNT_WIDTH> recent_count[4], ap_uint<1> recent_valid[4]) {
#pragma HLS INLINE
  ap_uint<LITERAL_COUNT_WIDTH> value = 0;
  bool hit = false;
  for (int i = 3; i >= 0; --i) {
#pragma HLS UNROLL
    if (recent_valid[i] && recent_symbol[i] == symbol) {
      value = recent_count[i]; hit = true;
    }
  }
  if (!hit && seen[symbol]) value = hist[symbol];
  ++value;
  hist[symbol] = value;
  seen[symbol] = 1;
  for (int i = 3; i > 0; --i) {
#pragma HLS UNROLL
    recent_symbol[i] = recent_symbol[i-1]; recent_count[i] = recent_count[i-1];
    recent_valid[i] = recent_valid[i-1];
  }
  recent_symbol[0] = symbol; recent_count[0] = value; recent_valid[0] = 1;
}

struct LiteralBufferWord2x {
  literal_buffer_word_t data;
  ap_uint<1> end;
};
constexpr unsigned LITERAL_WRITE_STAGE_DEPTH = LITERAL_BUFFER_PACK_WORDS + 1;

template <int PID = 0>
void count_literal_histograms_2x(ap_uint<32> block_num,
    hls::stream<LiteralPack2> &in,
    hls::stream_of_blocks<literal_counts_t> &counts0_out,
    hls::stream_of_blocks<literal_counts_t> &counts1_out,
    hls::stream<LiteralBufferWord2x> &buffer_words,
    hls::stream<LitBlockContext> &contexts,
    hls::stream<LiteralPack2> &raw_out,
    hls::stream<ap_uint<32>> &file_blocks) {
#pragma HLS INLINE off
  ap_uint<32> blocks_left = 0;
  for (ap_uint<32> block = 0; block < block_num; ++block) {
    LitBlockContext context{};
    context.largest_count = 0;
    context.first_block_of_file = blocks_left == 0;
    if (context.first_block_of_file) blocks_left = file_blocks.read();
    --blocks_left;
    {
      hls::write_lock<literal_counts_t> hist0(counts0_out);
      hls::write_lock<literal_counts_t> hist1(counts1_out);
      ap_uint<256> seen0 = 0, seen1 = 0;
      ap_uint<8> symbol0[4] = {}, symbol1[4] = {};
      ap_uint<LITERAL_COUNT_WIDTH> count0[4] = {}, count1[4] = {};
      ap_uint<1> valid0[4] = {0,0,0,0}, valid1[4] = {0,0,0,0};
#pragma HLS ARRAY_PARTITION variable = symbol0 complete
#pragma HLS ARRAY_PARTITION variable = symbol1 complete
#pragma HLS ARRAY_PARTITION variable = count0 complete
#pragma HLS ARRAY_PARTITION variable = count1 complete
#pragma HLS ARRAY_PARTITION variable = valid0 complete
#pragma HLS ARRAY_PARTITION variable = valid1 complete
      ap_uint<32> total = 0;
      ap_uint<3> lane = 0;
      ap_uint<8> max_symbol = 0;
      literal_buffer_word_t word = 0;
    count_literals_2x_loop:
      while (true) {
#pragma HLS PIPELINE II = 1
        // Four recent updates are forwarded before reading histogram RAM.
#pragma HLS DEPENDENCE variable = counts0_out type = inter direction = RAW distance = 5 true
#pragma HLS DEPENDENCE variable = counts1_out type = inter direction = RAW distance = 5 true
        const LiteralPack2 packet = in.read();
        if (packet.end) break;
        raw_out.write(packet);
        const ap_uint<8> a = packet.bytes.range(7, 0), b = packet.bytes.range(15, 8);
        increment_literal_2x(hist0, a, seen0, symbol0, count0, valid0);
        if (packet.count == 2) increment_literal_2x(hist1, b, seen1, symbol1, count1, valid1);
        if (a > max_symbol) max_symbol = a;
        if (packet.count == 2 && b > max_symbol) max_symbol = b;
        const ap_uint<16> data = packet.count == 1 ? (ap_uint<16>)a : packet.bytes;
        const ap_uint<80> merged = (ap_uint<80>)word | ((ap_uint<80>)data << ((ap_uint<6>)lane * 8));
        const ap_uint<4> next_lane = (ap_uint<4>)lane + packet.count;
        if (next_lane >= 8) {
          buffer_words.write(LiteralBufferWord2x{merged.range(63, 0), 0});
          word = merged.range(79, 64);
        } else word = merged.range(63, 0);
        lane = next_lane;
        total += packet.count;
      }
      if (lane != 0) buffer_words.write(LiteralBufferWord2x{word, 0});
      buffer_words.write(LiteralBufferWord2x{0, 1});
      context.total_count = total; context.max_symbol = max_symbol;
      context.count_tag = seen0; context.count_tag1 = seen1;
      raw_out.write(LiteralPack2{0, 0, 1});
    }
    contexts.write(context);
  }
}

template <int PID = 0>
void store_literal_buffer_2x(ap_uint<32> block_num,
    hls::stream<LiteralBufferWord2x> &words,
    hls::stream_of_blocks<literal_buffer_t> &buffers) {
#pragma HLS INLINE off
  for (ap_uint<32> block = 0; block < block_num; ++block) {
    hls::write_lock<literal_buffer_t> buffer(buffers);
    ap_uint<32> index = 0;
  store_literal_words:
    while (true) {
#pragma HLS PIPELINE II = 1
      const LiteralBufferWord2x word = words.read();
      if (word.end) break;
      buffer[index++] = word.data;
    }
  }
}

template <int PID = 0>
void count_literals_2x(ap_uint<32> block_num,
    hls::stream<LiteralPack2> &in,
    hls::stream_of_blocks<literal_counts_t> &counts0_out,
    hls::stream_of_blocks<literal_counts_t> &counts1_out,
    hls::stream_of_blocks<literal_buffer_t> &buffer_out,
    hls::stream<LitBlockContext> &contexts,
    hls::stream<LiteralPack2> &raw_out,
    hls::stream<ap_uint<32>> &file_blocks) {
#pragma HLS INLINE
  hls::stream<LiteralBufferWord2x> buffer_words;
#pragma HLS STREAM variable = buffer_words depth = LITERAL_WRITE_STAGE_DEPTH
#pragma HLS AGGREGATE variable = buffer_words compact = bit
#pragma HLS BIND_STORAGE variable = buffer_words type = fifo impl = bram
  count_literal_histograms_2x<PID>(block_num, in, counts0_out, counts1_out,
      buffer_words, contexts, raw_out, file_blocks);
  store_literal_buffer_2x<PID>(block_num, buffer_words, buffer_out);
}

static void raw_literal_writer_pack_2x(ap_uint<32> blocks,
    hls::stream<LiteralPack2> &in,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &out) {
#pragma HLS INLINE off
  for (ap_uint<32> b = 0; b < blocks; ++b) {
    ap_uint<8> lane = 0;
    OutputAxiWord word = 0, pending = 0;
    ap_uint<1> has_pending = 0;
    ap_uint<32> word_count = 0;
  raw_literal_writer_2x_loop:
    while (true) {
#pragma HLS PIPELINE II = 1
      const LiteralPack2 packet = in.read();
      if (packet.end) break;
      const ap_uint<16> data = packet.count == 1 ? (ap_uint<16>)packet.bytes.range(7, 0) : packet.bytes;
      const ap_uint<OUTPUT_AXI_BITS + 16> merged = (ap_uint<OUTPUT_AXI_BITS + 16>)word |
          ((ap_uint<OUTPUT_AXI_BITS + 16>)data << ((ap_uint<11>)lane * 8));
      const ap_uint<9> next_lane = (ap_uint<9>)lane + packet.count;
      if (next_lane >= OUTPUT_AXI_BYTES) {
        emit_out_word<OUTPUT_AXI_BITS>(out, merged.range(OUTPUT_AXI_BITS-1, 0), pending, has_pending, word_count);
        word = merged.range(OUTPUT_AXI_BITS+15, OUTPUT_AXI_BITS);
        lane = next_lane - OUTPUT_AXI_BYTES;
      } else {
        word = merged.range(OUTPUT_AXI_BITS-1, 0); lane = next_lane;
      }
    }
    if (lane != 0) emit_out_word<OUTPUT_AXI_BITS>(out, word, pending, has_pending, word_count);
    emit_last_out_word<OUTPUT_AXI_BITS, RAW_LITERAL_BURST_BEATS>(out, pending, has_pending, word_count);
  }
}

#if ZSTD_MULTI_ENGINE
template <int PID>
void entropy_intake_2x(ap_uint<32> src_size, ap_uint<32> blocks,
    hls::stream<LiteralPack2> &literals,
    hls::stream<SeqValPack<lit_type>> &ll, hls::stream<SeqValPack<off_type>> &off,
    hls::stream<SeqValPack<ml_type>> &ml, hls::stream<SeqPack> &sequences,
    hls::stream<ap_uint<32>> &lit_blocks, hls::stream<ap_uint<32>> &ll_blocks,
    hls::stream<ap_uint<32>> &off_blocks, hls::stream<ap_uint<32>> &ml_blocks,
    hls::stream_of_blocks<literal_counts_t> &literal_counts,
    hls::stream_of_blocks<literal_counts_t> &literal_counts1,
    hls::stream_of_blocks<literal_buffer_t> &literal_buffer,
    hls::stream<LitBlockContext> &literal_context, hls::stream<LiteralPack2> &raw,
    hls::stream_of_blocks<ll_counts_t> &ll_counts, hls::stream<CountBlockContext<MaxLL>> &ll_context,
    hls::stream_of_blocks<off_counts_t> &off_counts, hls::stream<CountBlockContext<MaxOff>> &off_context,
    hls::stream_of_blocks<ml_counts_t> &ml_counts, hls::stream<CountBlockContext<MaxML>> &ml_context,
    hls::stream_of_blocks<sequence_buffer_t> &sequence_buffer,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_counts,
    hls::stream<BlockTask> &tasks, hls::stream<BlockTask> &ready) {
#pragma HLS INLINE
  count_literals_2x<PID>(blocks, literals, literal_counts, literal_counts1, literal_buffer, literal_context, raw, lit_blocks);
  count_sequence_symbols<ll_counts_t, lit_type, MaxLL>(src_size, blocks, ll, ll_counts, ll_context, ll_blocks);
  count_sequence_symbols<off_counts_t, off_type, MaxOff>(src_size, blocks, off, off_counts, off_context, off_blocks);
  count_sequence_symbols<ml_counts_t, ml_type, MaxML>(src_size, blocks, ml, ml_counts, ml_context, ml_blocks);
  buffer_sequences(src_size, blocks, sequences, sequence_buffer, sequence_counts, tasks, ready);
}
#endif
