#pragma once
#include "lz77.hpp"
#include "../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>

#if ZSTD_MULTI_ENGINE
template <int PID>
static void lz77_engine(
#if ZSTD_ENABLE_DICTIONARY
    const ap_uint<32> dict_size, const off_type dict_rep1,
    const off_type dict_rep2, const off_type dict_rep3,
    hls::stream<DictHashTableWord> &dict_window_word_stream,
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
    const ap_uint<32> file_count, hls::stream<FileInfo> &fileinfo_in,
    hls::stream<SrcReadInfo> &src_info_out,
    hls::stream<DictHashTableWord> &src_word_stream,
    hls::stream<SrcBurstToken> &src_burst_token_stream,
    hls::stream<LiteralPack> &filtered_literal_stream,
    hls::stream<SeqValPack<lit_type>> &ll_sequence_stream,
    hls::stream<SeqValPack<off_type>> &off_sequence_stream,
    hls::stream<SeqValPack<ml_type>> &ml_sequence_stream,
    hls::stream<SeqPack> &reverse_sequence_stream,
    hls::stream<ap_uint<32>> &literal_block_count_stream,
    hls::stream<ap_uint<32>> &ll_block_count_stream,
    hls::stream<ap_uint<32>> &off_block_count_stream,
    hls::stream<ap_uint<32>> &ml_block_count_stream,
    hls::stream<BlockTask> &task_ready_out,
    hls::stream<BlockTask> &task_raw_out) {
#pragma HLS INLINE

  hls::stream<FileInfo> info_unpack_stream;
#if ZSTD_HASH8_ENABLED
  hls::stream<FileInfo> info_long_hash_stream;
#endif
#if ZSTD_HASH4_ENABLED
  hls::stream<FileInfo> info_hash_stream;
#endif
  hls::stream<FileInfo> info_select_stream;
  hls::stream<FileInfo> info_match_stream;
  hls::stream<FileInfo> info_repcode_stream;
  hls::stream<FileInfo> info_tagger_stream;
#pragma HLS STREAM variable = info_unpack_stream depth = 4
#if ZSTD_HASH8_ENABLED
#pragma HLS STREAM variable = info_long_hash_stream depth = 4
#endif
#if ZSTD_HASH4_ENABLED
#pragma HLS STREAM variable = info_hash_stream depth = 4
#endif
#pragma HLS STREAM variable = info_select_stream depth = 4
#pragma HLS STREAM variable = info_match_stream depth = 4
#pragma HLS STREAM variable = info_repcode_stream depth = 4
#pragma HLS STREAM variable = info_tagger_stream depth = 4

#if ZSTD_HASH8_ENABLED
  hls::stream<DTYPE> long_hash_byte_stream;
#endif
#if ZSTD_HASH4_ENABLED
  hls::stream<DTYPE> hash_byte_stream;
#endif
  hls::stream<DTYPE> match_byte_stream;
#if ZSTD_HASH8_ENABLED
  hls::stream<HashHit> long_candidate_pos_stream;
#endif
#if ZSTD_HASH4_ENABLED
  hls::stream<HashHit> candidate_pos_stream;
#endif
  hls::stream<MatchCandidate> match_candidate_stream;
  hls::stream<SeqDataPack> sequence_data_stream;
#if ZSTD_HASH8_ENABLED
#pragma HLS STREAM variable = long_hash_byte_stream
#endif
#if ZSTD_HASH4_ENABLED
#pragma HLS STREAM variable = hash_byte_stream depth = 32
#endif
#pragma HLS STREAM variable = match_byte_stream depth = 32
#if ZSTD_ENABLE_DICTIONARY
#if ZSTD_HASH8_ENABLED
#pragma HLS STREAM variable = long_candidate_pos_stream depth = 16
#endif
#if ZSTD_HASH4_ENABLED
#pragma HLS STREAM variable = candidate_pos_stream depth = 16
#endif
#else
#if ZSTD_HASH8_ENABLED
#pragma HLS STREAM variable = long_candidate_pos_stream
#endif
#if ZSTD_HASH4_ENABLED
#pragma HLS STREAM variable = candidate_pos_stream
#endif
#endif
#pragma HLS STREAM variable = match_candidate_stream
#pragma HLS STREAM variable = sequence_data_stream

  file_fanout(file_count, fileinfo_in, src_info_out, info_unpack_stream,
#if ZSTD_HASH8_ENABLED
              info_long_hash_stream,
#endif
#if ZSTD_HASH4_ENABLED
              info_hash_stream,
#endif
              info_select_stream,
              info_match_stream, info_repcode_stream,
              literal_block_count_stream, ll_block_count_stream,
              off_block_count_stream, ml_block_count_stream,
              info_tagger_stream);
  block_tagger(file_count, info_tagger_stream, task_ready_out, task_raw_out);

#if ZSTD_ENABLE_DICTIONARY
  unpack_src_reserved<SRC_READ_BURST_BEATS>(
      file_count, info_unpack_stream, src_word_stream, src_burst_token_stream,
#if ZSTD_HASH8_ENABLED
      long_hash_byte_stream,
#endif
#if ZSTD_HASH4_ENABLED
      hash_byte_stream,
#endif
      match_byte_stream);
#if ZSTD_HASH8_ENABLED
  long_hash_lookup_dict<PID>(long_dict_request_out, long_hash_byte_stream,
                             dict_size, file_count, info_long_hash_stream,
                             long_candidate_pos_stream);
#endif
#if ZSTD_HASH4_ENABLED
  hash_lookup_dict<PID>(dict_request_out, hash_byte_stream, dict_size,
                        file_count, info_hash_stream, candidate_pos_stream);
#endif
  select_match_candidate<PID>(file_count, info_select_stream,
#if ZSTD_HASH8_ENABLED
                              long_candidate_pos_stream, long_dict_hit_in,
#endif
#if ZSTD_HASH4_ENABLED
                              candidate_pos_stream, dict_hit_in,
#endif
                              match_candidate_stream);
  match_extension_dict<PID>(file_count, dict_size, info_match_stream,
                            dict_window_word_stream, match_byte_stream,
                            match_candidate_stream, sequence_data_stream,
                            filtered_literal_stream);
  repcode_transform_sequence_stream(
      file_count, dict_rep1, dict_rep2, dict_rep3, info_repcode_stream,
      sequence_data_stream, ll_sequence_stream, off_sequence_stream,
      ml_sequence_stream, reverse_sequence_stream);
#else
  unpack_src_reserved<SRC_READ_BURST_BEATS>(
      file_count, info_unpack_stream, src_word_stream, src_burst_token_stream,
#if ZSTD_HASH8_ENABLED
      long_hash_byte_stream,
#endif
#if ZSTD_HASH4_ENABLED
      hash_byte_stream,
#endif
      match_byte_stream);
#if ZSTD_HASH8_ENABLED
  long_hash_lookup<PID>(long_hash_byte_stream, file_count,
                        info_long_hash_stream, long_candidate_pos_stream);
#endif
#if ZSTD_HASH4_ENABLED
  hash_lookup<PID>(hash_byte_stream, file_count, info_hash_stream,
                   candidate_pos_stream);
#endif
  select_match_candidate<PID>(file_count, info_select_stream,
#if ZSTD_HASH8_ENABLED
                              long_candidate_pos_stream,
#endif
#if ZSTD_HASH4_ENABLED
                              candidate_pos_stream,
#endif
                              match_candidate_stream);
  match_extension(file_count, info_match_stream, match_byte_stream,
                  match_candidate_stream, sequence_data_stream,
                  filtered_literal_stream);
  repcode_transform_sequence_stream(
      file_count, (off_type)1, (off_type)4, (off_type)8, info_repcode_stream,
      sequence_data_stream, ll_sequence_stream, off_sequence_stream,
      ml_sequence_stream, reverse_sequence_stream);
#endif
}
#endif
