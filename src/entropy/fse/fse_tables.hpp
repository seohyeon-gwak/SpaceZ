#pragma once
#include "../../dictionary_layout.hpp"
#include "../../zstd_codes.hpp"
#include "../../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>
#ifndef __SYNTHESIS__
#include <cassert>
#endif

template <unsigned char MAX_TABLELOG> struct SymbolTransform {
  ap_int<MAX_TABLELOG + 2> deltaFindState;
  ap_uint<MAX_TABLELOG + 2> threshold;
  ap_uint<TABLELOG_WIDTH> baseBits;
};

typedef ap_uint<2> FseRepeatMode;
const FseRepeatMode FSE_REPEAT_NONE = 0;
const FseRepeatMode FSE_REPEAT_CHECK = 1;
const FseRepeatMode FSE_REPEAT_VALID = 2;

struct DictFseMeta {
  ap_uint<TABLELOG_WIDTH> table_log;
};

template <unsigned char MAX_TABLELOG> struct DictFseSymbolPair {
  SymbolTransform<MAX_TABLELOG> value0;
  SymbolTransform<MAX_TABLELOG> value1;
  ap_uint<1> valid1;
};

template <unsigned char MAX_TABLELOG> struct DictFseStatePair {
  ap_uint<MAX_TABLELOG + 1> value0;
  ap_uint<MAX_TABLELOG + 1> value1;
};

template <unsigned MAX, unsigned char MAX_TABLELOG, unsigned FSE_BLOCK_BYTES>
void unpack_dictionary_fse_symbol_table(
    hls::stream<ap_uint<128>> &dict_fse_word_stream,
    hls::stream<DictFseMeta> &dict_meta_stream,
    hls::stream<FseRepeatMode> &dict_repeat_mode_stream,
    hls::stream<DictFseSymbolPair<MAX_TABLELOG>> &dict_symbol_stream) {
  static_assert(DICT_DSIZE == DICT_FSE_METADATA_BYTES,
                "FSE metadata must occupy one 64-bit lane");
  static_assert((FSE_BLOCK_BYTES % DICT_DSIZE) == 0,
                "FSE SymbolTransform block must be word aligned");
  static_assert(DICT_DSIZE == 8,
                "FSE unpacker requires 8-byte words");

  constexpr unsigned int symbol_words =
      (FSE_BLOCK_BYTES - DICT_FSE_METADATA_BYTES) / DICT_DSIZE;
  static_assert(symbol_words == (MAX + 2) / 2,
                "FSE symbol word count mismatch");
unpack_dictionary_fse_symbol_table_loop:
  for (ap_uint<32> word_i = 0; word_i < symbol_words; word_i++) {
#pragma HLS PIPELINE II = 1
    const ap_uint<128> word = dict_fse_word_stream.read();

    if (word_i == 0) {
      const ap_uint<64> meta_word = word.range(127, 64);
      const FseRepeatMode repeat_mode = (FseRepeatMode)meta_word.range(
          8 * DICT_FSE_META_REPEAT_MODE_OFFSET + 7,
          8 * DICT_FSE_META_REPEAT_MODE_OFFSET);
      const ap_uint<8> table_log =
          meta_word.range(8 * DICT_FSE_META_TABLE_LOG_OFFSET + 7,
                          8 * DICT_FSE_META_TABLE_LOG_OFFSET);
      dict_meta_stream.write(DictFseMeta{(ap_uint<TABLELOG_WIDTH>)table_log});
      dict_repeat_mode_stream.write(repeat_mode);
    }

    const ap_uint<64> lane = word.range(63, 0);
    DictFseSymbolPair<MAX_TABLELOG> pair{};

    constexpr unsigned int field_width = MAX_TABLELOG + 2;
    constexpr unsigned int entry_width =
        dict_fse_transform_entry_bits(MAX_TABLELOG);
    const ap_uint<entry_width> packed0 = lane.range(entry_width - 1, 0);
    const ap_uint<entry_width> packed1 =
        lane.range(2 * entry_width - 1, entry_width);
    pair.value0.deltaFindState = packed0.range(field_width - 1, 0);
    pair.value0.threshold = packed0.range(2 * field_width - 1, field_width);
    pair.value0.baseBits = packed0.range(2 * field_width + 3, 2 * field_width);
    pair.value1.deltaFindState = packed1.range(field_width - 1, 0);
    pair.value1.threshold = packed1.range(2 * field_width - 1, field_width);
    pair.value1.baseBits = packed1.range(2 * field_width + 3, 2 * field_width);

    const ap_uint<32> symbol0 = word_i * 2;
    pair.valid1 = symbol0 + 1 < MAX + 1;
    dict_symbol_stream.write(pair);
  }
}

void unpack_dictionary_fse_state_tables(
    hls::stream<ap_uint<64>> &dict_state_word_stream,
    hls::stream<DictFseStatePair<OFF_MAX_TABLELOG>> &dict_off_state_stream,
    hls::stream<DictFseStatePair<ML_MAX_TABLELOG>> &dict_ml_state_stream,
    hls::stream<DictFseStatePair<LL_MAX_TABLELOG>> &dict_ll_state_stream) {
  static_assert(DICT_DSIZE * 8 >= DICT_STATE_LANE_BITS,
                "combined FSE states exceed word width");

unpack_dictionary_fse_state_tables_loop:
  for (ap_uint<32> lane_i = 0; lane_i < DICT_STATE_LANE_COUNT; lane_i++) {
#pragma HLS PIPELINE II = 1
    const ap_uint<64> lane = dict_state_word_stream.read();

    if (lane_i < DICT_OF_STATE_ENTRIES / 2) {
      DictFseStatePair<OFF_MAX_TABLELOG> off_pair{};
      off_pair.value0 = lane.range(DICT_OF_STATE_SHIFT + DICT_OF_STATE_BITS - 1,
                                   DICT_OF_STATE_SHIFT);
      off_pair.value1 =
          lane.range(DICT_OF_STATE_SHIFT + 2 * DICT_OF_STATE_BITS - 1,
                     DICT_OF_STATE_SHIFT + DICT_OF_STATE_BITS);
      dict_off_state_stream.write(off_pair);
    }

    DictFseStatePair<ML_MAX_TABLELOG> ml_pair{};
    ml_pair.value0 = lane.range(DICT_ML_STATE_SHIFT + DICT_ML_STATE_BITS - 1,
                                DICT_ML_STATE_SHIFT);
    ml_pair.value1 =
        lane.range(DICT_ML_STATE_SHIFT + 2 * DICT_ML_STATE_BITS - 1,
                   DICT_ML_STATE_SHIFT + DICT_ML_STATE_BITS);
    dict_ml_state_stream.write(ml_pair);

    DictFseStatePair<LL_MAX_TABLELOG> ll_pair{};
    ll_pair.value0 = lane.range(DICT_LL_STATE_SHIFT + DICT_LL_STATE_BITS - 1,
                                DICT_LL_STATE_SHIFT);
    ll_pair.value1 =
        lane.range(DICT_LL_STATE_SHIFT + 2 * DICT_LL_STATE_BITS - 1,
                   DICT_LL_STATE_SHIFT + DICT_LL_STATE_BITS);
    dict_ll_state_stream.write(ll_pair);
  }
}

static const ap_uint<8> LL_bits[MaxLL + 1] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  1,  1,
    1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const ap_int<4> LL_defaultNorm[MaxLL + 1] = {
    4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1,  1,  2,  2,
    2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
#define LL_DEFAULTNORMLOG 6

static const ap_uint<8> ML_bits[MaxML + 1] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  0,  0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  1,  1,  1, 1,
    2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const ap_int<4> ML_defaultNorm[MaxML + 1] = {
    1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1,  1,  1,  1,  1,  1,  1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  1,  1,  1,  1,  1,  1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
#define ML_DEFAULTNORMLOG 6

static const ap_int<3> OF_defaultNorm[DefaultMaxOff + 1] = {
    1, 1, 1, 1, 1, 1, 2, 2, 2, 1,  1,  1,  1,  1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};
#define OF_DEFAULTNORMLOG 5

template <unsigned MAX> struct FSEDefaultTableTraits {
  enum { default_max = 0, default_norm_log = 0, default_lowprob_count = 0 };

  static ap_int<FSE_MAX_TABLELOG + 2> norm(ap_uint<CODE_WIDTH> symbol) {
#pragma HLS INLINE
    return 0;
  }
};

template <> struct FSEDefaultTableTraits<MaxLL> {
  enum {
    default_max = MaxLL,
    default_norm_log = LL_DEFAULTNORMLOG,
    default_lowprob_count = 4
  };

  static ap_int<FSE_MAX_TABLELOG + 2> norm(ap_uint<CODE_WIDTH> symbol) {
#pragma HLS INLINE
    return LL_defaultNorm[symbol];
  }
};

template <> struct FSEDefaultTableTraits<MaxOff> {
  enum {
    default_max = DefaultMaxOff,
    default_norm_log = OF_DEFAULTNORMLOG,
    default_lowprob_count = 5
  };

  static ap_int<FSE_MAX_TABLELOG + 2> norm(ap_uint<CODE_WIDTH> symbol) {
#pragma HLS INLINE
    return OF_defaultNorm[symbol];
  }
};

template <> struct FSEDefaultTableTraits<MaxML> {
  enum {
    default_max = MaxML,
    default_norm_log = ML_DEFAULTNORMLOG,
    default_lowprob_count = 7
  };

  static ap_int<FSE_MAX_TABLELOG + 2> norm(ap_uint<CODE_WIDTH> symbol) {
#pragma HLS INLINE
    return ML_defaultNorm[symbol];
  }
};

template <unsigned char MAX_TABLELOG>
static inline ap_int<MAX_TABLELOG + 2> FSE_read_selected_norm_value(
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_stream_in, ap_uint<1> use_m2) {
#pragma HLS INLINE
  if (use_m2) {
    return m2_stream_in.read();
  }
  return primary_stream_in.read();
}

template <unsigned MAX, unsigned char SYMBOL_WIDTH, unsigned MAX_TABLE_SIZE,
          unsigned char MAX_TABLELOG, bool USE_SEQUENCE_MODE = false>
void FSE_build_tables(
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_normalized_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_normalized_stream,
    SymbolTransform<MAX_TABLELOG> symbol_tt[MAX + 1],
    ap_uint<MAX_TABLELOG + 1> state_table[MAX_TABLE_SIZE], ap_uint<8> &mode_out,
    ap_uint<MAX_TABLELOG + 1> &table_log_out,
    ap_uint<SYMBOL_WIDTH> &max_symbol_out) {
#pragma HLS INLINE

  ap_uint<MAX_TABLELOG + 1> cumul[MAX + 2];
#pragma HLS bind_storage variable = cumul type = RAM_S2P impl =                \
    LUTRAM latency = 1
  ap_uint<SYMBOL_WIDTH> table_symbol[MAX_TABLE_SIZE];

  const ap_uint<1> use_m2 = (ap_uint<1>)primary_normalized_stream.read();

  ap_uint<8> mode = set_compressed;
  if (USE_SEQUENCE_MODE) {
    mode = (ap_uint<8>)primary_normalized_stream.read();

    if (mode == set_repeat) {
      mode_out = mode;
      return;
    }
  }

  const ap_uint<TABLELOG_WIDTH> table_log =
      (ap_uint<TABLELOG_WIDTH>)primary_normalized_stream.read();
  const ap_uint<SYMBOL_WIDTH> max_symbol =
      (ap_uint<SYMBOL_WIDTH>)primary_normalized_stream.read();
  const ap_uint<MAX_TABLELOG + 1> lowprob_count =
      (ap_uint<MAX_TABLELOG + 1>)FSE_read_selected_norm_value<MAX_TABLELOG>(
          primary_normalized_stream, m2_normalized_stream, use_m2);

  mode_out = mode;
  table_log_out = table_log;
  max_symbol_out = max_symbol;

  if (table_log == 0) {
    return;
  }

  const ap_uint<MAX_TABLELOG + 1> table_size = (ap_uint<MAX_TABLELOG + 1>)1
                                               << table_log;
#ifndef __SYNTHESIS__
  assert((1U << table_log.to_uint()) <= MAX_TABLE_SIZE);
#endif
  const ap_uint<MAX_TABLELOG + 1> step = FSE_TABLESTEP(table_size);
  const ap_uint<MAX_TABLELOG + 1> table_mask = table_size - 1;
  const ap_uint<MAX_TABLELOG + 1> high_threshold =
      table_size - 1 - lowprob_count;

  ap_uint<MAX_TABLELOG + 1> lowprob_pos = table_size - 1;
  ap_uint<MAX_TABLELOG + 1> position = 0;
  ap_uint<MAX_TABLELOG + 1> prev_cumul = 0;
  ap_uint<32> total = 0;
  cumul[0] = 0;

  ap_int<MAX_TABLELOG + 2> prefetched_norm =
      FSE_read_selected_norm_value<MAX_TABLELOG>(primary_normalized_stream,
                                                 m2_normalized_stream, use_m2);

  ap_uint<1> need_norm = 1;
  ap_int<MAX_TABLELOG + 2> current_ncount = 0;
  ap_uint<SYMBOL_WIDTH> symbol = (ap_uint<SYMBOL_WIDTH>)-1;

FSE_build_spread_cumul_symtt_loop:
  for (ap_uint<MAX_TABLELOG + 2> i = 0; i < table_size + max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1
    if (need_norm) {
      const ap_uint<SYMBOL_WIDTH> current_symbol = symbol + 1;
      symbol = current_symbol;
      const ap_int<MAX_TABLELOG + 2> norm = prefetched_norm;

      if (current_symbol < max_symbol) {
        prefetched_norm = FSE_read_selected_norm_value<MAX_TABLELOG>(
            primary_normalized_stream, m2_normalized_stream, use_m2);
      }

      SymbolTransform<MAX_TABLELOG> symbolt;
      if (norm == 0) {
        symbolt.baseBits = table_log;
        symbolt.threshold = (ap_uint<MAX_TABLELOG + 2>)-1;
        symbolt.deltaFindState = 0;
      } else if (norm == -1 || norm == 1) {
        symbolt.baseBits = table_log - 1;
        symbolt.threshold = (ap_uint<MAX_TABLELOG + 2>)1 << table_log;
        symbolt.deltaFindState = total - 1;
        total += 1;
      } else {
        const ap_uint<6> highbit = ZSTD_highbit<32>((ap_uint<32>)norm - 1);
        const ap_uint<32> max_bits_out = table_log - highbit;
        const ap_uint<MAX_TABLELOG + 2> threshold =
            (ap_uint<MAX_TABLELOG + 2>)norm << max_bits_out;

        symbolt.baseBits = max_bits_out - 1;
        symbolt.threshold = threshold;
        symbolt.deltaFindState = total - norm;
        total += (ap_uint<32>)norm;
      }
      symbol_tt[current_symbol] = symbolt;

      if (norm == -1) {
        prev_cumul = prev_cumul + 1;
        cumul[current_symbol + 1] = prev_cumul;
        table_symbol[lowprob_pos] = current_symbol;
        lowprob_pos--;
        current_ncount = 0;
        need_norm = 1;
      } else {
        prev_cumul = prev_cumul + (ap_uint<MAX_TABLELOG + 1>)norm;
        cumul[current_symbol + 1] = prev_cumul;
        if (norm == 0) {
          current_ncount = 0;
          need_norm = 1;
        } else {
          current_ncount = norm;
          need_norm = 0;
        }
      }
    } else {
      if (position <= high_threshold) {
        table_symbol[position] = symbol;
        const ap_uint<1> last_occurrence = current_ncount == 1;
        current_ncount--;
        if (last_occurrence) {
          need_norm = 1;
        }
      }
      position = (position + step) & table_mask;
    }
  }

  ap_uint<SYMBOL_WIDTH> prev_symbol = 0;
  ap_uint<MAX_TABLELOG + 1> prev_next = 0;
  ap_uint<1> prev_valid = 0;

FSE_build_state_table_loop:
  for (ap_uint<MAX_TABLELOG + 1> u = 0; u < table_size; u++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = cumul inter false

    ap_uint<SYMBOL_WIDTH> symbol = table_symbol[u];

    ap_uint<MAX_TABLELOG + 1> index =
        (prev_valid && symbol == prev_symbol) ? prev_next : cumul[symbol];

    state_table[index] = table_size + u;

    ap_uint<MAX_TABLELOG + 1> next = index + 1;
    cumul[symbol] = next;

    prev_symbol = symbol;
    prev_next = next;
    prev_valid = 1;
  }
}

ap_uint<32> FSE_minTableLog(ap_uint<32> src_size, ap_uint<32> max_symbol) {
#pragma HLS INLINE
  ap_uint<32> minBitsSrc = ZSTD_highbit<32>(src_size) + 1;
  ap_uint<32> minBitsSymbols = ZSTD_highbit<32>(max_symbol) + 2;
  ap_uint<32> minBits =
      minBitsSrc < minBitsSymbols ? minBitsSrc : minBitsSymbols;
  return minBits;
}

ap_uint<32> FSE_optimalTableLog(ap_uint<32> max_table_log, ap_uint<32> src_size,
                                ap_uint<32> max_symbol, ap_uint<8> minus) {
#pragma HLS INLINE
  ap_uint<32> maxBitsSrc = ZSTD_highbit<32>(src_size - 1) - minus;
  ap_uint<32> tableLog = max_table_log;
  ap_uint<32> minBits = FSE_minTableLog(src_size, max_symbol);
  if (tableLog == 0)
    tableLog = FSE_DEFAULT_TABLELOG;
  if (maxBitsSrc < tableLog)
    tableLog = maxBitsSrc;
  if (minBits > tableLog)
    tableLog = minBits;
  if (tableLog < FSE_MIN_TABLELOG)
    tableLog = FSE_MIN_TABLELOG;
  if (tableLog > FSE_MAX_TABLELOG)
    tableLog = FSE_MAX_TABLELOG;
  return tableLog;
}

template <unsigned MAX, unsigned char COUNT_WIDTH, unsigned char SYMBOL_WIDTH,
          unsigned char MAX_TABLELOG, bool IS_SIZE_CONST = false,
          unsigned CONST_VALUE = 0, bool USE_SEQUENCE_MODE = false>
void FSE_normalize_count_primary(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<ap_uint<COUNT_WIDTH>> &count_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &normalized_header_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &normalized_table_stream,
    hls::stream<ap_uint<1>> &use_m2_stream) {

  static_cast<void>(src_size);
  static_cast<void>(CONST_VALUE);

  static const ap_uint<20> rtbTable[8] = {0,      473195, 504333, 520860,
                                          550000, 700000, 750000, 830000};

  ap_int<MAX_TABLELOG + 2> normalized_counter[MAX + 1];

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<8> mode = set_compressed;
    ap_uint<COUNT_WIDTH> rle_symbol = 0;

    if (USE_SEQUENCE_MODE) {
      mode = count_stream_in.read();
      rle_symbol = count_stream_in.read();

      if (mode == set_basic) {
        typedef FSEDefaultTableTraits<MAX> Defaults;

        use_m2_stream.write(0);

        normalized_header_stream.write(0);
        normalized_header_stream.write(mode);

        normalized_table_stream.write(0);
        normalized_table_stream.write(mode);
        normalized_table_stream.write(Defaults::default_norm_log);
        normalized_table_stream.write(Defaults::default_max);
        normalized_table_stream.write(Defaults::default_lowprob_count);

      default_norm_loop:
        for (ap_uint<CODE_WIDTH> i = 0; i < Defaults::default_max + 1; i++) {
#pragma HLS PIPELINE II = 1
          normalized_table_stream.write(Defaults::norm(i));
        }
        continue;
      }

      if (mode == set_rle) {
        use_m2_stream.write(0);

        normalized_header_stream.write(0);
        normalized_header_stream.write(mode);
        normalized_header_stream.write(rle_symbol);

        normalized_table_stream.write(0);
        normalized_table_stream.write(mode);
        normalized_table_stream.write(0);
        normalized_table_stream.write(0);
        normalized_table_stream.write(0);
        continue;
      }

      if (mode == set_repeat) {
        use_m2_stream.write(0);

        normalized_header_stream.write(0);
        normalized_header_stream.write(mode);
        normalized_table_stream.write(0);
        normalized_table_stream.write(mode);
        continue;
      }
    }

    const ap_uint<COUNT_WIDTH> total_sequence_count = count_stream_in.read();
    const ap_uint<SYMBOL_WIDTH> max_symbol = count_stream_in.read();
    const ap_uint<TABLELOG_WIDTH> table_log = count_stream_in.read();

    count_stream_in.read();

    if (total_sequence_count == 0) {
      use_m2_stream.write(0);

      normalized_header_stream.write(0);
      normalized_table_stream.write(0);

      if (USE_SEQUENCE_MODE) {
        normalized_header_stream.write(mode);
        normalized_table_stream.write(mode);
      }

      normalized_header_stream.write(0);
      normalized_header_stream.write(max_symbol);

      normalized_table_stream.write(0);
      normalized_table_stream.write(max_symbol);
      normalized_table_stream.write(0);
      continue;
    }

    const ap_int<MAX_TABLELOG + 2> low_prob_count =
        (!IS_SIZE_CONST && (ap_uint<32>)total_sequence_count >= 2048)
            ? (ap_int<MAX_TABLELOG + 2>)-1
            : (ap_int<MAX_TABLELOG + 2>)1;

    const ap_uint<MAX_TABLELOG + 2> total_slots = (ap_uint<MAX_TABLELOG + 2>)1
                                                  << table_log;
    const ap_uint<8> scale = 62 - table_log;
    const ap_uint<64> step =
        ((ap_uint<64>)1 << 62) / (ap_uint<64>)total_sequence_count;
    const ap_uint<64> v_step = (ap_uint<64>)1 << (scale - 20);

    ap_int<MAX_TABLELOG + 3> still_to_distribute = total_slots;
    ap_uint<SYMBOL_WIDTH> local_largest_symbol = 0;
    ap_int<MAX_TABLELOG + 2> largest_probability = 0;

  distribute_loop:
    for (ap_uint<SYMBOL_WIDTH> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1

      const ap_uint<COUNT_WIDTH> count = count_stream_in.read();

      if (count == 0) {
        normalized_counter[i] = 0;

      } else if (count <= (total_sequence_count >> table_log)) {
        normalized_counter[i] = low_prob_count;
        still_to_distribute--;

      } else {
        const ap_uint<64> scaled = (ap_uint<64>)count * step;

        ap_int<MAX_TABLELOG + 2> proba =
            (ap_int<MAX_TABLELOG + 2>)(scaled >> scale);

        if (proba < 8) {
          const ap_uint<64> rest_to_beat = v_step * rtbTable[(ap_uint<3>)proba];

          proba += (scaled - ((ap_uint<64>)proba << scale)) > rest_to_beat;
        }

        if (proba > largest_probability) {
          largest_probability = proba;
          local_largest_symbol = i;
        }

        normalized_counter[i] = proba;
        still_to_distribute -= proba;
      }
    }

    const ap_uint<1> use_m2 =
        still_to_distribute < 0 &&
        -still_to_distribute >= (normalized_counter[local_largest_symbol] >> 1);

    use_m2_stream.write(use_m2);

    if (!use_m2) {
      normalized_counter[local_largest_symbol] += still_to_distribute;
    }

    normalized_header_stream.write(use_m2);
    normalized_table_stream.write(use_m2);

    if (USE_SEQUENCE_MODE) {
      normalized_header_stream.write(mode);
      normalized_table_stream.write(mode);
    }

    normalized_header_stream.write(table_log);
    normalized_table_stream.write(table_log);

    normalized_header_stream.write(max_symbol);
    normalized_table_stream.write(max_symbol);

    if (use_m2) {
      continue;
    }

    ap_uint<MAX_TABLELOG + 1> lowprob_count = 0;

    if (!IS_SIZE_CONST && COUNT_WIDTH > 11) {
      if (low_prob_count == -1) {
      lowprob_count_loop:
        for (ap_uint<SYMBOL_WIDTH> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1
          if (normalized_counter[i] == -1) {
            lowprob_count++;
          }
        }
      }
    }

    normalized_table_stream.write(lowprob_count);

  normalize_stream_write:
    for (ap_uint<SYMBOL_WIDTH> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1

      const ap_int<MAX_TABLELOG + 2> ncount = normalized_counter[i];

      normalized_header_stream.write(ncount);
      normalized_table_stream.write(ncount);
    }
  }
}

template <unsigned MAX, unsigned char COUNT_WIDTH, unsigned char SYMBOL_WIDTH,
          unsigned char MAX_TABLELOG, bool IS_SIZE_CONST = false,
          unsigned CONST_VALUE = 0, bool USE_SEQUENCE_MODE = false>
void FSE_normalize_count_m2(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<ap_uint<COUNT_WIDTH>> &count_stream_in,
    hls::stream<ap_uint<1>> &use_m2_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &normalized_header_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &normalized_table_stream) {

  static_cast<void>(src_size);
  static_cast<void>(CONST_VALUE);

  ap_int<MAX_TABLELOG + 2> normalized_counter[MAX + 1];
  ap_uint<COUNT_WIDTH> count_buffer[MAX + 1];

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<8> mode = set_compressed;
    ap_uint<COUNT_WIDTH> rle_symbol = 0;

    if (USE_SEQUENCE_MODE) {
      mode = count_stream_in.read();
      rle_symbol = count_stream_in.read();

      if (mode == set_basic) {
        use_m2_stream.read();
        continue;
      }

      if (mode == set_rle) {
        use_m2_stream.read();
        continue;
      }

      if (mode == set_repeat) {
        use_m2_stream.read();
        continue;
      }
    }

    const ap_uint<COUNT_WIDTH> total_sequence_count = count_stream_in.read();
    const ap_uint<SYMBOL_WIDTH> max_symbol = count_stream_in.read();
    const ap_uint<TABLELOG_WIDTH> table_log = count_stream_in.read();

    count_stream_in.read();

    if (total_sequence_count == 0) {
      use_m2_stream.read();
      continue;
    }

    const ap_int<MAX_TABLELOG + 2> low_prob_count =
        (!IS_SIZE_CONST && (ap_uint<32>)total_sequence_count >= 2048)
            ? (ap_int<MAX_TABLELOG + 2>)-1
            : (ap_int<MAX_TABLELOG + 2>)1;

    const ap_int<MAX_TABLELOG + 2> NOT_YET_ASSIGNED = -2;

    ap_uint<MAX_TABLELOG + 2> distributed = 0;
    ap_uint<MAX_TABLELOG + 2> to_distribute = 0;
    ap_uint<COUNT_WIDTH> remaining_total = total_sequence_count;

    const ap_uint<COUNT_WIDTH> low_threshold =
        total_sequence_count >> table_log;

    const ap_uint<COUNT_WIDTH> low_one =
        (ap_uint<COUNT_WIDTH>)(((ap_uint<64>)total_sequence_count * 3) >>
                               (table_log + 1));

    const ap_uint<COUNT_WIDTH + 1> low_one_plus_one =
        (ap_uint<COUNT_WIDTH + 1>)low_one + 1;

  m2_init_loop:
    for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1

      const ap_uint<COUNT_WIDTH> current_count = count_stream_in.read();

      count_buffer[s] = current_count;

      if (current_count == 0) {
        normalized_counter[s] = 0;

      } else if (current_count <= low_threshold) {
        normalized_counter[s] = low_prob_count;
        distributed++;
        remaining_total -= current_count;

      } else if (current_count <= low_one) {
        normalized_counter[s] = 1;
        distributed++;
        remaining_total -= current_count;

      } else {
        normalized_counter[s] = NOT_YET_ASSIGNED;
      }
    }

    to_distribute = ((ap_uint<MAX_TABLELOG + 2>)1 << table_log) - distributed;

    if (to_distribute != 0) {
      if ((ap_uint<64>)remaining_total >=
          (ap_uint<COUNT_WIDTH + MAX_TABLELOG + 3>)(low_one_plus_one *
                                                    to_distribute)) {

        const ap_uint<64> low_one_num = (ap_uint<64>)remaining_total * 3;

        const ap_uint<64> low_one_den = (ap_uint<64>)to_distribute * 2;

      m2_lowone_loop:
        for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1

          const ap_uint<COUNT_WIDTH> current_count = count_buffer[s];

          if (normalized_counter[s] == NOT_YET_ASSIGNED &&
              ((ap_uint<64>)current_count * low_one_den) <= low_one_num) {
            normalized_counter[s] = 1;
            distributed++;
            remaining_total -= current_count;
          }
        }

        to_distribute =
            ((ap_uint<MAX_TABLELOG + 2>)1 << table_log) - distributed;
      }

      if (distributed == (ap_uint<MAX_TABLELOG + 2>)(max_symbol + 1)) {

        ap_uint<SYMBOL_WIDTH> max_value = 0;
        ap_uint<COUNT_WIDTH> max_count = 0;

      m2_find_max_loop:
        for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1

          const ap_uint<COUNT_WIDTH> current_count = count_buffer[s];

          if (current_count > max_count) {
            max_value = s;
            max_count = current_count;
          }
        }

        normalized_counter[max_value] +=
            (ap_int<MAX_TABLELOG + 2>)to_distribute;

      } else {
        const ap_uint<1> use_round_robin = remaining_total == 0;

        ap_uint<SYMBOL_WIDTH + 1> positive_count = 0;
        ap_uint<8> v_step_log = 0;
        ap_uint<64> mid = 0;
        ap_uint<64> div_num = 0;
        ap_uint<64> div_den = 1;

        if (use_round_robin) {

        m2_positive_count_loop:
          for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1
            if (normalized_counter[s] > 0) {
              positive_count++;
            }
          }

          div_num = to_distribute;
          div_den = positive_count;

        } else {
          v_step_log = 62 - table_log;
          mid = ((ap_uint<64>)1 << (v_step_log - 1)) - 1;

          div_num = (((ap_uint<64>)1 << v_step_log) * to_distribute) + mid;

          div_den = remaining_total;
        }

        const ap_uint<64> div_result = div_num / div_den;

        if (use_round_robin) {
          const ap_uint<MAX_TABLELOG + 2> base =
              (ap_uint<MAX_TABLELOG + 2>)div_result;

          ap_uint<MAX_TABLELOG + 2> remainder =
              to_distribute - (base * positive_count);

        m2_round_robin_apply_loop:
          for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1

            const ap_int<MAX_TABLELOG + 2> count = normalized_counter[s];

            const ap_int<MAX_TABLELOG + 2> value1 =
                count + (ap_int<MAX_TABLELOG + 2>)base + 1;

            const ap_int<MAX_TABLELOG + 2> value2 =
                count + (ap_int<MAX_TABLELOG + 2>)base;

            const ap_int<MAX_TABLELOG + 2> remainder_dec = remainder - 1;

            if (count > 0) {
              if (remainder > 0) {
                normalized_counter[s] = value1;
                remainder = remainder_dec;
              } else {
                normalized_counter[s] = value2;
              }
            }
          }

        } else {
          const ap_uint<64> r_step = div_result;
          ap_uint<64> tmp_total = mid;

        m2_scale_loop:
          for (ap_uint<SYMBOL_WIDTH> s = 0; s < max_symbol + 1; s++) {
#pragma HLS PIPELINE II = 1

            const ap_uint<1> not_assigned =
                normalized_counter[s] == NOT_YET_ASSIGNED;

            const ap_uint<64> end =
                tmp_total + ((ap_uint<64>)count_buffer[s] * r_step);

            const ap_uint<MAX_TABLELOG + 1> s_start =
                (ap_uint<MAX_TABLELOG + 1>)(tmp_total >> v_step_log);

            const ap_uint<MAX_TABLELOG + 1> s_end =
                (ap_uint<MAX_TABLELOG + 1>)(end >> v_step_log);

            const ap_uint<MAX_TABLELOG + 1> weight = s_end - s_start;

            if (not_assigned) {
              tmp_total = end;
              normalized_counter[s] = (ap_int<MAX_TABLELOG + 2>)weight;
            }
          }
        }
      }
    }

    const ap_uint<1> use_m2 = use_m2_stream.read();

    if (!use_m2) {
      continue;
    }

    ap_uint<MAX_TABLELOG + 1> lowprob_count = 0;

    if (!IS_SIZE_CONST && COUNT_WIDTH > 11) {
      if (low_prob_count == -1) {
      lowprob_count_loop:
        for (ap_uint<SYMBOL_WIDTH> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1
          if (normalized_counter[i] == -1) {
            lowprob_count++;
          }
        }
      }
    }

    normalized_table_stream.write(lowprob_count);

  normalize_stream_write:
    for (ap_uint<SYMBOL_WIDTH> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1

      const ap_int<MAX_TABLELOG + 2> ncount = normalized_counter[i];

      normalized_header_stream.write(ncount);
      normalized_table_stream.write(ncount);
    }
  }
}
