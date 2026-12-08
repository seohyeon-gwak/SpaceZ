#pragma once
#include "../engine_select.hpp"
#include "huf_tables.hpp"
#include "huf_early_raw.hpp"

struct LitSort2xContext {
  LitBlockContext context;
  prod_id_t producer;
  ap_uint<1> early_raw = 0;
};

struct LitReplay2xContext {
  LitBlockContext context;
  prod_id_t producer;
  ap_uint<8> mode;
};

template <int I, int N> struct ReadLiteralCounts2x {
  static void go(prod_id_t producer, hls::stream<LitBlockContext> contexts[N],
                 hls::stream_of_blocks<literal_counts_t> hist0[N],
                 hls::stream_of_blocks<literal_counts_t> hist1[N],
                 hls::stream<LitSort2xContext> &out_context,
                 hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &counts) {
#pragma HLS INLINE
    if (producer == I) {
      const LitBlockContext c = contexts[I].read();
      hls::read_lock<literal_counts_t> a(hist0[I]);
      hls::read_lock<literal_counts_t> b(hist1[I]);
      out_context.write(LitSort2xContext{c, producer});
      const ap_uint<9> entries = c.total_count == 0
                                     ? (ap_uint<9>)0
                                     : (ap_uint<9>)((ap_uint<9>)c.max_symbol + 1);
    merge_literal_counts:
      for (ap_uint<9> symbol = 0; symbol < entries; ++symbol) {
#pragma HLS PIPELINE II = 1
        const ap_uint<LITERAL_COUNT_WIDTH> x =
            c.count_tag[symbol] ? a[symbol] : (ap_uint<LITERAL_COUNT_WIDTH>)0;
        const ap_uint<LITERAL_COUNT_WIDTH> y =
            c.count_tag1[symbol] ? b[symbol] : (ap_uint<LITERAL_COUNT_WIDTH>)0;
        counts.write(x + y);
      }
    } else
      ReadLiteralCounts2x<I + 1, N>::go(producer, contexts, hist0, hist1, out_context,
                                        counts);
  }
};

template <int N> struct ReadLiteralCounts2x<N, N> {
  static void go(prod_id_t, hls::stream<LitBlockContext>[N],
                 hls::stream_of_blocks<literal_counts_t>[N],
                 hls::stream_of_blocks<literal_counts_t>[N],
                 hls::stream<LitSort2xContext> &,
                 hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &) {}
};

template <int N>
void emit_literal_counts_2x(ap_uint<32> blocks, hls::stream<prod_id_t> &route,
                            hls::stream<LitBlockContext> contexts[N],
                            hls::stream_of_blocks<literal_counts_t> hist0[N],
                            hls::stream_of_blocks<literal_counts_t> hist1[N],
                            hls::stream<LitSort2xContext> &out_context,
                            hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &counts) {
#pragma HLS INLINE off
  for (ap_uint<32> block = 0; block < blocks; ++block)
    ReadLiteralCounts2x<0, N>::go(route.read(), contexts, hist0, hist1, out_context,
                                  counts);
}

static void sort_literal_counts_radix_2x(
    ap_uint<32> blocks, hls::stream<LitSort2xContext> &contexts,
    hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &counts,
    hls::stream<LitReplay2xContext> &replay,
    hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &sorted_counts,
    hls::stream<HufNode> &sorted_nodes, hls::stream<ap_uint<8>> &modes,
    hls::stream<ap_uint<1>> &first_blocks) {
#pragma HLS INLINE
  HufNode data_A[HUF_NUM_ELEMENTS], data_B[HUF_NUM_ELEMENTS];
  ap_uint<9> digit_histogram[HUF_RADIX_SIZE];
radix_init_histogram:
  for (HufRadixIndex i = 0; i < HUF_RADIX_SIZE; ++i) {
#pragma HLS PIPELINE II = 1
    digit_histogram[i] = 0;
  }
radix_blocks:
  for (ap_uint<32> block = 0; block < blocks; ++block) {
    LitSort2xContext c = contexts.read();
    const ap_uint<9> entries = c.context.total_count == 0
                                   ? ap_uint<9>(0)
                                   : ap_uint<9>(ap_uint<9>(c.context.max_symbol) + 1);
    ap_uint<9> nonzero = 0;
    ap_uint<LITERAL_COUNT_WIDTH> largest = 0;
    ap_uint<22> entropy_sum_upper = 0;
    HufRadixIndex last_digit = HUF_RADIX_SIZE;
    ap_uint<9> last_count = 0;
  radix_load_counts:
    for (ap_uint<9> symbol = 0; symbol < entries; ++symbol) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = digit_histogram inter false
      const ap_uint<LITERAL_COUNT_WIDTH> count = counts.read();
      entropy_sum_upper += huf_entropy_term_upper(count);
      if (count > largest)
        largest = count;
      if (count != 0) {
        const HufRadixDigit digit = count & HUF_RADIX_MASK;
        const ap_uint<9> old_count =
            last_digit == digit ? last_count : digit_histogram[digit];
        const ap_uint<9> new_count = old_count + 1;
        digit_histogram[digit] = new_count;
        last_digit = digit;
        last_count = new_count;
        data_A[nonzero] = HufNode{count, ap_uint<8>(symbol)};
        ++nonzero;
      }
    }
    c.context.largest_count = largest;
    c.context.count_tag |= c.context.count_tag1;
    const ap_uint<8> initial_mode =
        select_literal_encoding(c.context.total_count, largest);
    const ap_uint<8> mode =
        initial_mode == set_compressed &&
                huf_can_early_raw(c.context.total_count, c.context.max_symbol,
                                  c.context.first_block_of_file, entropy_sum_upper)
            ? ap_uint<8>(set_basic)
            : initial_mode;
    first_blocks.write(c.context.first_block_of_file);
    modes.write(mode);
    replay.write(LitReplay2xContext{c.context, c.producer, mode});
    if (mode != set_compressed) {
      sorted_counts.write(0);
      sorted_nodes.write(HufNode{0, 0});
    radix_clear_bypass:
      for (HufRadixIndex i = 0; i < HUF_RADIX_SIZE; ++i) {
#pragma HLS PIPELINE II = 1
        digit_histogram[i] = 0;
      }
      continue;
    }
    sorted_counts.write(
        FSE_optimalTableLog(LitHufLog, c.context.total_count, c.context.max_symbol, 1));
    const ap_uint<4> passes = huf_required_passes(largest);
    huf_radix_sort_loaded(data_A, data_B, digit_histogram, nonzero, passes);
    sorted_counts.write(nonzero);
    sorted_nodes.write(HufNode{nonzero, 0});
  radix_emit_nodes:
    for (ap_uint<9> i = 0; i < nonzero; ++i) {
#pragma HLS PIPELINE II = 1
      const HufNode node = (passes & 1) ? data_B[i] : data_A[i];
      sorted_counts.write(node.count);
      sorted_nodes.write(node);
    }
  }
}

static void
sort_literal_counts_2x(ap_uint<32> blocks, hls::stream<LitSort2xContext> &contexts,
                       hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &counts,
                       hls::stream<LitReplay2xContext> &replay,
                       hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &sorted_counts,
                       hls::stream<HufNode> &sorted_nodes,
                       hls::stream<ap_uint<8>> &modes,
                       hls::stream<ap_uint<1>> &first_blocks) {
#pragma HLS INLINE off
  sort_literal_counts_radix_2x(blocks, contexts, counts, replay, sorted_counts,
                               sorted_nodes, modes, first_blocks);
}
