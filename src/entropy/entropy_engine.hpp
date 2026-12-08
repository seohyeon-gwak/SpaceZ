#pragma once
#include "../writer/bitstream_writer.hpp"
#include "engine_select.hpp"
#include "entropy_preprocess.hpp"
#include "fse/fse_bitstream.hpp"
#include "fse/fse_tables.hpp"
#include "huffman/huf_bitstream.hpp"
#include "huffman/huf_tables.hpp"
#include "huffman/literal_2x_consumer.hpp"
#include "huffman/huffman_2x.hpp"
#include "huffman/huffman_table4x.hpp"
#include "../lz77/lz77.hpp"
#include "../zstd_types.hpp"
#if ZSTD_ENABLE_DICTIONARY
#include "huffman/literal_dict_2x.hpp"
#include "huffman/huffman_dict_table4x.hpp"
#endif
#include <ap_int.h>
#include <hls_stream.h>
#include <hls_streamofblocks.h>

#if ZSTD_MULTI_ENGINE

static void entropy_intake(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<LiteralPack> &filtered_literal_stream,
    hls::stream<SeqValPack<lit_type>> &ll_sequence_stream,
    hls::stream<SeqValPack<off_type>> &off_sequence_stream,
    hls::stream<SeqValPack<ml_type>> &ml_sequence_stream,
    hls::stream<SeqPack> &reverse_sequence_stream,
    hls::stream<ap_uint<32>> &literal_block_count_stream,
    hls::stream<ap_uint<32>> &ll_block_count_stream,
    hls::stream<ap_uint<32>> &off_block_count_stream,
    hls::stream<ap_uint<32>> &ml_block_count_stream,
    hls::stream_of_blocks<literal_counts_t> &literal_counts_block_stream,
    hls::stream_of_blocks<literal_buffer_t> &literal_block_stream,
    hls::stream<LitBlockContext> &literal_context_stream,
    hls::stream<LiteralPack> &raw_literal_stream,
    hls::stream_of_blocks<ll_counts_t> &ll_counts_block_stream,
    hls::stream<CountBlockContext<MaxLL>> &ll_count_context_stream,
    hls::stream_of_blocks<off_counts_t> &off_counts_block_stream,
    hls::stream<CountBlockContext<MaxOff>> &off_count_context_stream,
    hls::stream_of_blocks<ml_counts_t> &ml_counts_block_stream,
    hls::stream<CountBlockContext<MaxML>> &ml_count_context_stream,
    hls::stream_of_blocks<sequence_buffer_t> &sequence_block_stream,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_buffer_count_stream,
    hls::stream<BlockTask> &task_in, hls::stream<BlockTask> &ready_out) {
#pragma HLS INLINE

  count_literals(src_size, block_num, filtered_literal_stream,
                 literal_counts_block_stream, literal_block_stream,
                 literal_context_stream, raw_literal_stream,
                 literal_block_count_stream);

  count_sequence_symbols<ll_counts_t, lit_type, MaxLL>(
      src_size, block_num, ll_sequence_stream, ll_counts_block_stream,
      ll_count_context_stream, ll_block_count_stream);
  count_sequence_symbols<off_counts_t, off_type, MaxOff>(
      src_size, block_num, off_sequence_stream, off_counts_block_stream,
      off_count_context_stream, off_block_count_stream);
  count_sequence_symbols<ml_counts_t, ml_type, MaxML>(
      src_size, block_num, ml_sequence_stream, ml_counts_block_stream,
      ml_count_context_stream, ml_block_count_stream);
  buffer_sequences(src_size, block_num, reverse_sequence_stream,
                   sequence_block_stream, sequence_buffer_count_stream, task_in,
                   ready_out);
}

static void task_fanout(const ap_uint<32> block_num,
                        hls::stream<BlockTask> &task_in,
                        hls::stream<BlockTask> &task_meta,
                        hls::stream<ap_uint<8>> &huf_ctx_out,
                        hls::stream<ap_uint<8>> &huf_ctx_codeword_out) {
#pragma HLS INLINE off
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
#pragma HLS PIPELINE II = 1
    const BlockTask task = task_in.read();
    const ap_uint<8> ctx = task.prod_id;
    huf_ctx_out.write(ctx);
    huf_ctx_codeword_out.write(ctx);
    task_meta.write(task);
  }
}

template <int NL, typename MetaOut>
static void entropy_consumer(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<BlockTask> &task_stream, hls::stream<prod_id_t> &route_ll,
    hls::stream<prod_id_t> &route_off, hls::stream<prod_id_t> &route_ml,
    hls::stream<prod_id_t> &route_lit, hls::stream<prod_id_t> &route_seq,
#if ZSTD_ENABLE_DICTIONARY
    hls::stream<ap_uint<64>> &dict_huf_word_stream,
    hls::stream<ap_uint<128>> &dict_of_fse_word_stream,
    hls::stream<ap_uint<128>> &dict_ml_fse_word_stream,
    hls::stream<ap_uint<128>> &dict_ll_fse_word_stream,
    hls::stream<ap_uint<64>> &dict_fse_state_word_stream,
#endif
    hls::stream_of_blocks<literal_counts_t> literal_counts_block[NL],
    hls::stream_of_blocks<literal_counts_t> literal_counts_block1[NL],
    hls::stream_of_blocks<literal_buffer_t> literal_block[NL],
    hls::stream<LitBlockContext> literal_context[NL],
    hls::stream_of_blocks<ll_counts_t> ll_counts_block[NL],
    hls::stream<CountBlockContext<MaxLL>> ll_count_context[NL],
    hls::stream_of_blocks<off_counts_t> off_counts_block[NL],
    hls::stream<CountBlockContext<MaxOff>> off_count_context[NL],
    hls::stream_of_blocks<ml_counts_t> ml_counts_block[NL],
    hls::stream<CountBlockContext<MaxML>> ml_count_context[NL],
    hls::stream_of_blocks<sequence_buffer_t> sequence_block[NL],
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> sequence_buffer_count[NL],
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &lit_table_words,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &enc1_words,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &enc2_words,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &enc3_words,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &enc4_words,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &seq_header_words,
    hls::stream<OutWordPack<SEQ_OUTPUT_AXI_BITS>> &seq_words,
    hls::stream<TablePrefixPatch> &table_patch,
    hls::stream<EncodedPrefixPatch> &encoded_patch,
    hls::stream<RawPrefixPatch> &raw_patch,
    hls::stream<SequencePrefixPatch> &sequence_patch, MetaOut &out_meta) {
#pragma HLS INLINE

  hls::stream<HufLiteralPair> reverse_literal_stream1;
  hls::stream<HufLiteralPair> reverse_literal_stream2;
  hls::stream<HufLiteralPair> reverse_literal_stream3;
  hls::stream<HufLiteralPair> reverse_literal_stream4;
  hls::stream<SeqValPack<lit_type>> reverse_ll_stream;
  hls::stream<SeqValPack<off_type>> reverse_off_stream;
  hls::stream<SeqValPack<ml_type>> reverse_ml_stream;
#pragma HLS STREAM variable = reverse_literal_stream1
#pragma HLS STREAM variable = reverse_literal_stream2
#pragma HLS STREAM variable = reverse_literal_stream3
#pragma HLS STREAM variable = reverse_literal_stream4
#pragma HLS STREAM variable = reverse_ll_stream
#pragma HLS STREAM variable = reverse_off_stream
#pragma HLS STREAM variable = reverse_ml_stream

  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> sequence_count_stream;
  hls::stream<ap_uint<32>> literal_size_stream;
  hls::stream<ap_uint<8>> literal_mode_stream;
  hls::stream<ap_uint<2>> literal_repeat_flag_stream;
  hls::stream<ap_uint<1>> first_block_stream;
  hls::stream<ap_uint<1>> huf_meta_first_block_stream;
  hls::stream<BlockTask> task_meta_stream;
  hls::stream<ap_uint<8>> huf_ctx_stream;
  hls::stream<ap_uint<8>> huf_ctx_codeword_stream;
  hls::stream<ap_uint<2>> codeword_repeat_flag_stream;
#pragma HLS STREAM variable = literal_repeat_flag_stream depth = 8
#pragma HLS STREAM variable = huf_meta_first_block_stream depth = 8
#pragma HLS STREAM variable = task_meta_stream depth = (2 * NL + 6)
#pragma HLS STREAM variable = huf_ctx_stream depth = (2 * NL + 8)
#pragma HLS STREAM variable = huf_ctx_codeword_stream depth = (2 * NL + 8)
  hls::stream<ap_uint<32>> literal_header_size_stream;
  hls::stream<ap_uint<32>> literal_encoded_size_stream1;
  hls::stream<ap_uint<32>> literal_encoded_size_stream2;
  hls::stream<ap_uint<32>> literal_encoded_size_stream3;
  hls::stream<ap_uint<32>> literal_encoded_size_stream4;
  hls::stream<SeqHeaderInfo> ll_hsize_stream;
  hls::stream<SeqHeaderInfo> off_hsize_stream;
  hls::stream<SeqHeaderInfo> ml_hsize_stream;
  hls::stream<ap_uint<32>> seq_size_stream;
#pragma HLS STREAM variable = sequence_count_stream
#pragma HLS STREAM variable = literal_size_stream
#pragma HLS STREAM variable = literal_mode_stream depth = 16
#pragma HLS STREAM variable = first_block_stream
#pragma HLS STREAM variable = literal_header_size_stream
#pragma HLS STREAM variable = literal_encoded_size_stream1
#pragma HLS STREAM variable = literal_encoded_size_stream2
#pragma HLS STREAM variable = literal_encoded_size_stream3
#pragma HLS STREAM variable = literal_encoded_size_stream4
#pragma HLS STREAM variable = ll_hsize_stream depth = 16
#pragma HLS STREAM variable = off_hsize_stream depth = 16
#pragma HLS STREAM variable = ml_hsize_stream depth = 16
#pragma HLS STREAM variable = seq_size_stream depth = 16

  hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> literal_count_stream;
#pragma HLS STREAM variable = literal_count_stream

#if ZSTD_ENABLE_DICTIONARY
  hls::stream<HufTablePair> dict_huf_canonize_stream;
  hls::stream<HufTablePair> dict_huf_encode_stream1;
  hls::stream<HufTablePair> dict_huf_encode_stream2;
  hls::stream<HufTablePair> dict_huf_encode_stream3;
  hls::stream<HufTablePair> dict_huf_encode_stream4;
  hls::stream<HufRepeatMode> dict_huf_reverse_repeat_mode_stream;
  hls::stream<HufRepeatMode> dict_huf_canonize_repeat_mode_stream;
#pragma HLS STREAM variable = dict_huf_canonize_stream
#pragma HLS STREAM variable = dict_huf_encode_stream1
#pragma HLS STREAM variable = dict_huf_encode_stream2
#pragma HLS STREAM variable = dict_huf_encode_stream3
#pragma HLS STREAM variable = dict_huf_encode_stream4
#pragma HLS STREAM variable = dict_huf_reverse_repeat_mode_stream
#pragma HLS STREAM variable = dict_huf_canonize_repeat_mode_stream
#endif

  hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> huf_sorted_count_stream;
  hls::stream<HufNode> huf_sorted_node_canon_stream;
#pragma HLS STREAM variable = huf_sorted_count_stream
  // One count header plus up to 256 symbols.
#pragma HLS STREAM variable = huf_sorted_node_canon_stream depth = 257

  hls::stream<ap_uint<9>> huf_tree_parent_stream;
  hls::stream<ap_uint<2>> huf_tree_leafc_stream;
#pragma HLS STREAM variable = huf_tree_parent_stream
#pragma HLS STREAM variable = huf_tree_leafc_stream

  hls::stream<ap_uint<9>> huf_length_hist_stream;
#pragma HLS STREAM variable = huf_length_hist_stream

  hls::stream<ap_uint<9>> huf_trucated_canonize_stream;
  hls::stream<ap_uint<9>> huf_trucated_codeword_stream;
#pragma HLS STREAM variable = huf_trucated_canonize_stream
#pragma HLS STREAM variable = huf_trucated_codeword_stream

  hls::stream<HufLengths4> huf_symbits_encoder_stream;
  hls::stream<ap_uint<9>> huf_symbits_writer_stream;
  hls::stream<ap_uint<8>> huf_table_reverse_stream;
#pragma HLS STREAM variable = huf_symbits_encoder_stream
#pragma HLS STREAM variable = huf_symbits_writer_stream
#pragma HLS STREAM variable = huf_table_reverse_stream depth = 256

  hls::stream<HufTableWord4> huf_encode_table_stream1;
  hls::stream<HufTableWord4> huf_encode_table_stream2;
  hls::stream<HufTableWord4> huf_encode_table_stream3;
  hls::stream<HufTableWord4> huf_encode_table_stream4;
#pragma HLS STREAM variable = huf_encode_table_stream1
#pragma HLS STREAM variable = huf_encode_table_stream2
#pragma HLS STREAM variable = huf_encode_table_stream3
#pragma HLS STREAM variable = huf_encode_table_stream4

  hls::stream<HufLengths4> huf_header_lengths4;
#pragma HLS STREAM variable = huf_header_lengths4 depth = 128
  hls::stream<ap_uint<HUF_COUNT_WIDTH>> huf_count_primary_stream;
  hls::stream<ap_uint<HUF_COUNT_WIDTH>> huf_count_m2_stream;
  hls::stream<ap_uint<1>> huf_use_m2_stream;
  hls::stream<ap_int<MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 2>>
      huf_primary_normalized_header_stream;
  hls::stream<ap_int<MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 2>>
      huf_primary_normalized_table_stream;
  hls::stream<ap_int<MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 2>>
      huf_m2_normalized_header_stream;
  hls::stream<ap_int<MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 2>>
      huf_m2_normalized_table_stream;
#pragma HLS STREAM variable = huf_count_primary_stream
#pragma HLS STREAM variable = huf_count_m2_stream
#pragma HLS STREAM variable = huf_use_m2_stream
#pragma HLS STREAM variable = huf_primary_normalized_header_stream
#pragma HLS STREAM variable = huf_primary_normalized_table_stream
#pragma HLS STREAM variable = huf_m2_normalized_header_stream
#pragma HLS STREAM variable = huf_m2_normalized_table_stream

  hls::stream<NCountsPack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER>>
      huf_fse_header_stream;
#pragma HLS STREAM variable = huf_fse_header_stream

  hls::stream<ap_uint<9>> huf_raw_weight_stream;
#pragma HLS STREAM variable = huf_raw_weight_stream

  hls::stream<EncodePack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER>> huf_table_bitstream;
#pragma HLS STREAM variable = huf_table_bitstream

  hls::stream<HufBitstreamPair> literal_bitstream1;
  hls::stream<HufBitstreamPair> literal_bitstream2;
  hls::stream<HufBitstreamPair> literal_bitstream3;
  hls::stream<HufBitstreamPair> literal_bitstream4;
#pragma HLS STREAM variable = literal_bitstream1
#pragma HLS STREAM variable = literal_bitstream2
#pragma HLS STREAM variable = literal_bitstream3
#pragma HLS STREAM variable = literal_bitstream4

  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> ll_count_primary_stream;
  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> ll_count_m2_stream;
  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> off_count_primary_stream;
  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> off_count_m2_stream;
  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> ml_count_primary_stream;
  hls::stream<ap_uint<SEQ_COUNT_WIDTH>> ml_count_m2_stream;
  hls::stream<ap_uint<1>> ll_use_m2_stream;
  hls::stream<ap_uint<1>> off_use_m2_stream;
  hls::stream<ap_uint<1>> ml_use_m2_stream;
  hls::stream<ap_int<LL_MAX_TABLELOG + 2>> ll_primary_normalized_header_stream;
  hls::stream<ap_int<LL_MAX_TABLELOG + 2>> ll_primary_normalized_table_stream;
  hls::stream<ap_int<OFF_MAX_TABLELOG + 2>>
      off_primary_normalized_header_stream;
  hls::stream<ap_int<OFF_MAX_TABLELOG + 2>> off_primary_normalized_table_stream;
  hls::stream<ap_int<ML_MAX_TABLELOG + 2>> ml_primary_normalized_header_stream;
  hls::stream<ap_int<ML_MAX_TABLELOG + 2>> ml_primary_normalized_table_stream;
  hls::stream<ap_int<LL_MAX_TABLELOG + 2>> ll_m2_normalized_header_stream;
  hls::stream<ap_int<LL_MAX_TABLELOG + 2>> ll_m2_normalized_table_stream;
  hls::stream<ap_int<OFF_MAX_TABLELOG + 2>> off_m2_normalized_header_stream;
  hls::stream<ap_int<OFF_MAX_TABLELOG + 2>> off_m2_normalized_table_stream;
  hls::stream<ap_int<ML_MAX_TABLELOG + 2>> ml_m2_normalized_header_stream;
  hls::stream<ap_int<ML_MAX_TABLELOG + 2>> ml_m2_normalized_table_stream;
#pragma HLS STREAM variable = ll_count_primary_stream
#pragma HLS STREAM variable = ll_count_m2_stream
#pragma HLS STREAM variable = off_count_primary_stream
#pragma HLS STREAM variable = off_count_m2_stream
#pragma HLS STREAM variable = ml_count_primary_stream
#pragma HLS STREAM variable = ml_count_m2_stream
#pragma HLS STREAM variable = ll_use_m2_stream
#pragma HLS STREAM variable = off_use_m2_stream
#pragma HLS STREAM variable = ml_use_m2_stream
#pragma HLS STREAM variable = ll_primary_normalized_header_stream
#pragma HLS STREAM variable = ll_primary_normalized_table_stream
#pragma HLS STREAM variable = off_primary_normalized_header_stream
#pragma HLS STREAM variable = off_primary_normalized_table_stream
#pragma HLS STREAM variable = ml_primary_normalized_header_stream
#pragma HLS STREAM variable = ml_primary_normalized_table_stream
#pragma HLS STREAM variable = ll_m2_normalized_header_stream
#pragma HLS STREAM variable = ll_m2_normalized_table_stream
#pragma HLS STREAM variable = off_m2_normalized_header_stream
#pragma HLS STREAM variable = off_m2_normalized_table_stream
#pragma HLS STREAM variable = ml_m2_normalized_header_stream
#pragma HLS STREAM variable = ml_m2_normalized_table_stream

  hls::stream<SequenceEncodePack> ll_bitstream;
  hls::stream<SequenceEncodePack> off_bitstream;
  hls::stream<SequenceEncodePack> ml_bitstream;
  hls::stream<NCountsPack<LL_MAX_TABLELOG>> fse_header_llstream;
  hls::stream<NCountsPack<OFF_MAX_TABLELOG>> fse_header_offstream;
  hls::stream<NCountsPack<ML_MAX_TABLELOG>> fse_header_mlstream;
#pragma HLS STREAM variable = ll_bitstream depth = 16
#pragma HLS STREAM variable = off_bitstream depth = 16
#pragma HLS STREAM variable = ml_bitstream depth = 16
#pragma HLS STREAM variable = fse_header_llstream
#pragma HLS STREAM variable = fse_header_offstream
#pragma HLS STREAM variable = fse_header_mlstream

#if ZSTD_ENABLE_DICTIONARY
  hls::stream<DictFseMeta> dict_ll_fse_meta_stream;
  hls::stream<DictFseMeta> dict_off_fse_meta_stream;
  hls::stream<DictFseMeta> dict_ml_fse_meta_stream;
  hls::stream<FseRepeatMode> dict_ll_repeat_mode_stream;
  hls::stream<FseRepeatMode> dict_off_repeat_mode_stream;
  hls::stream<FseRepeatMode> dict_ml_repeat_mode_stream;
  hls::stream<DictFseSymbolPair<LL_MAX_TABLELOG>> dict_ll_fse_symbol_stream;
  hls::stream<DictFseSymbolPair<OFF_MAX_TABLELOG>> dict_off_fse_symbol_stream;
  hls::stream<DictFseSymbolPair<ML_MAX_TABLELOG>> dict_ml_fse_symbol_stream;
  hls::stream<DictFseStatePair<LL_MAX_TABLELOG>> dict_ll_fse_state_stream;
  hls::stream<DictFseStatePair<OFF_MAX_TABLELOG>> dict_off_fse_state_stream;
  hls::stream<DictFseStatePair<ML_MAX_TABLELOG>> dict_ml_fse_state_stream;
#pragma HLS STREAM variable = dict_ll_fse_meta_stream
#pragma HLS STREAM variable = dict_off_fse_meta_stream
#pragma HLS STREAM variable = dict_ml_fse_meta_stream
#pragma HLS STREAM variable = dict_ll_repeat_mode_stream
#pragma HLS STREAM variable = dict_off_repeat_mode_stream
#pragma HLS STREAM variable = dict_ml_repeat_mode_stream
#pragma HLS STREAM variable = dict_ll_fse_symbol_stream
#pragma HLS STREAM variable = dict_off_fse_symbol_stream
#pragma HLS STREAM variable = dict_ml_fse_symbol_stream
#pragma HLS STREAM variable = dict_ll_fse_state_stream
#pragma HLS STREAM variable = dict_off_fse_state_stream
#pragma HLS STREAM variable = dict_ml_fse_state_stream

  unpack_dictionary_huf(dict_huf_word_stream, dict_huf_canonize_stream,
                        dict_huf_encode_stream1, dict_huf_encode_stream2,
                        dict_huf_encode_stream3, dict_huf_encode_stream4,
                        dict_huf_reverse_repeat_mode_stream,
                        dict_huf_canonize_repeat_mode_stream);
  unpack_dictionary_fse_symbol_table<MaxOff, OFF_MAX_TABLELOG,
                                     DICT_OF_FSE_BLOCK_BYTES>(
      dict_of_fse_word_stream, dict_off_fse_meta_stream,
      dict_off_repeat_mode_stream, dict_off_fse_symbol_stream);
  unpack_dictionary_fse_symbol_table<MaxML, ML_MAX_TABLELOG,
                                     DICT_ML_FSE_BLOCK_BYTES>(
      dict_ml_fse_word_stream, dict_ml_fse_meta_stream,
      dict_ml_repeat_mode_stream, dict_ml_fse_symbol_stream);
  unpack_dictionary_fse_symbol_table<MaxLL, LL_MAX_TABLELOG,
                                     DICT_LL_FSE_BLOCK_BYTES>(
      dict_ll_fse_word_stream, dict_ll_fse_meta_stream,
      dict_ll_repeat_mode_stream, dict_ll_fse_symbol_stream);
  unpack_dictionary_fse_state_tables(
      dict_fse_state_word_stream, dict_off_fse_state_stream,
      dict_ml_fse_state_stream, dict_ll_fse_state_stream);
#endif

  task_fanout(block_num, task_stream, task_meta_stream, huf_ctx_stream,
              huf_ctx_codeword_stream);

#if ZSTD_ENABLE_DICTIONARY
  emit_count_sequence_dict_sel<ll_counts_t, MaxLL, LLFSELog, NL>(
      block_num, dict_ll_repeat_mode_stream, route_ll, ll_counts_block,
      ll_count_context, ll_count_primary_stream, ll_count_m2_stream);
  emit_count_sequence_dict_sel<off_counts_t, MaxOff, OffFSELog, NL>(
      block_num, dict_off_repeat_mode_stream, route_off, off_counts_block,
      off_count_context, off_count_primary_stream, off_count_m2_stream);
  emit_count_sequence_dict_sel<ml_counts_t, MaxML, MLFSELog, NL>(
      block_num, dict_ml_repeat_mode_stream, route_ml, ml_counts_block,
      ml_count_context, ml_count_primary_stream, ml_count_m2_stream);
#else
  emit_count_sequence_sel<ll_counts_t, MaxLL, LLFSELog, NL>(
      block_num, route_ll, ll_counts_block, ll_count_context,
      ll_count_primary_stream, ll_count_m2_stream);
  emit_count_sequence_sel<off_counts_t, MaxOff, OffFSELog, NL>(
      block_num, route_off, off_counts_block, off_count_context,
      off_count_primary_stream, off_count_m2_stream);
  emit_count_sequence_sel<ml_counts_t, MaxML, MLFSELog, NL>(
      block_num, route_ml, ml_counts_block, ml_count_context,
      ml_count_primary_stream, ml_count_m2_stream);
#endif

  hls::stream<LitSort2xContext> literal_sort_context;
  hls::stream<LitReplay2xContext> literal_replay_context;
#pragma HLS STREAM variable = literal_sort_context depth = 2
#pragma HLS STREAM variable = literal_replay_context depth = 2
  emit_literal_counts_2x<NL>(block_num, route_lit, literal_context,
      literal_counts_block, literal_counts_block1,
      literal_sort_context, literal_count_stream);
#if ZSTD_ENABLE_DICTIONARY
  sort_literal_counts_dict_2x(block_num, dict_huf_reverse_repeat_mode_stream, literal_sort_context, literal_count_stream,
#else
  sort_literal_counts_2x(block_num, literal_sort_context, literal_count_stream,
#endif
      literal_replay_context, huf_sorted_count_stream, huf_sorted_node_canon_stream,
      literal_mode_stream, first_block_stream);
  reverse_literals_huf2x<NL>(block_num, literal_replay_context, literal_block,
      reverse_literal_stream1, reverse_literal_stream2, reverse_literal_stream3,
      reverse_literal_stream4, literal_size_stream);

  reverse_sequences_sel<NL>(block_num, route_seq, sequence_block,
                            sequence_buffer_count, reverse_ll_stream,
                            reverse_off_stream, reverse_ml_stream,
                            sequence_count_stream);

  FSE_normalize_count_primary<MaxLL, SEQ_COUNT_WIDTH, CODE_WIDTH,
                              LL_MAX_TABLELOG, false, 0, true>(
      src_size, block_num, ll_count_primary_stream,
      ll_primary_normalized_header_stream, ll_primary_normalized_table_stream,
      ll_use_m2_stream);
  FSE_normalize_count_primary<MaxOff, SEQ_COUNT_WIDTH, CODE_WIDTH,
                              OFF_MAX_TABLELOG, false, 0, true>(
      src_size, block_num, off_count_primary_stream,
      off_primary_normalized_header_stream, off_primary_normalized_table_stream,
      off_use_m2_stream);
  FSE_normalize_count_primary<MaxML, SEQ_COUNT_WIDTH, CODE_WIDTH,
                              ML_MAX_TABLELOG, false, 0, true>(
      src_size, block_num, ml_count_primary_stream,
      ml_primary_normalized_header_stream, ml_primary_normalized_table_stream,
      ml_use_m2_stream);

  FSE_normalize_count_m2<MaxLL, SEQ_COUNT_WIDTH, CODE_WIDTH, LL_MAX_TABLELOG,
                         false, 0, true>(
      src_size, block_num, ll_count_m2_stream, ll_use_m2_stream,
      ll_m2_normalized_header_stream, ll_m2_normalized_table_stream);
  FSE_normalize_count_m2<MaxOff, SEQ_COUNT_WIDTH, CODE_WIDTH, OFF_MAX_TABLELOG,
                         false, 0, true>(
      src_size, block_num, off_count_m2_stream, off_use_m2_stream,
      off_m2_normalized_header_stream, off_m2_normalized_table_stream);
  FSE_normalize_count_m2<MaxML, SEQ_COUNT_WIDTH, CODE_WIDTH, ML_MAX_TABLELOG,
                         false, 0, true>(
      src_size, block_num, ml_count_m2_stream, ml_use_m2_stream,
      ml_m2_normalized_header_stream, ml_m2_normalized_table_stream);

  fse_write_ncount<CODE_WIDTH, LL_MAX_TABLELOG, true>(
      src_size, block_num, ll_primary_normalized_header_stream,
      ll_m2_normalized_header_stream, fse_header_llstream);
  fse_write_ncount<CODE_WIDTH, OFF_MAX_TABLELOG, true>(
      src_size, block_num, off_primary_normalized_header_stream,
      off_m2_normalized_header_stream, fse_header_offstream);
  fse_write_ncount<CODE_WIDTH, ML_MAX_TABLELOG, true>(
      src_size, block_num, ml_primary_normalized_header_stream,
      ml_m2_normalized_header_stream, fse_header_mlstream);

#if ZSTD_ENABLE_DICTIONARY
  ZSTD_encode_sequence_wrapper_dict<lit_type, MaxLL, LL_MAX_TABLELOG,
                                    LL_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_ll_stream,
      ll_primary_normalized_table_stream, ll_m2_normalized_table_stream,
      dict_ll_fse_meta_stream, dict_ll_fse_symbol_stream,
      dict_ll_fse_state_stream, ll_bitstream);
  ZSTD_encode_sequence_wrapper_dict<off_type, MaxOff, OFF_MAX_TABLELOG,
                                    OFF_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_off_stream,
      off_primary_normalized_table_stream, off_m2_normalized_table_stream,
      dict_off_fse_meta_stream, dict_off_fse_symbol_stream,
      dict_off_fse_state_stream, off_bitstream);
  ZSTD_encode_sequence_wrapper_dict<ml_type, MaxML, ML_MAX_TABLELOG,
                                    ML_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_ml_stream,
      ml_primary_normalized_table_stream, ml_m2_normalized_table_stream,
      dict_ml_fse_meta_stream, dict_ml_fse_symbol_stream,
      dict_ml_fse_state_stream, ml_bitstream);
#else
  ZSTD_encode_sequence_wrapper<lit_type, MaxLL, LL_MAX_TABLELOG,
                               LL_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_ll_stream,
      ll_primary_normalized_table_stream, ll_m2_normalized_table_stream,
      ll_bitstream);
  ZSTD_encode_sequence_wrapper<off_type, MaxOff, OFF_MAX_TABLELOG,
                               OFF_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_off_stream,
      off_primary_normalized_table_stream, off_m2_normalized_table_stream,
      off_bitstream);
  ZSTD_encode_sequence_wrapper<ml_type, MaxML, ML_MAX_TABLELOG,
                               ML_MAX_TABLE_SIZE>(
      src_size, block_num, reverse_ml_stream,
      ml_primary_normalized_table_stream, ml_m2_normalized_table_stream,
      ml_bitstream);
#endif

  huf_build_tree(src_size, block_num, huf_sorted_count_stream,
                 huf_tree_parent_stream, huf_tree_leafc_stream);
  huf_compute_bitlen(src_size, block_num, huf_tree_parent_stream,
                     huf_tree_leafc_stream, huf_length_hist_stream);
  huf_tree_trucate(src_size, block_num, huf_length_hist_stream,
                   huf_trucated_canonize_stream, huf_trucated_codeword_stream);

#if ZSTD_ENABLE_DICTIONARY
  huf_canonize_dict_4x(src_size, block_num, dict_huf_canonize_repeat_mode_stream,
                    dict_huf_canonize_stream, huf_ctx_stream,
                    first_block_stream, huf_meta_first_block_stream,
                    huf_sorted_node_canon_stream, huf_trucated_canonize_stream,
                    huf_symbits_encoder_stream, huf_header_lengths4,
                    huf_table_reverse_stream, literal_repeat_flag_stream,
                    codeword_repeat_flag_stream);
  unpack_huf_header_lengths_4x(block_num, huf_header_lengths4, huf_symbits_writer_stream);
#else
  huf_canonize_4x(src_size, block_num, huf_ctx_stream, first_block_stream,
               huf_meta_first_block_stream, huf_sorted_node_canon_stream,
               huf_trucated_canonize_stream, huf_symbits_encoder_stream,
               huf_header_lengths4, huf_table_reverse_stream,
               literal_repeat_flag_stream, codeword_repeat_flag_stream);
  unpack_huf_header_lengths_4x(block_num, huf_header_lengths4, huf_symbits_writer_stream);
#endif

  huf_table_hist(src_size, block_num, huf_symbits_writer_stream,
                 huf_count_primary_stream, huf_count_m2_stream,
                 huf_raw_weight_stream);
  FSE_normalize_count_primary<
      LitHufLog, HUF_COUNT_WIDTH, HUF_HEADER_TABLELOG_WIDTH,
      MAX_FSE_TABLELOG_FOR_HUFF_HEADER, true, HUF_NUM_ELEMENTS>(
      src_size, block_num, huf_count_primary_stream,
      huf_primary_normalized_header_stream, huf_primary_normalized_table_stream,
      huf_use_m2_stream);
  FSE_normalize_count_m2<LitHufLog, HUF_COUNT_WIDTH, HUF_HEADER_TABLELOG_WIDTH,
                         MAX_FSE_TABLELOG_FOR_HUFF_HEADER, true,
                         HUF_NUM_ELEMENTS>(
      src_size, block_num, huf_count_m2_stream, huf_use_m2_stream,
      huf_m2_normalized_header_stream, huf_m2_normalized_table_stream);

  fse_write_ncount<HUF_HEADER_TABLELOG_WIDTH, MAX_FSE_TABLELOG_FOR_HUFF_HEADER>(
      src_size, block_num, huf_primary_normalized_header_stream,
      huf_m2_normalized_header_stream, huf_fse_header_stream);

  ZSTD_encode_wrapper<LitHufLog, HUF_SYMBOL_WIDTH, MAX_FSE_TABLESIZE_FOR_HUFF_HEADER,
                      MAX_FSE_TABLELOG_FOR_HUFF_HEADER>(
      src_size, block_num, huf_table_reverse_stream,
      huf_primary_normalized_table_stream, huf_m2_normalized_table_stream,
      huf_table_bitstream);

#if ZSTD_ENABLE_DICTIONARY
  huf_codeword_dict_4x(block_num, huf_ctx_codeword_stream, huf_trucated_codeword_stream,
                       codeword_repeat_flag_stream, huf_symbits_encoder_stream,
                       huf_encode_table_stream1, huf_encode_table_stream2,
                       huf_encode_table_stream3, huf_encode_table_stream4);
  huf_encode_dict_table4x_2x(block_num, dict_huf_encode_stream1,
                             huf_encode_table_stream1, reverse_literal_stream1,
                             literal_bitstream1);
  huf_encode_dict_table4x_2x(block_num, dict_huf_encode_stream2,
                             huf_encode_table_stream2, reverse_literal_stream2,
                             literal_bitstream2);
  huf_encode_dict_table4x_2x(block_num, dict_huf_encode_stream3,
                             huf_encode_table_stream3, reverse_literal_stream3,
                             literal_bitstream3);
  huf_encode_dict_table4x_2x(block_num, dict_huf_encode_stream4,
                             huf_encode_table_stream4, reverse_literal_stream4,
                             literal_bitstream4);
#else
  huf_codeword_4x(block_num, huf_ctx_codeword_stream, huf_trucated_codeword_stream,
                  codeword_repeat_flag_stream, huf_symbits_encoder_stream,
                  huf_encode_table_stream1, huf_encode_table_stream2,
                  huf_encode_table_stream3, huf_encode_table_stream4);
  huf_encode_table4x_2x(block_num, huf_encode_table_stream1, reverse_literal_stream1,
                        literal_bitstream1);
  huf_encode_table4x_2x(block_num, huf_encode_table_stream2, reverse_literal_stream2,
                        literal_bitstream2);
  huf_encode_table4x_2x(block_num, huf_encode_table_stream3, reverse_literal_stream3,
                        literal_bitstream3);
  huf_encode_table4x_2x(block_num, huf_encode_table_stream4, reverse_literal_stream4,
                        literal_bitstream4);
#endif

  sequence_header_writer_pack<LL_MAX_TABLELOG, OFF_MAX_TABLELOG, ML_MAX_TABLELOG>(
      block_num, fse_header_llstream, fse_header_offstream, fse_header_mlstream,
      ll_hsize_stream, off_hsize_stream, ml_hsize_stream, seq_header_words);
  sequence_bitstream_writer_pack(block_num, ll_bitstream, off_bitstream, ml_bitstream,
                                 seq_size_stream, seq_words);

  literal_header_bitstream_writer_pack(block_num, huf_fse_header_stream,
                                       huf_table_bitstream, huf_raw_weight_stream,
                                       literal_header_size_stream, lit_table_words);
  literal_encoded_writer_huf2x(block_num, literal_bitstream1, literal_encoded_size_stream1, enc1_words);
  literal_encoded_writer_huf2x(block_num, literal_bitstream2, literal_encoded_size_stream2, enc2_words);
  literal_encoded_writer_huf2x(block_num, literal_bitstream3, literal_encoded_size_stream3, enc3_words);
  literal_encoded_writer_huf2x(block_num, literal_bitstream4, literal_encoded_size_stream4, enc4_words);

  meta_writer(src_size, block_num, sequence_count_stream, literal_size_stream,
              literal_mode_stream, literal_repeat_flag_stream,
              huf_meta_first_block_stream, literal_header_size_stream,
              literal_encoded_size_stream1, literal_encoded_size_stream2,
              literal_encoded_size_stream3, literal_encoded_size_stream4,
              ll_hsize_stream, off_hsize_stream, ml_hsize_stream,
              seq_size_stream, task_meta_stream, table_patch, encoded_patch,
              raw_patch, sequence_patch, out_meta);
}
#endif
