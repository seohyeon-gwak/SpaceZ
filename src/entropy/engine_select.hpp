#pragma once
#include "entropy_preprocess.hpp"
#include "../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>
#include <hls_streamofblocks.h>

#if ZSTD_MULTI_ENGINE

typedef ap_uint<8> prod_id_t;

template <int NL>
static void route_dispatch(
    const ap_uint<32> block_num, hls::stream<BlockTask> ready[NL],
    hls::stream<prod_id_t> &route_ll, hls::stream<prod_id_t> &route_off,
    hls::stream<prod_id_t> &route_ml, hls::stream<prod_id_t> &route_lit,
    hls::stream<prod_id_t> &route_seq, hls::stream<BlockTask> &task_out) {
#pragma HLS INLINE off
  prod_id_t rr = 0;
  ap_uint<32> done = 0;
disp_loop:
  while (done < block_num) {
#pragma HLS PIPELINE II = 1
    BlockTask t;
    const prod_id_t sel = rr;
    rr = (rr == NL - 1) ? (prod_id_t)0 : (prod_id_t)(rr + 1);

    if (ready[sel].read_nb(t)) {
      route_ll.write(sel);
      route_off.write(sel);
      route_ml.write(sel);
      route_lit.write(sel);
      route_seq.write(sel);
      task_out.write(t);
      done++;
    }
  }
}

template <typename CountArray, unsigned MAX, unsigned FSELOG, int I, int N>
struct EmitSel {
  static void go(prod_id_t p, hls::stream_of_blocks<CountArray> count_block[N],
                 hls::stream<CountBlockContext<MAX>> ctx[N],
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &prim,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2) {
    if (p == I) {
      hls::read_lock<CountArray> cb(count_block[I]);
      CountBlockContext<MAX> c = ctx[I].read();
      emit_count_sequence_body<CountArray, MAX, FSELOG>(cb, c, prim, m2);
    } else {
      EmitSel<CountArray, MAX, FSELOG, I + 1, N>::go(p, count_block, ctx, prim,
                                                     m2);
    }
  }
};
template <typename CountArray, unsigned MAX, unsigned FSELOG, int N>
struct EmitSel<CountArray, MAX, FSELOG, N, N> {
  static void go(prod_id_t, hls::stream_of_blocks<CountArray>[N],
                 hls::stream<CountBlockContext<MAX>>[N],
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &) {}
};

template <typename CountArray, unsigned MAX, unsigned FSELOG, int NL>
static void emit_count_sequence_sel(
    const ap_uint<32> block_num, hls::stream<prod_id_t> &route,
    hls::stream_of_blocks<CountArray> count_block[NL],
    hls::stream<CountBlockContext<MAX>> ctx[NL],
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &primary_count_stream_out,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2_count_stream_out) {
#pragma HLS INLINE off
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    prod_id_t p = route.read();
    EmitSel<CountArray, MAX, FSELOG, 0, NL>::go(
        p, count_block, ctx, primary_count_stream_out, m2_count_stream_out);
  }
}

#if ZSTD_ENABLE_DICTIONARY
template <typename CountArray, unsigned MAX, unsigned FSELOG, int I, int N>
struct EmitDictSel {
  static void go(prod_id_t p, hls::stream_of_blocks<CountArray> count_block[N],
                 hls::stream<CountBlockContext<MAX>> ctx[N],
                 const FseRepeatMode dict_repeat_mode,
                 FseRepeatMode repeat_mode[N],
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &prim,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2) {
    if (p == I) {
      hls::read_lock<CountArray> cb(count_block[I]);
      CountBlockContext<MAX> c = ctx[I].read();
      emit_count_sequence_dict_body<CountArray, MAX, FSELOG>(
          cb, c, dict_repeat_mode, repeat_mode[I], prim, m2);
    } else {
      EmitDictSel<CountArray, MAX, FSELOG, I + 1, N>::go(
          p, count_block, ctx, dict_repeat_mode, repeat_mode, prim, m2);
    }
  }
};
template <typename CountArray, unsigned MAX, unsigned FSELOG, int N>
struct EmitDictSel<CountArray, MAX, FSELOG, N, N> {
  static void go(prod_id_t, hls::stream_of_blocks<CountArray>[N],
                 hls::stream<CountBlockContext<MAX>>[N], const FseRepeatMode,
                 FseRepeatMode[N], hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &) {}
};

template <typename CountArray, unsigned MAX, unsigned FSELOG, int NL>
static void emit_count_sequence_dict_sel(
    const ap_uint<32> block_num,
    hls::stream<FseRepeatMode> &dict_repeat_mode_stream,
    hls::stream<prod_id_t> &route,
    hls::stream_of_blocks<CountArray> count_block[NL],
    hls::stream<CountBlockContext<MAX>> ctx[NL],
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &primary_count_stream_out,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2_count_stream_out) {
#pragma HLS INLINE off
  const FseRepeatMode dict_repeat_mode = dict_repeat_mode_stream.read();

  FseRepeatMode repeat_mode[NL];
#pragma HLS ARRAY_PARTITION variable = repeat_mode complete dim = 1
init_repeat_mode:
  for (int i = 0; i < NL; i++) {
#pragma HLS UNROLL
    repeat_mode[i] = FSE_REPEAT_NONE;
  }

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    prod_id_t p = route.read();
    EmitDictSel<CountArray, MAX, FSELOG, 0, NL>::go(
        p, count_block, ctx, dict_repeat_mode, repeat_mode,
        primary_count_stream_out, m2_count_stream_out);
  }
}
#endif

template <int I, int N> struct RevLitSel {
  static void go(prod_id_t p, hls::stream<LitBlockContext> ctx[N],
                 hls::stream_of_blocks<literal_counts_t> counts[N],
                 hls::stream_of_blocks<literal_buffer_t> buffer[N],
#if ZSTD_ENABLE_DICTIONARY
                 const ap_uint<1> dict_huf_valid,
#endif
                 hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &count_out,
                 hls::stream<LiteralPack> &r1, hls::stream<LiteralPack> &r2,
                 hls::stream<LiteralPack> &r3, hls::stream<LiteralPack> &r4,
                 hls::stream<ap_uint<8>> &mode_out,
                 hls::stream<ap_uint<1>> &first_block_out,
                 hls::stream<ap_uint<32>> &size_out) {
    if (p == I) {
      LitBlockContext c = ctx[I].read();
      hls::read_lock<literal_counts_t> lc(counts[I]);
      hls::read_lock<literal_buffer_t> lb(buffer[I]);
      reverse_literals_body(lc, lb, c,
#if ZSTD_ENABLE_DICTIONARY
                            dict_huf_valid,
#endif
                            count_out, r1, r2, r3, r4, mode_out,
                            first_block_out, size_out);
    } else {
      RevLitSel<I + 1, N>::go(p, ctx, counts, buffer,
#if ZSTD_ENABLE_DICTIONARY
                              dict_huf_valid,
#endif
                              count_out, r1, r2, r3, r4, mode_out,
                              first_block_out, size_out);
    }
  }
};
template <int N> struct RevLitSel<N, N> {
  static void go(prod_id_t, hls::stream<LitBlockContext>[N],
                 hls::stream_of_blocks<literal_counts_t>[N],
                 hls::stream_of_blocks<literal_buffer_t>[N],
#if ZSTD_ENABLE_DICTIONARY
                 const ap_uint<1>,
#endif
                 hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &,
                 hls::stream<LiteralPack> &, hls::stream<LiteralPack> &,
                 hls::stream<LiteralPack> &, hls::stream<LiteralPack> &,
                 hls::stream<ap_uint<8>> &, hls::stream<ap_uint<1>> &,
                 hls::stream<ap_uint<32>> &) {
  }
};

template <int NL>
static void reverse_literals_sel(
    const ap_uint<32> block_num, hls::stream<prod_id_t> &route,
    hls::stream<LitBlockContext> context_stream[NL],
    hls::stream_of_blocks<literal_counts_t> literal_count_stream[NL],
    hls::stream_of_blocks<literal_buffer_t> literal_buffer_stream[NL],
    hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &count_stream_out,
    hls::stream<LiteralPack> &reverse_stream_out1,
    hls::stream<LiteralPack> &reverse_stream_out2,
    hls::stream<LiteralPack> &reverse_stream_out3,
    hls::stream<LiteralPack> &reverse_stream_out4,
    hls::stream<ap_uint<8>> &mode_stream_out,
    hls::stream<ap_uint<1>> &first_block_stream,
#if ZSTD_ENABLE_DICTIONARY
    hls::stream<ap_uint<32>> &size_stream_out,
    hls::stream<ap_uint<2>> &dict_huf_repeat_mode_stream) {
#else
    hls::stream<ap_uint<32>> &size_stream_out) {
#endif
#pragma HLS INLINE off

#if ZSTD_ENABLE_DICTIONARY
  const ap_uint<2> dict_huf_repeat_mode = dict_huf_repeat_mode_stream.read();
  const ap_uint<1> dict_huf_valid =
      dict_huf_repeat_mode == DICT_HUF_REPEAT_VALID;
#endif

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    prod_id_t p = route.read();
    RevLitSel<0, NL>::go(
        p, context_stream, literal_count_stream, literal_buffer_stream,
#if ZSTD_ENABLE_DICTIONARY
        dict_huf_valid,
#endif
        count_stream_out, reverse_stream_out1, reverse_stream_out2,
        reverse_stream_out3, reverse_stream_out4, mode_stream_out,
        first_block_stream, size_stream_out);
  }
}

template <int I, int N> struct RevSeqSel {
  static void go(prod_id_t p, hls::stream_of_blocks<sequence_buffer_t> sb[N],
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> cnt[N],
                 hls::stream<SeqValPack<lit_type>> &ll,
                 hls::stream<SeqValPack<off_type>> &off,
                 hls::stream<SeqValPack<ml_type>> &ml,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &total_out) {
    if (p == I) {
      hls::read_lock<sequence_buffer_t> b(sb[I]);
      ap_uint<SEQ_COUNT_WIDTH> c = cnt[I].read();
      reverse_sequences_body(b, c, ll, off, ml, total_out);
    } else {
      RevSeqSel<I + 1, N>::go(p, sb, cnt, ll, off, ml, total_out);
    }
  }
};
template <int N> struct RevSeqSel<N, N> {
  static void go(prod_id_t, hls::stream_of_blocks<sequence_buffer_t>[N],
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>>[N],
                 hls::stream<SeqValPack<lit_type>> &,
                 hls::stream<SeqValPack<off_type>> &,
                 hls::stream<SeqValPack<ml_type>> &,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &) {}
};

template <int NL>
static void reverse_sequences_sel(
    const ap_uint<32> block_num, hls::stream<prod_id_t> &route,
    hls::stream_of_blocks<sequence_buffer_t> sequence_buffer_stream[NL],
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> sequence_count_stream_in[NL],
    hls::stream<SeqValPack<lit_type>> &reverse_ll_out,
    hls::stream<SeqValPack<off_type>> &reverse_off_out,
    hls::stream<SeqValPack<ml_type>> &reverse_ml_out,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &total_count_out) {
#pragma HLS INLINE off
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    prod_id_t p = route.read();
    RevSeqSel<0, NL>::go(p, sequence_buffer_stream, sequence_count_stream_in,
                           reverse_ll_out, reverse_off_out, reverse_ml_out,
                           total_count_out);
  }
}

#endif
