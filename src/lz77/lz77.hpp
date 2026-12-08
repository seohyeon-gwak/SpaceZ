#pragma once
#include "../dictionary_layout.hpp"
#include "../zstd_types.hpp"
#include <ap_int.h>
#include <hls_burst_maxi.h>
#include <hls_stream.h>

#ifndef ZSTD_HLS_PRAGMA
#define ZSTD_HLS_PRAGMA_IMPL(x) _Pragma(#x)
#define ZSTD_HLS_PRAGMA(x) ZSTD_HLS_PRAGMA_IMPL(x)
#endif

constexpr unsigned int DICT_HASH_TABLE_SIZE =
    ZSTD_HASH4_ENABLED ? (1U << CHAIN_LOG) : 0U;
constexpr unsigned int DICT_LONG_HASH_TABLE_SIZE =
    ZSTD_HASH8_ENABLED ? (1U << HASH_TABLE_LOG) : 0U;
constexpr unsigned int SRC_HASH_TABLE_SIZE =
    ZSTD_HASH4_ENABLED ? (1U << SRC_SHORT_HASH_LOG) : 0U;
constexpr unsigned int SRC_LONG_HASH_TABLE_SIZE =
    ZSTD_HASH8_ENABLED ? (1U << SRC_LONG_HASH_LOG) : 0U;


struct LiteralPack {
  DTYPE literal;
  ap_uint<1> end;
};

struct HashEntry {
  ap_uint<POSITION_BITS> pos;
  ap_uint<TAG_BITS> bytes;
  ap_uint<EPOCH_BITS> epoch;
};

struct DictHashEntry {
  ap_uint<POSITION_BITS> pos;
  ap_uint<TAG_BITS> bytes;
};

struct HashHit {
  ap_uint<POSITION_BITS> pos;
  ap_uint<TAG_BITS> cand_tag;
  ap_uint<TAG_BITS> cur_tag;
  ap_uint<EPOCH_BITS> cand_epoch;
  ap_uint<1> pre_valid;
};

struct DictHashHit {
  ap_uint<POSITION_BITS> pos;
  ap_uint<TAG_BITS> cand_tag;
  ap_uint<TAG_BITS> cur_tag;
  ap_uint<1> pre_valid;
};

template <unsigned int HASH_BITS> struct DictLookupRequest {
  ap_uint<HASH_BITS> hash;
  ap_uint<POSITION_BITS> sequence_pos;
  ap_uint<TAG_BITS> cur_tag;
  ap_uint<1> valid;
  ap_uint<1> end;
};

#if ZSTD_HASH8_ENABLED
using LongDictLookupRequest = DictLookupRequest<HASH_TABLE_LOG>;
#endif
#if ZSTD_HASH4_ENABLED
using ShortDictLookupRequest = DictLookupRequest<CHAIN_LOG>;
#endif

struct SeqDataPack {
  ap_uint<POSITION_BITS> match_start_pos;
  ap_uint<POSITION_BITS> candidate_start_pos;
  ap_uint<POSITION_BITS> anchor;
  ap_uint<WINDOW_LOG + 1> match_len;
};

struct MatchCandidate {
  ap_uint<POSITION_BITS> pos;
  ap_uint<1> valid;
};

struct FileInfo {
  ap_uint<32> dict_id;
  ap_uint<32> block_num;
  ap_uint<32> last_block_size;
  ap_uint<32> file_id;
  ap_uint<32> base_global_block_id;
  ap_uint<32> src_word_offset;
  ap_uint<8> prod_id;
};

struct SrcReadInfo {
  ap_uint<32> word_offset;
  ap_uint<32> word_count;
  ap_uint<1> end;
};

using SrcBurstToken = ap_uint<1>;

#if ZSTD_HASH4_ENABLED
static const ap_uint<32> prime4bytes = 2654435761U;
static inline ap_uint<CHAIN_LOG> ZSTD_hash4(const ap_uint<32> u) {
#pragma HLS INLINE
  return (ap_uint<32>)(u * prime4bytes) >> (32 - CHAIN_LOG);
}
#endif

#if ZSTD_HASH8_ENABLED
static const ap_uint<64> prime8bytes = 0xCF1BBCDCB7A56463ULL;
static inline ap_uint<HASH_TABLE_LOG> ZSTD_hash8(const ap_uint<64> u) {
#pragma HLS INLINE
  return (ap_uint<64>)(u * prime8bytes) >> (64 - HASH_TABLE_LOG);
}
#endif

#if ZSTD_HASH4_ENABLED
static inline ap_uint<SRC_SHORT_HASH_LOG>
source_hash4(const ap_uint<CHAIN_LOG> dictionary_hash) {
#pragma HLS INLINE
  return dictionary_hash >> (CHAIN_LOG - SRC_SHORT_HASH_LOG);
}
#endif

#if ZSTD_HASH8_ENABLED
static inline ap_uint<SRC_LONG_HASH_LOG>
source_hash8(const ap_uint<HASH_TABLE_LOG> dictionary_hash) {
#pragma HLS INLINE
  return dictionary_hash >> (HASH_TABLE_LOG - SRC_LONG_HASH_LOG);
}
#endif

typedef ap_uint<8 * DICT_HASH_TABLE_AXI_BYTES> DictHashTableWord;
constexpr unsigned int LONG_HASH_TABLE_WORDS =
    DICT_LONG_HASH_TABLE_SIZE / DICT_HASH_TABLE_ENTRIES_PER_WORD;
constexpr unsigned int HASH_TABLE_WORDS =
    DICT_HASH_TABLE_SIZE / DICT_HASH_TABLE_ENTRIES_PER_WORD;
constexpr unsigned int DICT_HASH_TABLE_PREFIX_WORDS =
    LONG_HASH_TABLE_WORDS + HASH_TABLE_WORDS;

constexpr unsigned int DICT_HASH_URAM_DEPTH_LOG = 12;
constexpr unsigned int DICT_HASH_MAX_PARTITION_FACTOR =
    DICT_HASH_TABLE_ENTRIES_PER_WORD;
constexpr unsigned int dict_hash_partition_factor(const unsigned int hash_log) {
  return hash_log <= DICT_HASH_URAM_DEPTH_LOG ? 1
         : hash_log >= DICT_HASH_URAM_DEPTH_LOG + 3
             ? DICT_HASH_MAX_PARTITION_FACTOR
             : 1U << (hash_log - DICT_HASH_URAM_DEPTH_LOG);
}
constexpr unsigned int LONG_DICT_HASH_PARTITION_FACTOR =
    dict_hash_partition_factor(HASH_TABLE_LOG);
constexpr unsigned int SHORT_DICT_HASH_PARTITION_FACTOR =
    dict_hash_partition_factor(CHAIN_LOG);

#if ZSTD_MULTI_ENGINE
#if ZSTD_ENABLE_DICTIONARY && ZSTD_LZ77_2X
constexpr unsigned int DICT_HASH_TABLE_COPIES = LZ_TOTAL_ENGINES;
#else
constexpr unsigned int DICT_HASH_TABLE_COPIES = (LZ_TOTAL_ENGINES + 1) / 2;
#endif
constexpr unsigned int DICT_HASH_LOOKUP_LANES = 2 * DICT_HASH_TABLE_COPIES;
#endif
static_assert(DICT_LONG_HASH_TABLE_SIZE % DICT_HASH_TABLE_ENTRIES_PER_WORD ==
                      0 &&
                  DICT_HASH_TABLE_SIZE % DICT_HASH_TABLE_ENTRIES_PER_WORD == 0,
              "dictionary hash tables must be AXI-aligned");
static_assert(DICT_HASH_TABLE_ENTRIES_PER_WORD == 8,
              "hash loader requires 8 AXI lanes");
static_assert(
    DICT_HASH_TABLE_ENTRIES_PER_WORD % LONG_DICT_HASH_PARTITION_FACTOR == 0 &&
        DICT_HASH_TABLE_ENTRIES_PER_WORD % SHORT_DICT_HASH_PARTITION_FACTOR ==
            0,
    "hash partition factor must divide AXI lanes");

template <unsigned int TABLE_SIZE, unsigned int PARTITION_FACTOR>
void load_precomputed_dict_hash_table(
    hls::stream<DictHashTableWord> &table_word_stream_in,
    const ap_uint<32> dict_size, DictHashEntry dict_hash_table[TABLE_SIZE]) {
#pragma HLS INLINE
  static_assert(PARTITION_FACTOR >= 1 &&
                    PARTITION_FACTOR <= DICT_HASH_TABLE_ENTRIES_PER_WORD,
                "hash partition factor outside [1, 8]");
  static_assert(DICT_HASH_TABLE_ENTRIES_PER_WORD % PARTITION_FACTOR == 0,
                "hash partition factor must divide AXI lanes");
  static_assert(TABLE_SIZE % PARTITION_FACTOR == 0,
                "partition factor must divide hash table size");

  constexpr unsigned int LOAD_STEPS_PER_WORD =
      DICT_HASH_TABLE_ENTRIES_PER_WORD / PARTITION_FACTOR;
  const ap_uint<32> load_steps =
      (dict_size != 0) ? (ap_uint<32>)(TABLE_SIZE / PARTITION_FACTOR)
                       : (ap_uint<32>)0;
  DictHashTableWord word = 0;

load_dict_hash_table:
  for (ap_uint<32> step = 0; step < load_steps; step++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = dict_hash_table inter false
    if ((step % LOAD_STEPS_PER_WORD) == 0)
      word = table_word_stream_in.read();

  load_dict_hash_entries:
    for (unsigned int j = 0; j < PARTITION_FACTOR; j++) {
#pragma HLS UNROLL
      const ap_uint<64> lane = word.range(64 * j + 63, 64 * j);
      DictHashEntry entry;
      entry.bytes = lane.range(TAG_BITS - 1, 0);
      entry.pos = lane.range(DICT_HASH_ENTRY_POS_SHIFT + POSITION_BITS - 1,
                             DICT_HASH_ENTRY_POS_SHIFT);
      dict_hash_table[step * PARTITION_FACTOR + j] = entry;
    }
    if (LOAD_STEPS_PER_WORD > 1)
      word >>= 64 * PARTITION_FACTOR;
  }
}

#if ZSTD_MULTI_ENGINE
template <unsigned int HASH_BITS>
static DictHashHit
make_dict_hash_hit(const DictLookupRequest<HASH_BITS> &request,
                   const DictHashEntry &candidate) {
#pragma HLS INLINE
  if (!request.valid)
    return DictHashHit{};

  const ap_uint<POSITION_BITS> candidate_pos = candidate.pos - 1;
  const ap_uint<1> pre_valid =
      candidate.pos != 0 &&
      (request.sequence_pos - candidate_pos) <= WINDOW_SIZE;
  return DictHashHit{candidate_pos, candidate.bytes, request.cur_tag,
                     pre_valid};
}

constexpr unsigned int DICT_LOOKUP_RESPONSE_DEPTH = 8;
struct DictLookupResponse {
  DictHashEntry candidate;
  ap_uint<POSITION_BITS> sequence_pos;
  ap_uint<TAG_BITS> cur_tag;
  ap_uint<1> valid;
  ap_uint<1> end;
};

template <int KIND, int PAIR, bool HAS_SECOND, unsigned int HASH_BITS,
          unsigned int TABLE_SIZE, unsigned int PARTITION_FACTOR>
void dictionary_lookup_pair_core(
    hls::stream<DictHashTableWord> &table_word_stream_in,
    const ap_uint<32> dict_size,
    hls::stream<DictLookupRequest<HASH_BITS>> &request0,
    hls::stream<DictLookupRequest<HASH_BITS>> &request1,
    hls::stream<ap_uint<1>> &reserved0,
    hls::stream<ap_uint<1>> &reserved1,
    hls::stream<DictLookupResponse> &response0,
    hls::stream<DictLookupResponse> &response1) {
#pragma HLS INLINE off
  static DictHashEntry dict_hash_table[TABLE_SIZE] = {};
#pragma HLS bind_storage variable = dict_hash_table type = RAM_T2P impl = URAM
#pragma HLS aggregate variable = dict_hash_table
  ZSTD_HLS_PRAGMA(HLS ARRAY_PARTITION variable = dict_hash_table cyclic factor =
                      PARTITION_FACTOR)

  load_precomputed_dict_hash_table<TABLE_SIZE, PARTITION_FACTOR>(
      table_word_stream_in, dict_size, dict_hash_table);

  bool done0 = false;
  bool done1 = !HAS_SECOND;
lookup_requests:
  while (!done0 || !done1) {
#pragma HLS PIPELINE II = 1
    const bool request0_ready = !request0.empty();
    const bool reservation0_ready = !reserved0.full();
    const bool request1_ready = HAS_SECOND && !request1.empty();
    const bool reservation1_ready = HAS_SECOND && !reserved1.full();

    if (!done0 && request0_ready && reservation0_ready) {
      reserved0.write(1);
      const DictLookupRequest<HASH_BITS> req = request0.read();
      DictLookupResponse response{};
      response.sequence_pos = req.sequence_pos;
      response.cur_tag = req.cur_tag;
      response.valid = req.valid;
      response.end = req.end;
      if (req.valid && !req.end)
        response.candidate = dict_hash_table[req.hash];
      response0.write(response);
      done0 = req.end;
    }

    if (HAS_SECOND && !done1 && request1_ready && reservation1_ready) {
      reserved1.write(1);
      const DictLookupRequest<HASH_BITS> req = request1.read();
      DictLookupResponse response{};
      response.sequence_pos = req.sequence_pos;
      response.cur_tag = req.cur_tag;
      response.valid = req.valid;
      response.end = req.end;
      if (req.valid && !req.end)
        response.candidate = dict_hash_table[req.hash];
      response1.write(response);
      done1 = req.end;
    }
  }
}

template <unsigned int HASH_BITS>
void dictionary_lookup_response(
    hls::stream<DictLookupResponse> &responses,
    hls::stream<ap_uint<1>> &reserved,
    hls::stream<DictHashHit> &hits) {
#pragma HLS INLINE off
  bool done = false;
lookup_responses:
  while (!done) {
#pragma HLS PIPELINE II = 1
    const DictLookupResponse response = responses.read();
    if (!response.end) {
      DictLookupRequest<HASH_BITS> request{};
      request.sequence_pos = response.sequence_pos;
      request.cur_tag = response.cur_tag;
      request.valid = response.valid;
      hits.write(make_dict_hash_hit(request, response.candidate));
    }
    (void)reserved.read();
    done = response.end;
  }
}

template <int KIND, int PAIR, bool HAS_SECOND, unsigned int HASH_BITS,
          unsigned int TABLE_SIZE, unsigned int PARTITION_FACTOR>
void dictionary_lookup_pair(
    hls::stream<DictHashTableWord> &table_word_stream_in,
    const ap_uint<32> dict_size,
    hls::stream<DictLookupRequest<HASH_BITS>> &request0,
    hls::stream<DictLookupRequest<HASH_BITS>> &request1,
    hls::stream<DictHashHit> &hit0, hls::stream<DictHashHit> &hit1) {
#pragma HLS INLINE
  hls::stream<ap_uint<1>> reserved0, reserved1;
  hls::stream<DictLookupResponse> response0, response1;
#pragma HLS STREAM variable = reserved0 depth = DICT_LOOKUP_RESPONSE_DEPTH
#pragma HLS STREAM variable = reserved1 depth = DICT_LOOKUP_RESPONSE_DEPTH
#pragma HLS STREAM variable = response0 depth = DICT_LOOKUP_RESPONSE_DEPTH
#pragma HLS STREAM variable = response1 depth = DICT_LOOKUP_RESPONSE_DEPTH
#pragma HLS AGGREGATE variable = response0 compact = bit
#pragma HLS AGGREGATE variable = response1 compact = bit
  dictionary_lookup_pair_core<KIND, PAIR, HAS_SECOND, HASH_BITS, TABLE_SIZE,
                              PARTITION_FACTOR>(
      table_word_stream_in, dict_size, request0, request1, reserved0, reserved1,
      response0, response1);
  dictionary_lookup_response<HASH_BITS>(response0, reserved0, hit0);
  if (HAS_SECOND)
    dictionary_lookup_response<HASH_BITS>(response1, reserved1, hit1);
}
#endif

#if ZSTD_MULTI_ENGINE

template <int NSETS, int TOTAL>
void file_dispatch(const ap_uint<32> *src_sizes, const ap_uint<32> num_files,
                   const ap_uint<32> dict_id,
                   const ap_uint<8> set_of_engine[TOTAL],
                   const ap_uint<8> local_of_engine[TOTAL],
                   hls::stream<FileInfo> to_p[TOTAL]) {
  ap_uint<32> base_global_block_id[NSETS];
#pragma HLS ARRAY_PARTITION variable = base_global_block_id complete dim = 1
init_base_gid:
  for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
    base_global_block_id[s] = 0;
  }
  ap_uint<32> src_word_offset = 0;
  ap_uint<8> engine_rr = 0;
file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const ap_uint<32> file_size = src_sizes[file_i];
    const ap_uint<32> file_block_num =
        (file_size + ZSTD_BLOCK_SIZE - 1) / ZSTD_BLOCK_SIZE;

    const ap_uint<8> engine = engine_rr;
    engine_rr = (engine_rr == (ap_uint<8>)(TOTAL - 1))
                    ? (ap_uint<8>)0
                    : (ap_uint<8>)(engine_rr + 1);
    const ap_uint<8> set = set_of_engine[engine];

    FileInfo fi;
    fi.dict_id = dict_id;
    fi.block_num = file_block_num;
    fi.last_block_size = file_size - (file_block_num - 1) * ZSTD_BLOCK_SIZE;
    fi.file_id = file_i;
    fi.base_global_block_id = base_global_block_id[set];
    fi.src_word_offset = src_word_offset;

    fi.prod_id = local_of_engine[engine];
    to_p[engine].write(fi);

    base_global_block_id[set] += file_block_num;
    src_word_offset +=
        (file_size + DICT_HASH_TABLE_AXI_BYTES - 1) / DICT_HASH_TABLE_AXI_BYTES;
  }
}

template <int SET_ID, int NL, int BURST_LEN>
static void
read_src_set_body(hls::burst_maxi<DictHashTableWord> src,
                  const ap_uint<32> src_base_word,
                  hls::stream<SrcReadInfo> info_in[NL],
                  hls::stream<SrcBurstToken> burst_token_stream[NL],
                  hls::stream<DictHashTableWord> src_word_stream[NL]) {
#pragma HLS INLINE
  static_assert(NL >= 1 && NL <= 8, "source set supports 1..8 engines");
  static_assert(BURST_LEN >= 1, "source burst length must be positive");
  static_assert((ZSTD_BLOCK_SIZE % DICT_HASH_TABLE_AXI_BYTES) == 0,
                "source blocks require 64-byte alignment");

  ap_uint<32> next_word[NL];
  ap_uint<32> words_left[NL];
  ap_uint<1> done[NL];
#pragma HLS ARRAY_PARTITION variable = next_word complete dim = 1
#pragma HLS ARRAY_PARTITION variable = words_left complete dim = 1
#pragma HLS ARRAY_PARTITION variable = done complete dim = 1

src_set_init_loop:
  for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
    next_word[lane] = 0;
    words_left[lane] = 0;
    done[lane] = 0;
  }

  ap_uint<4> finished = 0;
  ap_uint<3> rr = 0;

src_set_schedule_loop:
  while (finished != NL) {
    const ap_uint<3> selected = rr;
    rr = (rr == NL - 1) ? (ap_uint<3>)0 : (ap_uint<3>)(rr + 1);

    ap_uint<32> selected_next_word = 0;
    ap_uint<32> selected_words_left = 0;
    ap_uint<1> selected_done = 0;
  src_set_select_lane:
    for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
      if (selected == lane) {
        selected_next_word = next_word[lane];
        selected_words_left = words_left[lane];
        selected_done = done[lane];
      }
    }

    if (selected_done)
      continue;

    if (selected_words_left != 0) {
      ap_uint<1> token_reserved = 0;
    src_set_reserve_lane:
      for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
        if (selected == lane)
          token_reserved = burst_token_stream[lane].write_nb((SrcBurstToken)1);
      }
      if (!token_reserved)
        continue;

      const ap_uint<32> request_len = (selected_words_left < BURST_LEN)
                                          ? selected_words_left
                                          : (ap_uint<32>)BURST_LEN;
      src.read_request(src_base_word + selected_next_word, request_len);

    src_set_burst_loop:
      for (ap_uint<32> i = 0; i < request_len; i++) {
#pragma HLS PIPELINE II = 1
        const DictHashTableWord word = src.read();
      src_set_write_lane:
        for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
          if (selected == lane)
            (void)src_word_stream[lane].write_nb(word);
        }
      }

    src_set_commit_burst:
      for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
        if (selected == lane) {
          next_word[lane] = selected_next_word + request_len;
          words_left[lane] = selected_words_left - request_len;
        }
      }
    } else {
      SrcReadInfo fi;
      ap_uint<1> info_valid = 0;
    src_set_read_info_lane:
      for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
        if (selected == lane)
          info_valid = info_in[lane].read_nb(fi);
      }
      if (info_valid) {
        if (fi.end) {
        src_set_commit_done:
          for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
            if (selected == lane)
              done[lane] = 1;
          }
          finished++;
        } else {
        src_set_commit_info:
          for (int lane = 0; lane < NL; lane++) {
#pragma HLS UNROLL
            if (selected == lane) {
              next_word[lane] = fi.word_offset;
              words_left[lane] = fi.word_count;
            }
          }
        }
      }
    }
  }
}

template <int SET_ID, int NL, int BURST_LEN>
void read_src_set(hls::burst_maxi<DictHashTableWord> src,
                  const ap_uint<32> src_base_word,
                  hls::stream<SrcReadInfo> info_in[NL],
                  hls::stream<SrcBurstToken> burst_token_stream[NL],
                  hls::stream<DictHashTableWord> src_word_stream[NL]) {
#pragma HLS INLINE off
  read_src_set_body<SET_ID, NL, BURST_LEN>(src, src_base_word, info_in,
                                           burst_token_stream, src_word_stream);
}

#if ZSTD_ENABLE_DICTIONARY
template <int SET_ID, int NL, int BURST_LEN>
void read_dict_hash_tables_and_src_set(
    hls::burst_maxi<DictHashTableWord> dict_hash_and_src,
    const ap_uint<32> dict_size, hls::stream<SrcReadInfo> info_in[NL],
#if ZSTD_HASH8_ENABLED
    hls::stream<DictHashTableWord> (
        &long_table_word_stream)[DICT_HASH_TABLE_COPIES],
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<DictHashTableWord> (&table_word_stream)[DICT_HASH_TABLE_COPIES],
#endif
    hls::stream<SrcBurstToken> burst_token_stream[NL],
    hls::stream<DictHashTableWord> src_word_stream[NL]) {
#pragma HLS INLINE off
  if (dict_size != 0) {
#if ZSTD_HASH8_ENABLED
    dict_hash_and_src.read_request(0, LONG_HASH_TABLE_WORDS);
  read_set_long_dict_hash_table_loop:
    for (ap_uint<32> i = 0; i < LONG_HASH_TABLE_WORDS; i++) {
#pragma HLS PIPELINE II = 1
      const DictHashTableWord word = dict_hash_and_src.read();
    broadcast_set_long_dict_hash_table:
      for (unsigned int table = 0; table < DICT_HASH_TABLE_COPIES; table++) {
#pragma HLS UNROLL
        long_table_word_stream[table].write(word);
      }
    }
#endif
#if ZSTD_HASH4_ENABLED
    dict_hash_and_src.read_request(LONG_HASH_TABLE_WORDS, HASH_TABLE_WORDS);
  read_set_short_dict_hash_table_loop:
    for (ap_uint<32> i = 0; i < HASH_TABLE_WORDS; i++) {
#pragma HLS PIPELINE II = 1
      const DictHashTableWord word = dict_hash_and_src.read();
    broadcast_set_short_dict_hash_table:
      for (unsigned int table = 0; table < DICT_HASH_TABLE_COPIES; table++) {
#pragma HLS UNROLL
        table_word_stream[table].write(word);
      }
    }
#endif
  }

  read_src_set_body<SET_ID, NL, BURST_LEN>(
      dict_hash_and_src, DICT_HASH_TABLE_PREFIX_WORDS, info_in,
      burst_token_stream, src_word_stream);
}
#endif

void file_fanout(const ap_uint<32> file_count, hls::stream<FileInfo> &info_in,
                 hls::stream<SrcReadInfo> &info_read_src,
                 hls::stream<FileInfo> &info_unpack,
#if ZSTD_HASH8_ENABLED
                 hls::stream<FileInfo> &info_long_hash,
#endif
#if ZSTD_HASH4_ENABLED
                 hls::stream<FileInfo> &info_hash,
#endif
                 hls::stream<FileInfo> &info_select,
                 hls::stream<FileInfo> &info_match,
                 hls::stream<FileInfo> &info_repcode,
                 hls::stream<ap_uint<32>> &literal_block_count_stream,
                 hls::stream<ap_uint<32>> &ll_block_count_stream,
                 hls::stream<ap_uint<32>> &off_block_count_stream,
                 hls::stream<ap_uint<32>> &ml_block_count_stream,
                 hls::stream<FileInfo> &info_tagger) {
file_loop:
  for (ap_uint<32> file_i = 0; file_i < file_count; file_i++) {
    const FileInfo fi = info_in.read();

    SrcReadInfo src_info;
    src_info.word_offset = fi.src_word_offset;
    src_info.end = 0;
    if (fi.block_num == 0) {
      src_info.word_count = 0;
    } else {
      src_info.word_count =
          (fi.block_num - 1) *
              (ap_uint<32>)(ZSTD_BLOCK_SIZE / DICT_HASH_TABLE_AXI_BYTES) +
          (fi.last_block_size + DICT_HASH_TABLE_AXI_BYTES - 1) /
              DICT_HASH_TABLE_AXI_BYTES;
    }
    info_read_src.write(src_info);
    info_unpack.write(fi);
#if ZSTD_HASH8_ENABLED
    info_long_hash.write(fi);
#endif
#if ZSTD_HASH4_ENABLED
    info_hash.write(fi);
#endif
    info_select.write(fi);
    info_match.write(fi);
    info_repcode.write(fi);
    literal_block_count_stream.write(fi.block_num);
    ll_block_count_stream.write(fi.block_num);
    off_block_count_stream.write(fi.block_num);
    ml_block_count_stream.write(fi.block_num);
    info_tagger.write(fi);
  }

  SrcReadInfo end_info;
  end_info.word_offset = 0;
  end_info.word_count = 0;
  end_info.end = 1;
  info_read_src.write(end_info);
}

void block_tagger(const ap_uint<32> file_count,
                  hls::stream<FileInfo> &info_tagger,
                  hls::stream<BlockTask> &task_ready,
                  hls::stream<BlockTask> &task_raw) {
file_loop:
  for (ap_uint<32> file_i = 0; file_i < file_count; file_i++) {
    const FileInfo fi = info_tagger.read();
  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {
#pragma HLS PIPELINE II = 1
      const bool is_last = (block_i == fi.block_num - 1);
      BlockTask task;
      task.global_block_id = fi.base_global_block_id + block_i;
      task.file_id = fi.file_id;
      task.file_size = (fi.block_num - 1) * ZSTD_BLOCK_SIZE + fi.last_block_size;
      task.dict_id = fi.dict_id;
      task.local_block_id = block_i;
      task.block_size =
          is_last ? fi.last_block_size : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      task.is_last_block = is_last ? 1 : 0;
      task.prod_id = fi.prod_id;
      task_ready.write(task);
      task_raw.write(task);
    }
  }
}
#endif

void read_dictionary(const DictHashTableWord *dict_content,
                     const ap_uint<32> dict_size,
                     hls::stream<DictHashTableWord> &window_word_stream,
                     hls::stream<ap_uint<64>> &dict_huf_word_stream,
                     hls::stream<ap_uint<128>> &dict_of_fse_word_stream,
                     hls::stream<ap_uint<128>> &dict_ml_fse_word_stream,
                     hls::stream<ap_uint<128>> &dict_ll_fse_word_stream,
                     hls::stream<ap_uint<64>> &dict_fse_state_word_stream) {
  static_assert(DICT_LAYOUT_ALIGNMENT == DICT_DSIZE &&
                    DICT_HASH_TABLE_LANE_BYTES == DICT_DSIZE,
                "FSE lane width mismatch");
  static_assert(DICT_HUF_BLOCK_WORDS == DICT_HUF_TABLE_WORDS &&
                    DICT_OF_FSE_BLOCK_WORDS ==
                        (DICT_OF_FSE_BLOCK_BYTES - DICT_FSE_METADATA_BYTES) /
                            DICT_DSIZE &&
                    DICT_ML_FSE_BLOCK_WORDS ==
                        (DICT_ML_FSE_BLOCK_BYTES - DICT_FSE_METADATA_BYTES) /
                            DICT_DSIZE &&
                    DICT_LL_FSE_BLOCK_WORDS ==
                        (DICT_LL_FSE_BLOCK_BYTES - DICT_FSE_METADATA_BYTES) /
                            DICT_DSIZE &&
                    DICT_FSE_STATE_WORDS ==
                        DICT_FSE_STATE_TABLE_BYTES / DICT_DSIZE,
                "dictionary unpacker word count mismatch");
  static_assert((DICT_CONTENT_CAPACITY % DICT_AXI_WORD_BYTES) == 0,
                "dictionary content must be AXI-aligned");
  constexpr unsigned int content_capacity_words =
      DICT_CONTENT_CAPACITY / DICT_AXI_WORD_BYTES;

  const ap_uint<32> content_words =
      (dict_size + DICT_AXI_WORD_BYTES - 1) / DICT_AXI_WORD_BYTES;
read_dict_window_loop:
  for (ap_uint<32> i = 0; i < content_words; i++) {
#pragma HLS PIPELINE II = 1
    window_word_stream.write(dict_content[i]);
  }

read_dictionary_huf_suffix_loop:
  for (ap_uint<32> word_i = DICT_HUF_TABLE_WORD_OFFSET;
       word_i < DICT_OF_FSE_WORD_OFFSET; word_i++) {
#pragma HLS PIPELINE II = 1
    const DictHashTableWord axi_word =
        dict_content[content_capacity_words + word_i];

    dict_huf_word_stream.write(axi_word.range(63, 0));
  }

read_dictionary_fse_suffix_loop:
  for (ap_uint<32> word_i = DICT_OF_FSE_WORD_OFFSET;
       word_i < DICT_ENTROPY_TABLE_WORDS; word_i++) {
#pragma HLS PIPELINE II = 1
    const DictHashTableWord axi_word =
        dict_content[content_capacity_words + word_i];
    if (word_i < DICT_ML_FSE_WORD_OFFSET)
      dict_of_fse_word_stream.write(axi_word.range(127, 0));
    else if (word_i < DICT_LL_FSE_WORD_OFFSET)
      dict_ml_fse_word_stream.write(axi_word.range(127, 0));
    else if (word_i < DICT_FSE_STATE_WORD_OFFSET)
      dict_ll_fse_word_stream.write(axi_word.range(127, 0));
    else
      dict_fse_state_word_stream.write(axi_word.range(63, 0));
  }
}

#if ZSTD_MULTI_ENGINE && ZSTD_ENABLE_DICTIONARY
template <int TOTAL>
void dict_window_fanout(
    const ap_uint<32> dict_size,
    hls::stream<DictHashTableWord> &window_word_stream_in,
    hls::stream<DictHashTableWord> (&window_word_stream_out)[TOTAL]) {
  const ap_uint<32> content_words =
      (dict_size + DICT_AXI_WORD_BYTES - 1) / DICT_AXI_WORD_BYTES;
dict_window_fanout_loop:
  for (ap_uint<32> i = 0; i < content_words; i++) {
#pragma HLS PIPELINE II = 1
    const DictHashTableWord w = window_word_stream_in.read();
  dict_window_fanout_rep:
    for (int p = 0; p < TOTAL; p++) {
#pragma HLS UNROLL
      window_word_stream_out[p].write(w);
    }
  }
}

template <int NSETS>
void dict_entropy_fanout(hls::stream<ap_uint<64>> &huf_in,
                         hls::stream<ap_uint<128>> &of_fse_in,
                         hls::stream<ap_uint<128>> &ml_fse_in,
                         hls::stream<ap_uint<128>> &ll_fse_in,
                         hls::stream<ap_uint<64>> &fse_state_in,
                         hls::stream<ap_uint<64>> (&huf_out)[NSETS],
                         hls::stream<ap_uint<128>> (&of_fse_out)[NSETS],
                         hls::stream<ap_uint<128>> (&ml_fse_out)[NSETS],
                         hls::stream<ap_uint<128>> (&ll_fse_out)[NSETS],
                         hls::stream<ap_uint<64>> (&fse_state_out)[NSETS]) {
dict_huf_fanout_loop:
  for (ap_uint<32> i = DICT_HUF_TABLE_WORD_OFFSET; i < DICT_OF_FSE_WORD_OFFSET;
       i++) {
#pragma HLS PIPELINE II = 1
    const ap_uint<64> w = huf_in.read();
    for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
      huf_out[s].write(w);
    }
  }

dict_fse_fanout_loop:
  for (ap_uint<32> i = DICT_OF_FSE_WORD_OFFSET; i < DICT_ENTROPY_TABLE_WORDS;
       i++) {
#pragma HLS PIPELINE II = 1
    if (i < DICT_ML_FSE_WORD_OFFSET) {
      const ap_uint<128> w = of_fse_in.read();
      for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
        of_fse_out[s].write(w);
      }
    } else if (i < DICT_LL_FSE_WORD_OFFSET) {
      const ap_uint<128> w = ml_fse_in.read();
      for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
        ml_fse_out[s].write(w);
      }
    } else if (i < DICT_FSE_STATE_WORD_OFFSET) {
      const ap_uint<128> w = ll_fse_in.read();
      for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
        ll_fse_out[s].write(w);
      }
    } else {
      const ap_uint<64> w = fse_state_in.read();
      for (int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
        fse_state_out[s].write(w);
      }
    }
  }
}
#endif

template <int BURST_LEN>
void unpack_src_reserved(const ap_uint<32> num_files,
                         hls::stream<FileInfo> &info_in,
                         hls::stream<DictHashTableWord> &src_word_stream,
                         hls::stream<SrcBurstToken> &burst_token_stream,
#if ZSTD_HASH8_ENABLED
                         hls::stream<DTYPE> &long_hash_byte_stream,
#endif
#if ZSTD_HASH4_ENABLED
                         hls::stream<DTYPE> &hash_byte_stream,
#endif
                         hls::stream<DTYPE> &match_byte_stream) {
  static_assert(BURST_LEN >= 1, "source burst length must be positive");

reserved_file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();
    ap_uint<32> burst_word_count = 0;

  reserved_block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {
      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      DictHashTableWord src_shift_reg = 0;
    reserved_unpack_and_write_loop:
      for (ap_uint<32> i = 0; i < block_size; i++) {
#pragma HLS PIPELINE II = 1
        if ((i % DICT_HASH_TABLE_AXI_BYTES) == 0) {
          src_shift_reg = src_word_stream.read();

          const ap_uint<1> last_word_of_file =
              block_i == fi.block_num - 1 &&
              i + DICT_HASH_TABLE_AXI_BYTES >= block_size;
          const ap_uint<1> last_word_of_burst =
              burst_word_count == BURST_LEN - 1 || last_word_of_file;

          if (last_word_of_burst) {
            (void)burst_token_stream.read();
            burst_word_count = 0;
          } else {
            burst_word_count++;
          }
        }

        const DTYPE byte = src_shift_reg.range(7, 0);
        src_shift_reg >>= 8;
#if ZSTD_HASH8_ENABLED
        long_hash_byte_stream.write(byte);
#endif
#if ZSTD_HASH4_ENABLED
        hash_byte_stream.write(byte);
#endif
        match_byte_stream.write(byte);
      }
    }
  }
}

constexpr int LONG_HASH_BYTE = 8;
#if ZSTD_HASH8_ENABLED
template <int INST = 0>
void long_hash_lookup(hls::stream<DTYPE> &byte_stream_in,
                      const ap_uint<32> num_files,
                      hls::stream<FileInfo> &info_in,
                      hls::stream<HashHit> &pos_stream_out) {
  const ap_uint<POSITION_BITS> INVALID_POS = (ap_uint<POSITION_BITS>)-1;

  static HashEntry hash_table[SRC_LONG_HASH_TABLE_SIZE] = {};
#pragma HLS bind_storage variable = hash_table type = RAM_S2P impl = URAM
#pragma HLS aggregate variable = hash_table


  static ap_uint<EPOCH_BITS> current_epoch = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    if (current_epoch == EPOCH_MAX) {
    reset_hash_table:
      for (int i = 0; i < SRC_LONG_HASH_TABLE_SIZE; i++) {
#pragma HLS PIPELINE II = 1
        hash_table[i] = HashEntry{INVALID_POS, 0, 0};
      }
      current_epoch = 1;
    } else {
      current_epoch = current_epoch + 1;
    }
    ap_uint<64> hash_shift_reg = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)block_i *
          (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;

      ap_uint<SRC_LONG_HASH_LOG> prev_hash = 0;
      HashEntry prev_entry = HashEntry{INVALID_POS, 0, 0};

    hash_lookup_loop:
      for (ap_uint<32> pos = 0; pos < block_size + LONG_HASH_BYTE - 1; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = hash_table inter false
        if (pos < block_size) {
          DTYPE cur_byte = byte_stream_in.read();
          hash_shift_reg = (hash_shift_reg >> 8);
          hash_shift_reg.range(63, 56) = cur_byte;
          ap_uint<64> current_8b = hash_shift_reg;
          ap_uint<64> current_4b = hash_shift_reg.range(31, 0);

          ap_uint<POSITION_BITS> current_file_pos =
              block_base + (ap_uint<POSITION_BITS>)pos;

          if (current_file_pos >= LONG_HASH_BYTE - 1) {
            ap_uint<POSITION_BITS> sequence_pos =
                current_file_pos - (LONG_HASH_BYTE - 1);

            const ap_uint<SRC_LONG_HASH_LOG> hash =
                source_hash8(ZSTD_hash8(current_8b));

            HashEntry candidate =
                (hash == prev_hash) ? prev_entry : hash_table[hash];
            prev_hash = hash;
            prev_entry = HashEntry{sequence_pos, current_4b, current_epoch};
            hash_table[hash] =
                HashEntry{sequence_pos, current_4b, current_epoch};

            ap_uint<1> pre_valid =
                candidate.pos != INVALID_POS &&
                (sequence_pos - candidate.pos) <= WINDOW_SIZE;

            if (pos >= LONG_HASH_BYTE - 1) {
              HashHit hit;
              hit.pos = candidate.pos;
              hit.cand_tag = candidate.bytes;
              hit.cur_tag = current_4b;
              hit.cand_epoch = candidate.epoch;
              hit.pre_valid = pre_valid;
              pos_stream_out.write(hit);
            }
          }
        } else if (pos >= LONG_HASH_BYTE - 1) {
          HashHit hit;
          hit.pos = INVALID_POS;
          hit.cand_tag = 0;
          hit.cur_tag = 0;
          hit.cand_epoch = 0;
          hit.pre_valid = 0;
          pos_stream_out.write(hit);
        }
      }
    }
  }
}

template <int INST = 0>
void long_hash_lookup_dict(
#if !ZSTD_MULTI_ENGINE
    hls::stream<DictHashTableWord> &table_word_stream_in,
#else
    hls::stream<LongDictLookupRequest> &dict_request_out,
#endif
    hls::stream<DTYPE> &byte_stream_in, const ap_uint<32> dict_size,
    const ap_uint<32> num_files, hls::stream<FileInfo> &info_in,
    hls::stream<HashHit> &pos_stream_out
#if !ZSTD_MULTI_ENGINE
    ,
    hls::stream<DictHashHit> &dict_pos_stream_out
#endif
) {
  const ap_uint<POSITION_BITS> INVALID_POS = (ap_uint<POSITION_BITS>)-1;

  static HashEntry hash_table[SRC_LONG_HASH_TABLE_SIZE] = {};
#if !ZSTD_MULTI_ENGINE
  static DictHashEntry dict_hash_table[DICT_LONG_HASH_TABLE_SIZE] = {};
#endif
#pragma HLS bind_storage variable = hash_table type = RAM_S2P impl = URAM
#if !ZSTD_MULTI_ENGINE
#pragma HLS bind_storage variable = dict_hash_table type = RAM_T2P impl = URAM
#endif
#pragma HLS aggregate variable = hash_table
#if !ZSTD_MULTI_ENGINE
#pragma HLS aggregate variable = dict_hash_table
  ZSTD_HLS_PRAGMA(HLS ARRAY_PARTITION variable = dict_hash_table cyclic factor =
                      LONG_DICT_HASH_PARTITION_FACTOR)
#endif


  static ap_uint<32> stored_dict_size = 0;
  if (dict_size != 0)
    stored_dict_size = dict_size;

#if !ZSTD_MULTI_ENGINE
  load_precomputed_dict_hash_table<DICT_LONG_HASH_TABLE_SIZE,
                                   LONG_DICT_HASH_PARTITION_FACTOR>(
      table_word_stream_in, dict_size, dict_hash_table);
#endif


  static ap_uint<EPOCH_BITS> current_epoch = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    if (current_epoch == EPOCH_MAX) {
    reset_hash_table:
      for (int i = 0; i < SRC_LONG_HASH_TABLE_SIZE; i++) {
#pragma HLS PIPELINE II = 1
        hash_table[i] = HashEntry{INVALID_POS, 0, 0};
      }
      current_epoch = 1;
    } else {
      current_epoch = current_epoch + 1;
    }
    ap_uint<64> hash_shift_reg = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)block_i *
          (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;

      ap_uint<SRC_LONG_HASH_LOG> prev_hash = 0;
      HashEntry prev_entry = HashEntry{INVALID_POS, 0, 0};
      ap_uint<1> prev_hash_valid = 0;

    hash_lookup_loop:
      for (ap_uint<32> pos = 0; pos < block_size + LONG_HASH_BYTE - 1; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = hash_table inter false
        if (pos < block_size) {
          const DTYPE cur_byte = byte_stream_in.read();
          hash_shift_reg = (hash_shift_reg >> 8);
          hash_shift_reg.range(63, 56) = cur_byte;
          const ap_uint<64> current_8b = hash_shift_reg;
          const ap_uint<TAG_BITS> current_4b = hash_shift_reg.range(31, 0);

          const ap_uint<POSITION_BITS> source_file_pos =
              block_base + (ap_uint<POSITION_BITS>)pos;

          if (source_file_pos >= LONG_HASH_BYTE - 1) {
            const ap_uint<POSITION_BITS> sequence_pos =
                (ap_uint<POSITION_BITS>)stored_dict_size + source_file_pos -
                (LONG_HASH_BYTE - 1);

            const ap_uint<HASH_TABLE_LOG> dict_hash = ZSTD_hash8(current_8b);
            const ap_uint<SRC_LONG_HASH_LOG> src_hash = source_hash8(dict_hash);

#if !ZSTD_MULTI_ENGINE
            const DictHashEntry dict_candidate = dict_hash_table[dict_hash];
#endif
            const HashEntry candidate =
                (prev_hash_valid && src_hash == prev_hash)
                    ? prev_entry
                    : hash_table[src_hash];
            prev_hash = src_hash;
            prev_entry = HashEntry{sequence_pos, current_4b, current_epoch};
            prev_hash_valid = 1;
            hash_table[src_hash] =
                HashEntry{sequence_pos, current_4b, current_epoch};

            const ap_uint<1> source_pre_valid =
                candidate.pos != INVALID_POS &&
                (sequence_pos - candidate.pos) <= WINDOW_SIZE;
#if !ZSTD_MULTI_ENGINE
            const ap_uint<POSITION_BITS> dict_candidate_pos =
                dict_candidate.pos - 1;
            const ap_uint<1> dict_pre_valid =
                dict_candidate.pos != 0 &&
                (sequence_pos - dict_candidate_pos) <= WINDOW_SIZE;
#endif

            if (pos >= LONG_HASH_BYTE - 1) {
              const HashHit source_hit{candidate.pos, candidate.bytes,
                                       current_4b, candidate.epoch,
                                       source_pre_valid};
#if !ZSTD_MULTI_ENGINE
              const DictHashHit dict_hit{dict_candidate_pos,
                                         dict_candidate.bytes, current_4b,
                                         dict_pre_valid};
              pos_stream_out.write(source_hit);
              dict_pos_stream_out.write(dict_hit);
#else
              const LongDictLookupRequest dict_request{dict_hash, sequence_pos,
                                                       current_4b, 1, 0};
              pos_stream_out.write(source_hit);
              dict_request_out.write(dict_request);
#endif
            }
          }
        } else if (pos >= LONG_HASH_BYTE - 1) {
          const HashHit source_hit{};
#if !ZSTD_MULTI_ENGINE
          const DictHashHit dict_hit{};
          pos_stream_out.write(source_hit);
          dict_pos_stream_out.write(dict_hit);
#else
          const LongDictLookupRequest dict_request{};
          pos_stream_out.write(source_hit);
          dict_request_out.write(dict_request);
#endif
        }
      }
    }
  }
#if ZSTD_MULTI_ENGINE
  LongDictLookupRequest end_request{};
  end_request.end = 1;
  dict_request_out.write(end_request);
#endif
}
#endif

#if ZSTD_HASH4_ENABLED
template <int INST = 0>
void hash_lookup(hls::stream<DTYPE> &byte_stream_in,
                 const ap_uint<32> num_files, hls::stream<FileInfo> &info_in,
                 hls::stream<HashHit> &pos_stream_out) {
  const ap_uint<POSITION_BITS> INVALID_POS = (ap_uint<POSITION_BITS>)-1;

  static HashEntry hash_table[SRC_HASH_TABLE_SIZE] = {};
#pragma HLS bind_storage variable = hash_table type = RAM_S2P impl = URAM
#pragma HLS aggregate variable = hash_table


  static ap_uint<EPOCH_BITS> current_epoch = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    if (current_epoch == EPOCH_MAX) {
    reset_hash_table:
      for (int i = 0; i < SRC_HASH_TABLE_SIZE; i++) {
#pragma HLS PIPELINE II = 1
        hash_table[i] = HashEntry{INVALID_POS, 0, 0};
      }
      current_epoch = 1;
    } else {
      current_epoch = current_epoch + 1;
    }
    ap_uint<32> hash_shift_reg = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)block_i *
          (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;

      ap_uint<SRC_SHORT_HASH_LOG> prev_hash = 0;
      HashEntry prev_entry = HashEntry{INVALID_POS, 0, 0};

    hash_lookup_loop:
      for (ap_uint<32> pos = 0; pos < block_size + MIN_MATCH_BYTE - 1; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = hash_table inter false
        if (pos < block_size) {
          DTYPE cur_byte = byte_stream_in.read();
          hash_shift_reg = (hash_shift_reg >> 8);
          hash_shift_reg.range(31, 24) = cur_byte;
          ap_uint<32> current_4b = hash_shift_reg;

          ap_uint<POSITION_BITS> current_file_pos =
              block_base + (ap_uint<POSITION_BITS>)pos;

          if (current_file_pos >= MIN_MATCH_BYTE - 1) {
            ap_uint<POSITION_BITS> sequence_pos =
                current_file_pos - (MIN_MATCH_BYTE - 1);

            const ap_uint<SRC_SHORT_HASH_LOG> hash =
                source_hash4(ZSTD_hash4(current_4b));

            HashEntry candidate =
                (hash == prev_hash) ? prev_entry : hash_table[hash];
            prev_hash = hash;
            prev_entry = HashEntry{sequence_pos, current_4b, current_epoch};
            hash_table[hash] =
                HashEntry{sequence_pos, current_4b, current_epoch};

            ap_uint<1> pre_valid =
                candidate.pos != INVALID_POS &&
                (sequence_pos - candidate.pos) <= WINDOW_SIZE;

            if (pos >= MIN_MATCH_BYTE - 1) {
              HashHit hit;
              hit.pos = candidate.pos;
              hit.cand_tag = candidate.bytes;
              hit.cur_tag = current_4b;
              hit.cand_epoch = candidate.epoch;
              hit.pre_valid = pre_valid;
              pos_stream_out.write(hit);
            }
          }
        } else if (pos >= MIN_MATCH_BYTE - 1) {
          HashHit hit;
          hit.pos = INVALID_POS;
          hit.cand_tag = 0;
          hit.cur_tag = 0;
          hit.cand_epoch = 0;
          hit.pre_valid = 0;
          pos_stream_out.write(hit);
        }
      }
    }
  }
}

template <int INST = 0>
void hash_lookup_dict(
#if !ZSTD_MULTI_ENGINE
    hls::stream<DictHashTableWord> &table_word_stream_in,
#else
    hls::stream<ShortDictLookupRequest> &dict_request_out,
#endif
    hls::stream<DTYPE> &byte_stream_in, const ap_uint<32> dict_size,
    const ap_uint<32> num_files, hls::stream<FileInfo> &info_in,
    hls::stream<HashHit> &pos_stream_out
#if !ZSTD_MULTI_ENGINE
    ,
    hls::stream<DictHashHit> &dict_pos_stream_out
#endif
) {
  const ap_uint<POSITION_BITS> INVALID_POS = (ap_uint<POSITION_BITS>)-1;

  static HashEntry hash_table[SRC_HASH_TABLE_SIZE] = {};
#if !ZSTD_MULTI_ENGINE
  static DictHashEntry dict_hash_table[DICT_HASH_TABLE_SIZE] = {};
#endif
#pragma HLS bind_storage variable = hash_table type = RAM_S2P impl = URAM
#if !ZSTD_MULTI_ENGINE
#pragma HLS bind_storage variable = dict_hash_table type = RAM_T2P impl = URAM
#endif
#pragma HLS aggregate variable = hash_table
#if !ZSTD_MULTI_ENGINE
#pragma HLS aggregate variable = dict_hash_table
  ZSTD_HLS_PRAGMA(HLS ARRAY_PARTITION variable = dict_hash_table cyclic factor =
                      SHORT_DICT_HASH_PARTITION_FACTOR)
#endif


  static ap_uint<32> stored_dict_size = 0;
  if (dict_size != 0)
    stored_dict_size = dict_size;

#if !ZSTD_MULTI_ENGINE
  load_precomputed_dict_hash_table<DICT_HASH_TABLE_SIZE,
                                   SHORT_DICT_HASH_PARTITION_FACTOR>(
      table_word_stream_in, dict_size, dict_hash_table);
#endif


  static ap_uint<EPOCH_BITS> current_epoch = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    if (current_epoch == EPOCH_MAX) {
    reset_hash_table:
      for (int i = 0; i < SRC_HASH_TABLE_SIZE; i++) {
#pragma HLS PIPELINE II = 1
        hash_table[i] = HashEntry{INVALID_POS, 0, 0};
      }
      current_epoch = 1;
    } else {
      current_epoch = current_epoch + 1;
    }

    ap_uint<32> hash_shift_reg = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {
      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)block_i *
          (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;

      ap_uint<SRC_SHORT_HASH_LOG> prev_hash = 0;
      HashEntry prev_entry = HashEntry{INVALID_POS, 0, 0};
      ap_uint<1> prev_hash_valid = 0;

    hash_lookup_loop:
      for (ap_uint<32> pos = 0; pos < block_size + MIN_MATCH_BYTE - 1; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = hash_table inter false
        if (pos < block_size) {
          const DTYPE cur_byte = byte_stream_in.read();
          hash_shift_reg = hash_shift_reg >> 8;
          hash_shift_reg.range(31, 24) = cur_byte;
          const ap_uint<TAG_BITS> current_4b = hash_shift_reg;
          const ap_uint<POSITION_BITS> source_file_pos =
              block_base + (ap_uint<POSITION_BITS>)pos;

          if (source_file_pos >= MIN_MATCH_BYTE - 1) {
            const ap_uint<POSITION_BITS> sequence_pos =
                (ap_uint<POSITION_BITS>)stored_dict_size + source_file_pos -
                (MIN_MATCH_BYTE - 1);
            const ap_uint<CHAIN_LOG> dict_hash = ZSTD_hash4(current_4b);
            const ap_uint<SRC_SHORT_HASH_LOG> src_hash =
                source_hash4(dict_hash);
#if !ZSTD_MULTI_ENGINE
            const DictHashEntry dict_candidate = dict_hash_table[dict_hash];
#endif
            const HashEntry candidate =
                (prev_hash_valid && src_hash == prev_hash)
                    ? prev_entry
                    : hash_table[src_hash];

            prev_hash = src_hash;
            prev_entry = HashEntry{sequence_pos, current_4b, current_epoch};
            prev_hash_valid = 1;
            hash_table[src_hash] =
                HashEntry{sequence_pos, current_4b, current_epoch};

            const ap_uint<1> source_pre_valid =
                candidate.pos != INVALID_POS &&
                (sequence_pos - candidate.pos) <= WINDOW_SIZE;
#if !ZSTD_MULTI_ENGINE
            const ap_uint<POSITION_BITS> dict_candidate_pos =
                dict_candidate.pos - 1;
            const ap_uint<1> dict_pre_valid =
                dict_candidate.pos != 0 &&
                (sequence_pos - dict_candidate_pos) <= WINDOW_SIZE;
#endif

            if (pos >= MIN_MATCH_BYTE - 1) {
              const HashHit source_hit{candidate.pos, candidate.bytes,
                                       current_4b, candidate.epoch,
                                       source_pre_valid};
#if !ZSTD_MULTI_ENGINE
              const DictHashHit dict_hit{dict_candidate_pos,
                                         dict_candidate.bytes, current_4b,
                                         dict_pre_valid};
              pos_stream_out.write(source_hit);
              dict_pos_stream_out.write(dict_hit);
#else
              const ShortDictLookupRequest dict_request{dict_hash, sequence_pos,
                                                        current_4b, 1, 0};
              pos_stream_out.write(source_hit);
              dict_request_out.write(dict_request);
#endif
            }
          }
        } else if (pos >= MIN_MATCH_BYTE - 1) {
          const HashHit source_hit{};
#if !ZSTD_MULTI_ENGINE
          const DictHashHit dict_hit{};
          pos_stream_out.write(source_hit);
          dict_pos_stream_out.write(dict_hit);
#else
          const ShortDictLookupRequest dict_request{};
          pos_stream_out.write(source_hit);
          dict_request_out.write(dict_request);
#endif
        }
      }
    }
  }
#if ZSTD_MULTI_ENGINE
  ShortDictLookupRequest end_request{};
  end_request.end = 1;
  dict_request_out.write(end_request);
#endif
}
#endif

template <int INST = 0>
void select_match_candidate(const ap_uint<32> num_files,
                            hls::stream<FileInfo> &info_in,
#if ZSTD_HASH8_ENABLED
                            hls::stream<HashHit> &long_pos_stream_in,
#if ZSTD_ENABLE_DICTIONARY
                            hls::stream<DictHashHit> &long_dict_pos_stream_in,
#endif
#endif
#if ZSTD_HASH4_ENABLED
                            hls::stream<HashHit> &pos_stream_in,
#if ZSTD_ENABLE_DICTIONARY
                            hls::stream<DictHashHit> &dict_pos_stream_in,
#endif
#endif
                            hls::stream<MatchCandidate> &candidate_stream_out) {
  static ap_uint<EPOCH_BITS> current_epoch = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    if (current_epoch == EPOCH_MAX) {
      current_epoch = 1;
    } else {
      current_epoch = current_epoch + 1;
    }

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {
      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
      MatchCandidate recent_long[3] = {};
      MatchCandidate recent_short[3] = {};
      ap_uint<POSITION_BITS + 1> short_plus1[3] = {};
      ap_uint<POSITION_BITS + 1> short_plus2[3] = {};
#pragma HLS ARRAY_PARTITION variable = recent_long complete
#pragma HLS ARRAY_PARTITION variable = recent_short complete
#pragma HLS ARRAY_PARTITION variable = short_plus1 complete
#pragma HLS ARRAY_PARTITION variable = short_plus2 complete
      const ap_uint<32> iterations = block_size + 3;
#else
      const ap_uint<32> iterations = block_size;
#endif
    select_match_candidate_loop:
      for (ap_uint<32> pos = 0; pos < iterations; pos++) {
#pragma HLS PIPELINE II = 1
        MatchCandidate selected_long{};
        MatchCandidate selected_short{};
        if (pos < block_size) {
#if ZSTD_HASH8_ENABLED
          HashHit cand8 = long_pos_stream_in.read();
#if ZSTD_ENABLE_DICTIONARY
          DictHashHit dict_cand8 = long_dict_pos_stream_in.read();
#endif
#endif
#if ZSTD_HASH4_ENABLED
          HashHit cand4 = pos_stream_in.read();
#if ZSTD_ENABLE_DICTIONARY
          DictHashHit dict_cand4 = dict_pos_stream_in.read();
#endif
#endif

#if ZSTD_HASH8_ENABLED
          ap_uint<1> long_valid = cand8.pre_valid &&
                                  (cand8.cand_tag == cand8.cur_tag) &&
                                  cand8.cand_epoch == current_epoch;
#if ZSTD_ENABLE_DICTIONARY
          ap_uint<1> long_dict_valid =
              dict_cand8.pre_valid && (dict_cand8.cand_tag == dict_cand8.cur_tag);
#endif
#endif
#if ZSTD_HASH4_ENABLED
          ap_uint<1> short_valid = cand4.pre_valid &&
                                   (cand4.cand_tag == cand4.cur_tag) &&
                                   cand4.cand_epoch == current_epoch;
#if ZSTD_ENABLE_DICTIONARY
          ap_uint<1> short_dict_valid =
              dict_cand4.pre_valid && (dict_cand4.cand_tag == dict_cand4.cur_tag);
#endif
#endif

#if ZSTD_HASH8_ENABLED
          if (long_valid) {
            selected_long.pos = cand8.pos;
            selected_long.valid = 1;
          }
#if ZSTD_ENABLE_DICTIONARY
          else if (long_dict_valid) {
            selected_long.pos = dict_cand8.pos;
            selected_long.valid = 1;
          }
#endif
#endif
#if ZSTD_HASH4_ENABLED
          if (short_valid) {
            selected_short.pos = cand4.pos;
            selected_short.valid = 1;
          }
#if ZSTD_ENABLE_DICTIONARY
          if (!selected_short.valid && short_dict_valid) {
            selected_short.pos = dict_cand4.pos;
            selected_short.valid = 1;
          }
#endif
#endif
        }
#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
        const bool future1 = recent_long[1].valid;
        const bool future2 = recent_long[2].valid;
        const bool aligned1 =
            (ap_uint<POSITION_BITS + 1>)recent_long[1].pos == short_plus1[0];
        const bool aligned2 =
            (ap_uint<POSITION_BITS + 1>)recent_long[2].pos == short_plus2[0];
        const bool suppress_short = future1 ? !aligned1 : (future2 && !aligned2);
        MatchCandidate result = recent_long[0].valid
                                    ? recent_long[0] : recent_short[0];
        if (!recent_long[0].valid && suppress_short)
          result.valid = 0;
        if (pos >= 3)
          candidate_stream_out.write(result);

        for (int j = 0; j < 2; ++j) {
#pragma HLS UNROLL
          recent_long[j] = recent_long[j + 1];
          recent_short[j] = recent_short[j + 1];
          short_plus1[j] = short_plus1[j + 1];
          short_plus2[j] = short_plus2[j + 1];
        }
        recent_long[2] = selected_long;
        recent_short[2] = selected_short;
        short_plus1[2] = (ap_uint<POSITION_BITS + 1>)selected_short.pos + 1;
        short_plus2[2] = (ap_uint<POSITION_BITS + 1>)selected_short.pos + 2;
#else
        candidate_stream_out.write(selected_long.valid ? selected_long : selected_short);
#endif
      }
    }
  }
}

template <typename SymbolT> struct SeqValPack {
  SymbolT value;
  ap_uint<1> end;
};

void repcode_transform_sequence_stream(
    const ap_uint<32> num_files, const off_type initial_rep1,
    const off_type initial_rep2, const off_type initial_rep3,
    hls::stream<FileInfo> &info_in,
    hls::stream<SeqDataPack> &sequence_stream_in,
    hls::stream<SeqValPack<lit_type>> &ll_sequence_stream,
    hls::stream<SeqValPack<off_type>> &off_sequence_stream,
    hls::stream<SeqValPack<ml_type>> &ml_sequence_stream,
    hls::stream<SeqPack> &reverse_sequence_stream) {

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      off_type rep1 = initial_rep1;
      off_type rep2 = initial_rep2;
      off_type rep3 = initial_rep3;
      off_type rep1_minus_1 = initial_rep1 - 1;
      ap_uint<1> rep1_valid = (block_i == 0);
      ap_uint<1> rep2_valid = (block_i == 0);
      ap_uint<1> rep3_valid = (block_i == 0);

    sequence_loop:
      while (1) {
#pragma HLS PIPELINE II = 1

        SeqDataPack sequence_data = sequence_stream_in.read();
        ap_uint<WINDOW_LOG + 1> offset_data =
            sequence_data.match_start_pos - sequence_data.candidate_start_pos;
        SeqPack sequence;
        sequence.lit_length =
            sequence_data.match_start_pos - sequence_data.anchor;
        sequence.ml_base = sequence_data.match_len - MIN_MATCH;
        sequence.off_base = OFFSET_TO_OFFBASE(offset_data);

        if (sequence_data.match_len == 0) {
          SeqPack sequence;
          sequence.lit_length = (lit_type)-1;
          sequence.ml_base = (ml_type)-1;
          sequence.off_base = (off_type)-1;
          ll_sequence_stream.write(SeqValPack<lit_type>{0, 1});
          off_sequence_stream.write(SeqValPack<off_type>{0, 1});
          ml_sequence_stream.write(SeqValPack<ml_type>{0, 1});
          reverse_sequence_stream.write(sequence);
          break;
        }

        off_type raw_off_base = sequence.off_base;
        off_type offset = raw_off_base - ZSTD_REP_NUM;

        ap_uint<1> lit_length_is_zero = (sequence.lit_length == 0);

        ap_uint<1> hit_zero_rep2 =
            lit_length_is_zero && rep2_valid && (offset == rep2);

        ap_uint<1> hit_zero_rep3 =
            lit_length_is_zero && rep3_valid && (offset == rep3);

        ap_uint<1> hit_zero_rep1_minus_1 = lit_length_is_zero && rep1_valid &&
                                           (rep1 > 1) &&
                                           (offset == rep1_minus_1);

        ap_uint<1> hit_nonzero_rep1 =
            !lit_length_is_zero && rep1_valid && (offset == rep1);

        ap_uint<1> hit_nonzero_rep2 =
            !lit_length_is_zero && rep2_valid && (offset == rep2);

        ap_uint<1> hit_nonzero_rep3 =
            !lit_length_is_zero && rep3_valid && (offset == rep3);

        off_type next_rep1 = offset;
        off_type next_rep2 = rep1;
        off_type next_rep3 = rep2;
        off_type next_rep1_minus_1 = offset - 1;

        ap_uint<1> next_rep1_valid = true;
        ap_uint<1> next_rep2_valid = rep1_valid;
        ap_uint<1> next_rep3_valid = rep2_valid;

        off_type encoded_off_base = raw_off_base;

        if (hit_zero_rep2) {
          encoded_off_base = REPCODE1_TO_OFFBASE;

          next_rep1 = rep2;
          next_rep2 = rep1;
          next_rep3 = rep3;
          next_rep1_minus_1 = rep2 - 1;

          next_rep1_valid = rep2_valid;
          next_rep2_valid = rep1_valid;
          next_rep3_valid = rep3_valid;

        } else if (hit_zero_rep3) {
          encoded_off_base = REPCODE2_TO_OFFBASE;

          next_rep1 = rep3;
          next_rep2 = rep1;
          next_rep3 = rep2;
          next_rep1_minus_1 = rep3 - 1;

          next_rep1_valid = rep3_valid;
          next_rep2_valid = rep1_valid;
          next_rep3_valid = rep2_valid;

        } else if (hit_zero_rep1_minus_1) {
          encoded_off_base = REPCODE3_TO_OFFBASE;

        } else if (hit_nonzero_rep1) {
          encoded_off_base = REPCODE1_TO_OFFBASE;

          next_rep1 = rep1;
          next_rep2 = rep2;
          next_rep3 = rep3;
          next_rep1_minus_1 = rep1_minus_1;

          next_rep1_valid = rep1_valid;
          next_rep2_valid = rep2_valid;
          next_rep3_valid = rep3_valid;

        } else if (hit_nonzero_rep2) {
          encoded_off_base = REPCODE2_TO_OFFBASE;

          next_rep1 = rep2;
          next_rep2 = rep1;
          next_rep3 = rep3;
          next_rep1_minus_1 = rep2 - 1;

          next_rep1_valid = rep2_valid;
          next_rep2_valid = rep1_valid;
          next_rep3_valid = rep3_valid;

        } else if (hit_nonzero_rep3) {
          encoded_off_base = REPCODE3_TO_OFFBASE;

          next_rep1 = rep3;
          next_rep2 = rep1;
          next_rep3 = rep2;
          next_rep1_minus_1 = rep3 - 1;

          next_rep1_valid = rep3_valid;
          next_rep2_valid = rep1_valid;
          next_rep3_valid = rep2_valid;
        }

        rep1 = next_rep1;
        rep2 = next_rep2;
        rep3 = next_rep3;
        rep1_minus_1 = next_rep1_minus_1;

        rep1_valid = next_rep1_valid;
        rep2_valid = next_rep2_valid;
        rep3_valid = next_rep3_valid;

        sequence.off_base = encoded_off_base;

        ll_sequence_stream.write(SeqValPack<lit_type>{sequence.lit_length, 0});
        off_sequence_stream.write(SeqValPack<off_type>{sequence.off_base, 0});
        ml_sequence_stream.write(SeqValPack<ml_type>{sequence.ml_base, 0});
        reverse_sequence_stream.write(sequence);
      }
    }
  }
}

constexpr unsigned int WINDOW_PACK_BYTES = 8;
constexpr unsigned int WINDOW_PACK_BITS = WINDOW_PACK_BYTES * 8;
constexpr unsigned int WINDOW_PACK_WORDS = WINDOW_SIZE / WINDOW_PACK_BYTES;
constexpr unsigned int DICT_WINDOW_PACK_WORDS =
    DICT_CONTENT_CAPACITY / WINDOW_PACK_BYTES;
constexpr unsigned int DICT_WINDOW_WORDS_PER_AXI =
    DICT_HASH_TABLE_AXI_BYTES / WINDOW_PACK_BYTES;

constexpr unsigned int DICT_WINDOW_URAM_BYTE_LOG = 15;
constexpr unsigned int DICT_WINDOW_MAX_PARTITION_FACTOR = 4;
constexpr unsigned int
dict_window_partition_factor(const unsigned int capacity_log) {
  return capacity_log <= DICT_WINDOW_URAM_BYTE_LOG ? 1
         : capacity_log == DICT_WINDOW_URAM_BYTE_LOG + 1
             ? 2
             : DICT_WINDOW_MAX_PARTITION_FACTOR;
}
constexpr unsigned int DICT_WINDOW_PARTITION_FACTOR =
    dict_window_partition_factor(DICT_CAPACITY_LOG);

static_assert(DICT_HASH_TABLE_AXI_BYTES % WINDOW_PACK_BYTES == 0,
              "Dictionary AXI width must align to window words");
static_assert(DICT_WINDOW_WORDS_PER_AXI % DICT_WINDOW_PARTITION_FACTOR == 0,
              "window partition factor must divide AXI lanes");
static_assert(DICT_WINDOW_PACK_WORDS % DICT_WINDOW_PARTITION_FACTOR == 0,
              "partition factor must divide window size");
typedef ap_uint<WINDOW_PACK_BITS> window_word_t;

constexpr unsigned int ME_HIST_DEPTH = 2 * WINDOW_PACK_BYTES;

void match_extension(const ap_uint<32> num_files,
                     hls::stream<FileInfo> &info_in,
                     hls::stream<DTYPE> &byte_stream_in,
                     hls::stream<MatchCandidate> &match_candidate_stream,
                     hls::stream<SeqDataPack> &sequence_stream_out,
                     hls::stream<LiteralPack> &literal_stream_out) {
  window_word_t window[WINDOW_PACK_WORDS];
#pragma HLS bind_storage variable = window type = RAM_S2P impl =               \
    URAM latency = 3
  ap_uint<8> hist_bytes[ME_HIST_DEPTH];
#pragma HLS ARRAY_PARTITION variable = hist_bytes complete dim = 1
  window_word_t cur_word = 0;

file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

  hist_clear_loop:
    for (unsigned int j = 0; j < ME_HIST_DEPTH; j++) {
#pragma HLS UNROLL
      hist_bytes[j] = 0;
    }
    cur_word = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)block_i *
          (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;
      ap_uint<POSITION_BITS> anchor = block_base;
      ap_uint<BLOCK_LOG + 1> match_len;
      ap_uint<POSITION_BITS> match_file_pos = 0;
      ap_uint<POSITION_BITS> candidate_valid_pos = 0;

      ap_uint<1> use_hist = 0;
      ap_uint<4> hist_idx = 0;

      ap_uint<1> ext_guaranteed = 1;

      ap_uint<WINDOW_LOG> pf_addr = 0;
      window_word_t pf_w0 = 0;
      ap_uint<3> pf_i0 = 0;
      ap_uint<8> pf_b1 = 0, pf_b2 = 0;

      enum match_state { IDLE, MATCH };
      match_state fsm_state = IDLE;

    match_extension_loop:
      for (ap_uint<BLOCK_LOG + 1> pos = 0; pos < block_size; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = window inter false
        ap_uint<POSITION_BITS> current_file_pos =
            block_base + (ap_uint<POSITION_BITS>)pos;

        ap_uint<8> cur_byte = byte_stream_in.read();
        MatchCandidate candidate = match_candidate_stream.read();

        ap_uint<POSITION_BITS> candidate_pos = candidate.pos;
        ap_uint<1> candidate_valid = candidate.valid;

        window_word_t rd_word = window[pf_addr.range(WINDOW_LOG - 1, 3)];

        ap_uint<3> wr_phase = current_file_pos.range(2, 0);
        window_word_t next_word =
            (window_word_t)(((ap_uint<WINDOW_PACK_BITS>)cur_byte
                             << (WINDOW_PACK_BITS - 8)) |
                            (cur_word >> 8));
        if (wr_phase == WINDOW_PACK_BYTES - 1) {
          window[current_file_pos.range(WINDOW_LOG - 1, 3)] = next_word;
        }

        ap_uint<1> ml_lt_guard =
            (fsm_state == MATCH) ? (ap_uint<1>)(match_len < MIN_MATCH_BYTE - 1)
                                 : (ap_uint<1>)0;

        ap_uint<POSITION_BITS> hist_threshold =
            (current_file_pos >= ME_HIST_DEPTH)
                ? (ap_uint<POSITION_BITS>)(current_file_pos - ME_HIST_DEPTH)
                : (ap_uint<POSITION_BITS>)0;
        ap_uint<1> new_use_hist = (candidate_pos >= hist_threshold);

        ap_uint<4> cfp_m1_low = (ap_uint<4>)(current_file_pos - 1);
        ap_uint<4> off_m1_low =
            (ap_uint<4>)(cfp_m1_low - (ap_uint<4>)candidate_pos);
        ap_uint<4> new_hist_idx = off_m1_low;

        ap_uint<8> hist_byte = hist_bytes[hist_idx];
        ap_uint<8> uram_byte = pf_b2;
        ap_uint<1> m_hist = (cur_byte == hist_byte);
        ap_uint<1> m_uram = (cur_byte == uram_byte);

        ap_uint<1> extension_matched =
            ext_guaranteed | (use_hist ? m_hist : m_uram);

        ap_uint<1> start_new_match =
            candidate_valid &&
            (fsm_state == IDLE || (fsm_state == MATCH && !extension_matched));
        ap_uint<1> was_match_extended =
            (fsm_state == MATCH) && extension_matched;

        switch (fsm_state) {
        case IDLE:
          if (candidate_valid) {
            fsm_state = MATCH;
            match_file_pos = current_file_pos;
            candidate_valid_pos = candidate_pos;
            match_len = 1;
          } else {
            literal_stream_out.write(LiteralPack{cur_byte, 0});
          }
          break;
        case MATCH:
          if (extension_matched) {
            match_len++;
          } else if (candidate_valid) {
            sequence_stream_out.write(SeqDataPack{
                match_file_pos, candidate_valid_pos, anchor, match_len});

            anchor = current_file_pos;
            match_file_pos = current_file_pos;
            candidate_valid_pos = candidate_pos;
            match_len = 1;
          } else {
            sequence_stream_out.write(SeqDataPack{
                match_file_pos, candidate_valid_pos, anchor, match_len});
            anchor = current_file_pos;
            fsm_state = IDLE;
            literal_stream_out.write(LiteralPack{cur_byte, 0});
          }
          break;
        }

        if (start_new_match) {
          use_hist = new_use_hist;
          hist_idx = new_hist_idx;
        }

        ext_guaranteed = was_match_extended ? ml_lt_guard : (ap_uint<1>)1;

        pf_b2 = pf_b1;
        pf_b1 = (ap_uint<8>)(pf_w0 >> (ap_uint<6>)(pf_i0 * 8));
        pf_w0 = rd_word;
        pf_i0 = pf_addr.range(2, 0);

        pf_addr =
            start_new_match
                ? (ap_uint<WINDOW_LOG>)((ap_uint<WINDOW_LOG>)candidate_pos + 4)
                : (ap_uint<WINDOW_LOG>)(pf_addr + 1);

        cur_word = next_word;
      hist_shift_loop:
        for (unsigned int j = ME_HIST_DEPTH - 1; j > 0; j--) {
#pragma HLS UNROLL
          hist_bytes[j] = hist_bytes[j - 1];
        }
        hist_bytes[0] = cur_byte;
      }
      if (fsm_state == MATCH && match_len >= MIN_MATCH_BYTE) {
        sequence_stream_out.write(SeqDataPack{
            match_file_pos, candidate_valid_pos, anchor, match_len});
      }

      literal_stream_out.write(LiteralPack{0, 1});
      sequence_stream_out.write(SeqDataPack{0, 0, 0, 0});
    }
  }
}

template <int INST = 0>
void match_extension_dict(const ap_uint<32> num_files,
                          const ap_uint<32> dict_size,
                          hls::stream<FileInfo> &info_in,
                          hls::stream<DictHashTableWord> &window_word_stream_in,
                          hls::stream<DTYPE> &byte_stream_in,
                          hls::stream<MatchCandidate> &match_candidate_stream,
                          hls::stream<SeqDataPack> &sequence_stream_out,
                          hls::stream<LiteralPack> &literal_stream_out) {
  static window_word_t dict_window[DICT_WINDOW_PACK_WORDS];
  window_word_t window[WINDOW_PACK_WORDS];
#pragma HLS bind_storage variable = dict_window type = RAM_S2P impl =          \
    URAM latency = 3
#pragma HLS bind_storage variable = window type = RAM_S2P impl =               \
    URAM latency = 3
  ZSTD_HLS_PRAGMA(HLS ARRAY_PARTITION variable = dict_window cyclic factor =
                      DICT_WINDOW_PARTITION_FACTOR)

  static ap_uint<32> stored_dict_size = 0;
  if (dict_size != 0)
    stored_dict_size = dict_size;

  constexpr unsigned int LOAD_STEPS_PER_AXI =
      DICT_WINDOW_WORDS_PER_AXI / DICT_WINDOW_PARTITION_FACTOR;
  const ap_uint<32> preload_step_count =
      (dict_size != 0)
          ? (ap_uint<32>)(LOAD_STEPS_PER_AXI *
                          ((dict_size + DICT_HASH_TABLE_AXI_BYTES - 1) /
                           DICT_HASH_TABLE_AXI_BYTES))
          : (ap_uint<32>)0;
  DictHashTableWord preload_word = 0;
preload_dictionary_loop:
  for (ap_uint<32> step = 0; step < preload_step_count; step++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = dict_window inter false
    if ((step % LOAD_STEPS_PER_AXI) == 0)
      preload_word = window_word_stream_in.read();
  preload_dictionary_words:
    for (unsigned int j = 0; j < DICT_WINDOW_PARTITION_FACTOR; j++) {
#pragma HLS UNROLL
      dict_window[step * DICT_WINDOW_PARTITION_FACTOR + j] =
          preload_word.range(64 * j + 63, 64 * j);
    }
    if (LOAD_STEPS_PER_AXI > 1)
      preload_word >>= 64 * DICT_WINDOW_PARTITION_FACTOR;
  }


file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; file_i++) {
    const FileInfo fi = info_in.read();

    ap_uint<8> hist_bytes[ME_HIST_DEPTH];
#pragma HLS ARRAY_PARTITION variable = hist_bytes complete dim = 1
  hist_clear_loop:
    for (unsigned int j = 0; j < ME_HIST_DEPTH; j++) {
#pragma HLS UNROLL
      hist_bytes[j] = 0;
    }
    window_word_t cur_word = 0;

  block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; block_i++) {

      const ap_uint<32> block_size = (block_i == fi.block_num - 1)
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;

      const ap_uint<POSITION_BITS> block_base =
          (ap_uint<POSITION_BITS>)stored_dict_size +
          (ap_uint<POSITION_BITS>)block_i *
              (ap_uint<POSITION_BITS>)ZSTD_BLOCK_SIZE;
      ap_uint<POSITION_BITS> anchor = block_base;
      ap_uint<BLOCK_LOG + 1> match_len;
      ap_uint<POSITION_BITS> match_file_pos = 0;
      ap_uint<POSITION_BITS> candidate_valid_pos = 0;

      ap_uint<1> use_hist = 0;
      ap_uint<4> hist_idx = 0;

      ap_uint<1> ext_guaranteed = 1;

      ap_uint<POSITION_BITS> pf_addr = 0;
      window_word_t dict_pf_w0 = 0, source_pf_w0 = 0;
      ap_uint<3> pf_i0 = 0;
      ap_uint<8> dict_b1 = 0, dict_b2 = 0;
      ap_uint<8> src_b1 = 0, src_b2 = 0;
      ap_uint<1> pf_dict0 = 0, pf_dict1 = 0, pf_dict2 = 0;

      enum match_state { IDLE, MATCH };
      match_state fsm_state = IDLE;

    match_extension_loop:
      for (ap_uint<BLOCK_LOG + 1> pos = 0; pos < block_size; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = window inter false
        ap_uint<POSITION_BITS> current_file_pos =
            block_base + (ap_uint<POSITION_BITS>)pos;

        ap_uint<8> cur_byte = byte_stream_in.read();
        MatchCandidate candidate = match_candidate_stream.read();

        ap_uint<POSITION_BITS> candidate_pos = candidate.pos;
        ap_uint<1> candidate_valid = candidate.valid;

        const ap_uint<DICT_CAPACITY_LOG - 3> dict_pf_word_addr =
            pf_addr.range(DICT_CAPACITY_LOG - 1, 3);
        const ap_uint<WINDOW_LOG - 3> source_pf_word_addr =
            pf_addr.range(WINDOW_LOG - 1, 3);
        const ap_uint<1> pf_is_dict = (pf_addr < stored_dict_size);
        const window_word_t dict_rd_word = dict_window[dict_pf_word_addr];
        const window_word_t source_rd_word = window[source_pf_word_addr];

        ap_uint<3> wr_phase = current_file_pos.range(2, 0);
        window_word_t next_word =
            (window_word_t)(((ap_uint<WINDOW_PACK_BITS>)cur_byte
                             << (WINDOW_PACK_BITS - 8)) |
                            (cur_word >> 8));
        if (wr_phase == WINDOW_PACK_BYTES - 1) {
          window[current_file_pos.range(WINDOW_LOG - 1, 3)] = next_word;
        }

        ap_uint<1> ml_lt_guard =
            (fsm_state == MATCH) ? (ap_uint<1>)(match_len < MIN_MATCH_BYTE - 1)
                                 : (ap_uint<1>)0;

        ap_uint<POSITION_BITS> hist_threshold =
            (current_file_pos >= ME_HIST_DEPTH)
                ? (ap_uint<POSITION_BITS>)(current_file_pos - ME_HIST_DEPTH)
                : (ap_uint<POSITION_BITS>)0;
        ap_uint<1> new_use_hist = (candidate_pos >= hist_threshold);

        ap_uint<4> cfp_m1_low = (ap_uint<4>)(current_file_pos - 1);
        ap_uint<4> off_m1_low =
            (ap_uint<4>)(cfp_m1_low - (ap_uint<4>)candidate_pos);
        ap_uint<4> new_hist_idx = off_m1_low;

        ap_uint<8> hist_byte = hist_bytes[hist_idx];
        ap_uint<8> dict_uram_byte = dict_b2;
        ap_uint<8> source_uram_byte = src_b2;
        ap_uint<1> m_hist = (cur_byte == hist_byte);
        ap_uint<1> m_dict_uram = (cur_byte == dict_uram_byte);
        ap_uint<1> m_source_uram = (cur_byte == source_uram_byte);

        ap_uint<1> extension_matched =
            ext_guaranteed |
            (pf_dict2 ? m_dict_uram : (use_hist ? m_hist : m_source_uram));

        ap_uint<1> start_new_match =
            candidate_valid &&
            (fsm_state == IDLE || (fsm_state == MATCH && !extension_matched));
        ap_uint<1> was_match_extended =
            (fsm_state == MATCH) && extension_matched;

        switch (fsm_state) {
        case IDLE:
          if (candidate_valid) {
            fsm_state = MATCH;
            match_file_pos = current_file_pos;
            candidate_valid_pos = candidate_pos;
            match_len = 1;
          } else {
            literal_stream_out.write(LiteralPack{cur_byte, 0});
          }
          break;
        case MATCH:
          if (extension_matched) {
            match_len++;
          } else if (candidate_valid) {
            sequence_stream_out.write(SeqDataPack{
                match_file_pos, candidate_valid_pos, anchor, match_len});

            anchor = current_file_pos;
            match_file_pos = current_file_pos;
            candidate_valid_pos = candidate_pos;
            match_len = 1;
          } else {
            sequence_stream_out.write(SeqDataPack{
                match_file_pos, candidate_valid_pos, anchor, match_len});
            anchor = current_file_pos;
            fsm_state = IDLE;
            literal_stream_out.write(LiteralPack{cur_byte, 0});
          }
          break;
        }

        if (start_new_match) {
          use_hist = new_use_hist;
          hist_idx = new_hist_idx;
        }

        ext_guaranteed = was_match_extended ? ml_lt_guard : (ap_uint<1>)1;

        dict_b2 = dict_b1;
        dict_b1 = (ap_uint<8>)(dict_pf_w0 >> (ap_uint<6>)(pf_i0 * 8));
        src_b2 = src_b1;
        src_b1 = (ap_uint<8>)(source_pf_w0 >> (ap_uint<6>)(pf_i0 * 8));
        dict_pf_w0 = dict_rd_word;
        source_pf_w0 = source_rd_word;
        pf_i0 = pf_addr.range(2, 0);
        pf_dict2 = pf_dict1;
        pf_dict1 = pf_dict0;
        pf_dict0 = pf_is_dict;

        pf_addr = start_new_match
                      ? (ap_uint<POSITION_BITS>)(candidate_pos + MIN_MATCH_BYTE)
                      : (ap_uint<POSITION_BITS>)(pf_addr + 1);

        cur_word = next_word;
      hist_shift_loop:
        for (unsigned int j = ME_HIST_DEPTH - 1; j > 0; j--) {
#pragma HLS UNROLL
          hist_bytes[j] = hist_bytes[j - 1];
        }
        hist_bytes[0] = cur_byte;
      }
      if (fsm_state == MATCH && match_len >= MIN_MATCH_BYTE) {
        sequence_stream_out.write(SeqDataPack{
            match_file_pos, candidate_valid_pos, anchor, match_len});
      }

      literal_stream_out.write(LiteralPack{0, 1});
      sequence_stream_out.write(SeqDataPack{0, 0, 0, 0});
    }
  }
}
