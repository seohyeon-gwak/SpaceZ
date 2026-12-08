#pragma once
#include "lz77_engine_2x.hpp"
#include "lz77_frontend_dict_2x.hpp"
#if ZSTD_ENABLE_DICTIONARY && ZSTD_LZ77_2X
template <int PID, unsigned EPOCH_LIMIT = EPOCH_MAX, bool RESERVED = true,
          unsigned BURST_LEN = SRC_READ_BURST_BEATS>
void lz77_engine_dict_2x(
    ap_uint<32> files, ap_uint<32> dict_size, off_type rep1, off_type rep2,
    off_type rep3, hls::stream<DictHashTableWord> &dict_window,
#if ZSTD_HASH8_ENABLED
    hls::stream<DictHashTableWord> &dict_table8,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<DictHashTableWord> &dict_table4,
#endif
    hls::stream<FileInfo> &info, hls::stream<SrcReadInfo> &src_info,
    hls::stream<DictHashTableWord> &words, hls::stream<SrcBurstToken> &tokens,
    hls::stream<LiteralPack2> &literals, hls::stream<SeqValPack<lit_type>> &ll,
    hls::stream<SeqValPack<off_type>> &off, hls::stream<SeqValPack<ml_type>> &ml,
    hls::stream<SeqPack> &sequences, hls::stream<ap_uint<32>> &lit_blocks,
    hls::stream<ap_uint<32>> &ll_blocks, hls::stream<ap_uint<32>> &off_blocks,
    hls::stream<ap_uint<32>> &ml_blocks, hls::stream<BlockTask> &ready_tasks,
    hls::stream<BlockTask> &raw_tasks) {
#pragma HLS INLINE
  static_assert(PID >= 0 && ZSTD_DICTIONARY_ENABLED,
                "requires dictionary mode and PID >= 0");
  hls::stream<FileInfo> unpack_info, select_info, match_info, rep_info, tag_info;
#pragma HLS STREAM variable = unpack_info depth = 4
#pragma HLS STREAM variable = select_info depth = 4
#pragma HLS STREAM variable = match_info depth = 4
#pragma HLS STREAM variable = rep_info depth = 4
#pragma HLS STREAM variable = tag_info depth = 4
#if ZSTD_HASH8_ENABLED
  hls::stream<FileInfo> hash8_info;
  hls::stream<Lz77BytePack2> bytes8;
  hls::stream<HashHitPack2> hits8;
#pragma HLS STREAM variable = hash8_info depth = 4
#pragma HLS STREAM variable = bytes8 depth = 32
#pragma HLS STREAM variable = hits8 depth = 16
#endif
#if ZSTD_HASH4_ENABLED
  hls::stream<FileInfo> hash4_info;
  hls::stream<Lz77BytePack2> bytes4;
  hls::stream<HashHitPack2> hits4;
#pragma HLS STREAM variable = hash4_info depth = 4
#pragma HLS STREAM variable = bytes4 depth = 32
#pragma HLS STREAM variable = hits4 depth = 16
#endif
  hls::stream<Lz77BytePack2> match_bytes;
  hls::stream<DictPreparedMatch2> candidates;
  hls::stream<SeqDataPack> raw_sequences;
#pragma HLS STREAM variable = match_bytes depth = 32
#pragma HLS STREAM variable = candidates depth = 16
#pragma HLS STREAM variable = raw_sequences depth = 16
  file_fanout_2x(files, info, src_info, unpack_info,
#if ZSTD_HASH8_ENABLED
                 hash8_info,
#endif
#if ZSTD_HASH4_ENABLED
                 hash4_info,
#endif
                 select_info, match_info, rep_info, tag_info, lit_blocks, ll_blocks,
                 off_blocks, ml_blocks);
  block_tagger_2x(files, tag_info, ready_tasks, raw_tasks);
  unpack_src_2x<RESERVED, BURST_LEN>(files, unpack_info, words, tokens,
#if ZSTD_HASH8_ENABLED
                                     bytes8,
#endif
#if ZSTD_HASH4_ENABLED
                                     bytes4,
#endif
                                     match_bytes);
#if ZSTD_HASH8_ENABLED
  hash_lookup_dict_2x<8, SRC_LONG_HASH_LOG, HASH_TABLE_LOG, PID,
                      LONG_DICT_HASH_PARTITION_FACTOR>(files, dict_size, dict_table8,
                                                       hash8_info, bytes8, hits8);
#endif
#if ZSTD_HASH4_ENABLED
  hash_lookup_dict_2x<4, SRC_SHORT_HASH_LOG, CHAIN_LOG, PID,
                      SHORT_DICT_HASH_PARTITION_FACTOR>(files, dict_size, dict_table4,
                                                        hash4_info, bytes4, hits4);
#endif
  select_match_candidate_dict_2x<PID, EPOCH_LIMIT>(files, dict_size, select_info,
#if ZSTD_HASH8_ENABLED
                                                   hits8,
#endif
#if ZSTD_HASH4_ENABLED
                                                   hits4,
#endif
                                                   candidates);
  match_extension_dict_2x<PID>(files, dict_size, dict_window, match_info, match_bytes,
                               candidates, raw_sequences, literals);
  repcode_transform_sequence_stream(files, rep1, rep2, rep3, rep_info, raw_sequences,
                                    ll, off, ml, sequences);
}

#endif
