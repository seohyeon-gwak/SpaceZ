#pragma once
#include "lz77_frontend_2x.hpp"
#include "lz77_match_dict_2x.hpp"
#if ZSTD_ENABLE_DICTIONARY && ZSTD_LZ77_2X
template <unsigned HASH_BITS, int PID, unsigned KIND, unsigned PARTITION>
void lookup_dictionary_2x(ap_uint<32> files, ap_uint<32> dict_size,
                          hls::stream<DictHashTableWord> &table_words,
                          hls::stream<FileInfo> &info,
                          hls::stream<HashJob2<HASH_BITS>> &jobs,
                          hls::stream<HashHitPack2> &hits) {
#pragma HLS INLINE off
  static DictHashEntry table[1u << HASH_BITS] = {};
#pragma HLS BIND_STORAGE variable=table type=RAM_T2P impl=URAM
#pragma HLS aggregate variable=table
  ZSTD_HLS_PRAGMA(HLS ARRAY_PARTITION variable=table cyclic factor=PARTITION)
  static Md2Size stored_size = 0;
  if (dict_size != 0)
    stored_size = dict_size;
  load_precomputed_dict_hash_table<(1u << HASH_BITS), PARTITION>(table_words, dict_size,
                                                                 table);
  for (ap_uint<32> f = 0; f < files; ++f) {
    const me2_position_t size = me2_file_size(info.read());
  dict2_lookup_loop:
    for (me2_position_t p = 0; p < size; p += 2) {
#pragma HLS PIPELINE II=1
      const auto job = jobs.read();
      const DictHashEntry e0 = table[job.lane0.hash], e1 = table[job.lane1.hash];
      const me2_position_t v = stored_size + p;
      const ap_uint<POSITION_BITS> q0 = e0.pos - 1, q1 = e1.pos - 1;
      const bool valid0 = job.lane0.emit && e0.pos != 0 && q0 < stored_size && v > q0 &&
                          v - q0 <= WINDOW_SIZE &&
                          e0.bytes == job.tag_window.range(31, 0);
      const bool valid1 = job.lane1.emit && e1.pos != 0 && q1 < stored_size &&
                          v + 1 > q1 && v + 1 - q1 <= WINDOW_SIZE &&
                          e1.bytes == job.tag_window.range(39, 8);
      hits.write(HashHitPack2{HashCandidate2{q0, valid0}, HashCandidate2{q1, valid1}});
    }
  }
}

static void dict2_fanout_info(ap_uint<32> files, hls::stream<FileInfo> &in,
                              hls::stream<FileInfo> &src_info,
                              hls::stream<FileInfo> &query_info,
                              hls::stream<FileInfo> &lookup_info,
                              hls::stream<FileInfo> &split_info,
                              hls::stream<FileInfo> &merge_info) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
#pragma HLS PIPELINE II=1
    auto fi = in.read();
    src_info.write(fi);
    query_info.write(fi);
    lookup_info.write(fi);
    split_info.write(fi);
    merge_info.write(fi);
  }
}

template <unsigned SRC_BITS, unsigned DICT_BITS>
void split_dictionary_jobs_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
                              hls::stream<HashJob2<DICT_BITS>> &in,
                              hls::stream<HashJob2<SRC_BITS>> &src,
                              hls::stream<HashJob2<DICT_BITS>> &dict) {
#pragma HLS INLINE off
  static_assert(SRC_BITS <= DICT_BITS, "SRC_BITS exceeds DICT_BITS");
  for (ap_uint<32> f = 0; f < files; ++f) {
    auto size = me2_file_size(info.read());
    for (me2_position_t p = 0; p < size; p += 2) {
#pragma HLS PIPELINE II=1
      const auto d = in.read();
      HashJob2<SRC_BITS> q;
      q.pos = d.pos;
      q.tag_window = d.tag_window;
      q.last = d.last;
      q.lane0 = HashQuery2<SRC_BITS>{
          ap_uint<SRC_BITS>(d.lane0.hash >> (DICT_BITS - SRC_BITS)), d.lane0.update,
          d.lane0.emit};
      q.lane1 = HashQuery2<SRC_BITS>{
          ap_uint<SRC_BITS>(d.lane1.hash >> (DICT_BITS - SRC_BITS)), d.lane1.update,
          d.lane1.emit};
      q.same = q.lane0.hash == q.lane1.hash;
      q.conflict = q.lane0.update && q.lane1.update && !q.same &&
                   ((q.lane0.hash & (ZSTD_LZ77_HASH_BANKS - 1)) ==
                    (q.lane1.hash & (ZSTD_LZ77_HASH_BANKS - 1)));
      src.write(q);
      dict.write(d);
    }
  }
}

template <int PID, unsigned KIND>
void merge_dictionary_hits_2x(ap_uint<32> files, ap_uint<32> dict_size,
                              hls::stream<FileInfo> &info,
                              hls::stream<HashHitPack2> &src,
                              hls::stream<HashHitPack2> &dict,
                              hls::stream<HashHitPack2> &out) {
#pragma HLS INLINE off
  static Md2Size stored_size = 0;
  if (dict_size != 0)
    stored_size = dict_size;
  for (ap_uint<32> f = 0; f < files; ++f) {
    auto size = me2_file_size(info.read());
    for (me2_position_t p = 0; p < size; p += 2) {
#pragma HLS PIPELINE II=1
      auto a = src.read();
      auto b = dict.read();
      a.lane0.pos += stored_size;
      a.lane1.pos += stored_size;
      out.write(HashHitPack2{a.lane0.valid ? a.lane0 : b.lane0,
                             a.lane1.valid ? a.lane1 : b.lane1});
    }
  }
}

template <unsigned K, unsigned SRC_BITS, unsigned DICT_BITS, int PID,
          unsigned PARTITION>
void hash_lookup_dict_2x(ap_uint<32> files, ap_uint<32> dict_size,
                         hls::stream<DictHashTableWord> &table_words,
                         hls::stream<FileInfo> &info, hls::stream<Lz77BytePack2> &bytes,
                         hls::stream<HashHitPack2> &out) {
#pragma HLS INLINE
  hls::stream<FileInfo> si, qi, li, xi, mi;
  hls::stream<HashJob2<SRC_BITS>> source_jobs;
  hls::stream<HashJob2<DICT_BITS>> dict_jobs;
  hls::stream<HashHitPack2> sh, dh;
  hls::stream<HashJob2<DICT_BITS>> jobs;
#pragma HLS STREAM variable=si depth=4
#pragma HLS STREAM variable=qi depth=4
#pragma HLS STREAM variable=li depth=4
#pragma HLS STREAM variable=mi depth=4
#pragma HLS STREAM variable=xi depth=4
#pragma HLS STREAM variable=source_jobs depth=16
#pragma HLS STREAM variable=dict_jobs depth=16
#pragma HLS STREAM variable=sh depth=16
#pragma HLS STREAM variable=dh depth=16
#pragma HLS STREAM variable=jobs depth=16
  dict2_fanout_info(files, info, si, qi, li, xi, mi);
  make_hash_jobs_2x<K, DICT_BITS>(files, qi, bytes, jobs);
  split_dictionary_jobs_2x<SRC_BITS, DICT_BITS>(files, xi, jobs, source_jobs,
                                                dict_jobs);
  hash_table_lookup_2x<SRC_BITS, PID, EPOCH_MAX, K>(files, si, source_jobs, sh);
  lookup_dictionary_2x<DICT_BITS, PID, K, PARTITION>(files, dict_size, table_words, li,
                                                     dict_jobs, dh);
  merge_dictionary_hits_2x<PID, K>(files, dict_size, mi, sh, dh, out);
}

template <int INST = 0, unsigned EPOCH_LIMIT = EPOCH_MAX>
void select_match_candidate_dict_2x(ap_uint<32> files, ap_uint<32> dict_size,
                                    hls::stream<FileInfo> &info,
#if ZSTD_HASH8_ENABLED
                                    hls::stream<HashHitPack2> &hits8,
#endif
#if ZSTD_HASH4_ENABLED
                                    hls::stream<HashHitPack2> &hits4,
#endif
                                    hls::stream<DictPreparedMatch2> &out) {
#pragma HLS INLINE off
  static Md2Size stored_dict_size = 0;
  if (dict_size != 0)
    stored_dict_size = dict_size;
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = info.read();
    for (ap_uint<32> block = 0; block < fi.block_num; ++block) {
      const ap_uint<32> size =
          block + 1 == fi.block_num ? fi.last_block_size : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      const me2_position_t base = (me2_position_t)block * ZSTD_BLOCK_SIZE;
      const ap_uint<32> pairs = (size + 1) >> 1;
      if (pairs == 0)
        continue;
#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
      constexpr unsigned DELAY = 2;
#else
      constexpr unsigned DELAY = 0;
#endif
      MatchCandidate longs[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
      MatchCandidate shorts[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
      ap_uint<POSITION_BITS + 1> plus1[4] = {0, 0, 0, 0}, plus2[4] = {0, 0, 0, 0};
#pragma HLS ARRAY_PARTITION variable = longs complete
#pragma HLS ARRAY_PARTITION variable = shorts complete
#pragma HLS ARRAY_PARTITION variable = plus1 complete
#pragma HLS ARRAY_PARTITION variable = plus2 complete
    select_match_candidate_2x_loop:
      for (ap_uint<32> beat = 0; beat < pairs + DELAY; ++beat) {
#pragma HLS PIPELINE II = 1
        MatchCandidate incoming_short[2] = {{0, 0}, {0, 0}};
        MatchCandidate incoming_long[2] = {{0, 0}, {0, 0}};
#pragma HLS ARRAY_PARTITION variable = incoming_short complete
#pragma HLS ARRAY_PARTITION variable = incoming_long complete
        if (beat < pairs) {
#if ZSTD_HASH8_ENABLED
          const HashHitPack2 h8 = hits8.read();
#endif
#if ZSTD_HASH4_ENABLED
          const HashHitPack2 h4 = hits4.read();
#endif
          for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
#if ZSTD_HASH4_ENABLED
            const HashCandidate2 h = lane == 0 ? h4.lane0 : h4.lane1;
            if (2 * beat + lane < size && h.valid)
              incoming_short[lane] = MatchCandidate{h.pos, 1};
#endif
#if ZSTD_HASH8_ENABLED
            const HashCandidate2 l = lane == 0 ? h8.lane0 : h8.lane1;
            if (2 * beat + lane < size && l.valid)
              incoming_long[lane] = MatchCandidate{l.pos, 1};
#endif
          }
        }
        MatchCandidate selected[2] = {{0, 0}, {0, 0}};
#pragma HLS ARRAY_PARTITION variable = selected complete
        for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
          const bool suppress =
              longs[lane + 1].valid
                  ? (ap_uint<POSITION_BITS + 1>)longs[lane + 1].pos != plus1[lane]
                  : longs[lane + 2].valid &&
                        (ap_uint<POSITION_BITS + 1>)longs[lane + 2].pos != plus2[lane];
          selected[lane] = longs[lane].valid ? longs[lane] : shorts[lane];
          if (!longs[lane].valid && suppress)
            selected[lane].valid = 0;
#else
          selected[lane] =
              incoming_long[lane].valid ? incoming_long[lane] : incoming_short[lane];
#endif
        }
        if (beat >= DELAY) {
          const me2_position_t p = base + 2 * (beat - DELAY);
          out.write(md2_prepare_candidates(
              p + stored_dict_size, MatchCandidatePack2{selected[0], selected[1]},
              stored_dict_size));
        }
        for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
          longs[lane] = longs[lane + 2];
          shorts[lane] = shorts[lane + 2];
          plus1[lane] = plus1[lane + 2];
          plus2[lane] = plus2[lane + 2];
          longs[lane + 2] = incoming_long[lane];
          shorts[lane + 2] = incoming_short[lane];
          plus1[lane + 2] = (ap_uint<POSITION_BITS + 1>)incoming_short[lane].pos + 1;
          plus2[lane + 2] = (ap_uint<POSITION_BITS + 1>)incoming_short[lane].pos + 2;
        }
      }
    }
  }
}

#endif
