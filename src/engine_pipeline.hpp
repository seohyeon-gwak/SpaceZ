#pragma once
#include "entropy/entropy_engine.hpp"
#include "lz77/lz77_engine.hpp"
#include "lz77/lz77_engine_2x.hpp"
#if !ZSTD_LZ77_2X
#include "lz77/lz77_scalar_adapter.hpp"
#endif
#include "lz77/lz77_intake_2x.hpp"
#if ZSTD_ENABLE_DICTIONARY && ZSTD_LZ77_2X
#include "lz77/lz77_engine_dict_2x.hpp"
#endif
#include <ap_int.h>
#include <hls_stream.h>
#include <hls_streamofblocks.h>

#if ZSTD_MULTI_ENGINE
template <int PID>
static void lz77_producer(
#if ZSTD_ENABLE_DICTIONARY
    const ap_uint<32> dict_size, const off_type dict_rep1, const off_type dict_rep2,
    const off_type dict_rep3, hls::stream<DictHashTableWord> &dict_window_word_stream,
#if ZSTD_LZ77_2X
#if ZSTD_HASH8_ENABLED
    hls::stream<DictHashTableWord> &dict_table8,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<DictHashTableWord> &dict_table4,
#endif
#else
#if ZSTD_HASH8_ENABLED
    hls::stream<LongDictLookupRequest> &long_dict_request_out,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<ShortDictLookupRequest> &dict_request_out,
#endif
#if ZSTD_HASH8_ENABLED
    hls::stream<DictHashHit> &long_dict_hit_in,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<DictHashHit> &dict_hit_in,
#endif
#endif
#endif
    const ap_uint<32> file_count, hls::stream<SrcReadInfo> &src_info_out,
    hls::stream<DictHashTableWord> &src_word_stream,
    hls::stream<SrcBurstToken> &src_burst_token_stream, const ap_uint<32> src_size,
    const ap_uint<32> block_count, hls::stream<FileInfo> &fileinfo_in,
    hls::stream_of_blocks<literal_counts_t> &literal_counts_block,
    hls::stream_of_blocks<literal_counts_t> &literal_counts_block1,
    hls::stream_of_blocks<literal_buffer_t> &literal_block,
    hls::stream<LitBlockContext> &literal_context,
    hls::stream_of_blocks<ll_counts_t> &ll_counts_block,
    hls::stream<CountBlockContext<MaxLL>> &ll_count_context,
    hls::stream_of_blocks<off_counts_t> &off_counts_block,
    hls::stream<CountBlockContext<MaxOff>> &off_count_context,
    hls::stream_of_blocks<ml_counts_t> &ml_counts_block,
    hls::stream<CountBlockContext<MaxML>> &ml_count_context,
    hls::stream_of_blocks<sequence_buffer_t> &sequence_block,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_buffer_count,
    hls::stream<BlockTask> &ready_out,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &raw_words,
    hls::stream<BlockTask> &raw_tasks) {
#pragma HLS INLINE

  using PackedLiteral = LiteralPack2;
  hls::stream<PackedLiteral> filtered_literal_stream;
  hls::stream<SeqValPack<lit_type>> ll_sequence_stream;
  hls::stream<SeqValPack<off_type>> off_sequence_stream;
  hls::stream<SeqValPack<ml_type>> ml_sequence_stream;
  hls::stream<SeqPack> reverse_sequence_stream;
  hls::stream<ap_uint<32>> literal_block_count_stream;
  hls::stream<ap_uint<32>> ll_block_count_stream;
  hls::stream<ap_uint<32>> off_block_count_stream;
  hls::stream<ap_uint<32>> ml_block_count_stream;
  hls::stream<BlockTask> task_ready_stream;
  hls::stream<PackedLiteral> raw_literal;
#pragma HLS STREAM variable = filtered_literal_stream
#pragma HLS STREAM variable = ll_sequence_stream
#pragma HLS STREAM variable = off_sequence_stream
#pragma HLS STREAM variable = ml_sequence_stream
#pragma HLS STREAM variable = reverse_sequence_stream
#pragma HLS STREAM variable = literal_block_count_stream depth = 4
#pragma HLS STREAM variable = ll_block_count_stream depth = 4
#pragma HLS STREAM variable = off_block_count_stream depth = 4
#pragma HLS STREAM variable = ml_block_count_stream depth = 4
#pragma HLS STREAM variable = raw_literal depth = 256

#if !ZSTD_LZ77_2X
  hls::stream<LiteralPack> scalar_literals;
#pragma HLS STREAM variable = scalar_literals depth = 2
  lz77_engine<PID>(
#if ZSTD_ENABLE_DICTIONARY
      dict_size, dict_rep1, dict_rep2, dict_rep3, dict_window_word_stream,
#if ZSTD_HASH8_ENABLED
      long_dict_request_out,
#endif
#if ZSTD_HASH4_ENABLED
      dict_request_out,
#endif
#if ZSTD_HASH8_ENABLED
      long_dict_hit_in,
#endif
#if ZSTD_HASH4_ENABLED
      dict_hit_in,
#endif
#endif
      file_count, fileinfo_in, src_info_out, src_word_stream,
      src_burst_token_stream, scalar_literals, ll_sequence_stream,
      off_sequence_stream, ml_sequence_stream, reverse_sequence_stream,
      literal_block_count_stream, ll_block_count_stream, off_block_count_stream,
      ml_block_count_stream, task_ready_stream, raw_tasks);
  scalar_literals_to_packed<PID>(block_count, scalar_literals, filtered_literal_stream);
#elif ZSTD_ENABLE_DICTIONARY
  lz77_engine_dict_2x<PID>(
      file_count, dict_size, dict_rep1, dict_rep2, dict_rep3, dict_window_word_stream,
#if ZSTD_HASH8_ENABLED
      dict_table8,
#endif
#if ZSTD_HASH4_ENABLED
      dict_table4,
#endif
      fileinfo_in, src_info_out, src_word_stream, src_burst_token_stream,
      filtered_literal_stream, ll_sequence_stream, off_sequence_stream,
      ml_sequence_stream, reverse_sequence_stream, literal_block_count_stream,
      ll_block_count_stream, off_block_count_stream, ml_block_count_stream,
      task_ready_stream, raw_tasks);
#else
  lz77_engine_2x<PID>(file_count, fileinfo_in, src_info_out, src_word_stream,
                      src_burst_token_stream, filtered_literal_stream,
                      ll_sequence_stream, off_sequence_stream, ml_sequence_stream,
                      reverse_sequence_stream, literal_block_count_stream,
                      ll_block_count_stream, off_block_count_stream,
                      ml_block_count_stream, task_ready_stream, raw_tasks);
#endif
  entropy_intake_2x<PID>(
      src_size, block_count, filtered_literal_stream, ll_sequence_stream,
      off_sequence_stream, ml_sequence_stream, reverse_sequence_stream,
      literal_block_count_stream, ll_block_count_stream, off_block_count_stream,
      ml_block_count_stream, literal_counts_block, literal_counts_block1, literal_block,
      literal_context, raw_literal, ll_counts_block, ll_count_context, off_counts_block,
      off_count_context, ml_counts_block, ml_count_context, sequence_block,
      sequence_buffer_count, task_ready_stream, ready_out);

  raw_literal_writer_pack_2x(block_count, raw_literal, raw_words);
}
#endif
