#pragma once
#include "lz77_frontend_2x.hpp"

static void file_fanout_2x(ap_uint<32> files, hls::stream<FileInfo> &in,
    hls::stream<SrcReadInfo> &src_info, hls::stream<FileInfo> &unpack_info,
#if ZSTD_HASH8_ENABLED
    hls::stream<FileInfo> &hash8_info,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<FileInfo> &hash4_info,
#endif
    hls::stream<FileInfo> &select_info, hls::stream<FileInfo> &match_info,
    hls::stream<FileInfo> &rep_info, hls::stream<FileInfo> &tag_info,
    hls::stream<ap_uint<32>> &lit_blocks, hls::stream<ap_uint<32>> &ll_blocks,
    hls::stream<ap_uint<32>> &off_blocks, hls::stream<ap_uint<32>> &ml_blocks) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = in.read();
    const ap_uint<32> words = (me2_file_size(fi) + DICT_HASH_TABLE_AXI_BYTES - 1) / DICT_HASH_TABLE_AXI_BYTES;
    src_info.write(SrcReadInfo{fi.src_word_offset, words, 0});
    unpack_info.write(fi);
#if ZSTD_HASH8_ENABLED
    hash8_info.write(fi);
#endif
#if ZSTD_HASH4_ENABLED
    hash4_info.write(fi);
#endif
    select_info.write(fi); match_info.write(fi); rep_info.write(fi);
    if (fi.block_num != 0) {
      lit_blocks.write(fi.block_num); ll_blocks.write(fi.block_num);
      off_blocks.write(fi.block_num); ml_blocks.write(fi.block_num);
    }
    tag_info.write(fi);
  }
  src_info.write(SrcReadInfo{0, 0, 1});
}

static void block_tagger_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<BlockTask> &ready, hls::stream<BlockTask> &raw) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = info.read();
    for (ap_uint<32> b = 0; b < fi.block_num; ++b) {
#pragma HLS PIPELINE II = 1
      const ap_uint<1> last = b + 1 == fi.block_num;
      const BlockTask task{fi.base_global_block_id + b, fi.file_id, b,
          (ap_uint<32>)me2_file_size(fi), fi.dict_id, last ? fi.last_block_size : (ap_uint<32>)ZSTD_BLOCK_SIZE, last, fi.prod_id};
      ready.write(task); raw.write(task);
    }
  }
}

template <int PID, unsigned EPOCH_LIMIT = EPOCH_MAX, bool RESERVED = true,
          unsigned BURST_LEN = SRC_READ_BURST_BEATS>
void lz77_engine_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<SrcReadInfo> &src_info, hls::stream<DictHashTableWord> &words,
    hls::stream<SrcBurstToken> &tokens, hls::stream<LiteralPack2> &literals,
    hls::stream<SeqValPack<lit_type>> &ll, hls::stream<SeqValPack<off_type>> &off,
    hls::stream<SeqValPack<ml_type>> &ml, hls::stream<SeqPack> &sequences,
    hls::stream<ap_uint<32>> &lit_blocks, hls::stream<ap_uint<32>> &ll_blocks,
    hls::stream<ap_uint<32>> &off_blocks, hls::stream<ap_uint<32>> &ml_blocks,
    hls::stream<BlockTask> &ready_tasks, hls::stream<BlockTask> &raw_tasks) {
#pragma HLS INLINE
  static_assert(PID >= 0 && !ZSTD_DICTIONARY_ENABLED, "requires plain mode and PID >= 0");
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
  hls::stream<PreparedMatchCandidatePack2> candidates;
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
      select_info, match_info, rep_info, tag_info, lit_blocks, ll_blocks, off_blocks, ml_blocks);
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
  source_hash_lookup_2x<8, SRC_LONG_HASH_LOG, PID, EPOCH_LIMIT, 8>(files, hash8_info, bytes8, hits8);
#endif
#if ZSTD_HASH4_ENABLED
  source_hash_lookup_2x<4, SRC_SHORT_HASH_LOG, PID, EPOCH_LIMIT, 4>(files, hash4_info, bytes4, hits4);
#endif
  select_match_candidate_2x<PID, EPOCH_LIMIT>(files, select_info,
#if ZSTD_HASH8_ENABLED
      hits8,
#endif
#if ZSTD_HASH4_ENABLED
      hits4,
#endif
      candidates);
  match_extension_2x<PID>(files, match_info, match_bytes, candidates, raw_sequences, literals);
  repcode_transform_sequence_stream(files, (off_type)1, (off_type)4, (off_type)8,
      rep_info, raw_sequences, ll, off, ml, sequences);
}
