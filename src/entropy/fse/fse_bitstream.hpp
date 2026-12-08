#pragma once
#include "fse_tables.hpp"
#include "fse_sequence_capacity.hpp"
#include "../../lz77/lz77.hpp"
#include "../../zstd_codes.hpp"
#include "../../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>

const ap_uint<8> FSE_MODE_METADATA_BITS = 255;

template <unsigned char MAX_TABLELOG> struct NCountsPack {
  ap_uint<MAX_TABLELOG + 5> bitstream;
  ap_uint<8> bit_count;
};

struct SequenceEncodePack {
  ap_uint<SEQUENCE_VALUE_WIDTH> value;
  ap_uint<SEQUENCE_LENGTH_WIDTH> length;
  ap_uint<32> extra_val;
  ap_uint<SEQUENCE_LENGTH_WIDTH> extra_len;
};

template <unsigned char MAX_TABLELOG> struct EncodePack {
  ap_uint<MAX_TABLELOG + 1> value;
  ap_uint<TABLELOG_WIDTH> length;
};

template <unsigned char SYMBOL_WIDTH, unsigned char MAX_TABLELOG,
          bool USE_SEQUENCE_MODE = false>
void fse_write_ncount(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_normalized_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_normalized_stream_in,
    hls::stream<NCountsPack<MAX_TABLELOG>> &bitstream_out) {

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<1> use_m2 = (ap_uint<1>)primary_normalized_stream_in.read();

    ap_uint<8> mode = set_compressed;
    if (USE_SEQUENCE_MODE) {
      mode = (ap_uint<8>)primary_normalized_stream_in.read();
      bitstream_out.write(
          NCountsPack<MAX_TABLELOG>{mode, FSE_MODE_METADATA_BITS});

      if (mode == set_basic) {
        bitstream_out.write(NCountsPack<MAX_TABLELOG>{0, 0});
        continue;
      }

      if (mode == set_rle) {
        ap_uint<MAX_TABLELOG + 1> rle_symbol =
            (ap_uint<MAX_TABLELOG + 1>)primary_normalized_stream_in.read();
        bitstream_out.write(NCountsPack<MAX_TABLELOG>{
            (ap_uint<MAX_TABLELOG + 5>)rle_symbol, 8});
        bitstream_out.write(NCountsPack<MAX_TABLELOG>{0, 0});
        continue;
      }

      if (mode == set_repeat) {
        bitstream_out.write(NCountsPack<MAX_TABLELOG>{0, 0});
        continue;
      }
    }

    ap_uint<TABLELOG_WIDTH> table_log =
        (ap_uint<TABLELOG_WIDTH>)primary_normalized_stream_in.read();

    ap_uint<MAX_TABLELOG + 1> table_size = ((ap_uint<MAX_TABLELOG + 1>)1)
                                           << table_log;

    ap_uint<SYMBOL_WIDTH> max_symbol =
        (ap_uint<SYMBOL_WIDTH>)primary_normalized_stream_in.read();

    if (table_log == 0) {
      bitstream_out.write(NCountsPack<MAX_TABLELOG>{0, 0});
      continue;
    }

    bitstream_out.write(
        NCountsPack<MAX_TABLELOG>{table_log - FSE_MIN_TABLELOG, 4});

    ap_uint<MAX_TABLELOG + 1> remaining = table_size + 1;
    ap_uint<MAX_TABLELOG + 1> threshold = table_size;
    ap_uint<TABLELOG_WIDTH> nb_bits = table_log + 1;

    enum encoding_state { NON_ZERO, ZERO_RUN };

    encoding_state state = NON_ZERO;
    ap_uint<3> zero_count = 0;
  write_ncount_loop:
    for (ap_uint<SYMBOL_WIDTH> symbol_index = 0; symbol_index < max_symbol + 1;
         symbol_index++) {
#pragma HLS PIPELINE II = 1
      ap_int<MAX_TABLELOG + 2> norm =
          FSE_read_selected_norm_value<MAX_TABLELOG>(
              primary_normalized_stream_in, m2_normalized_stream_in, use_m2);

      if (remaining <= 1) {
        continue;
      }

      ap_uint<MAX_TABLELOG + 1> norm_abs =
          norm < 0 ? (ap_uint<MAX_TABLELOG + 1>)(-norm)
                   : (ap_uint<MAX_TABLELOG + 1>)norm;

      ap_uint<MAX_TABLELOG + 2> max = 0;
      ap_uint<TABLELOG_WIDTH> msb_index = 0;
      ap_uint<MAX_TABLELOG + 2> count = 0;

      switch (state) {
      case NON_ZERO:
        max = (((ap_uint<MAX_TABLELOG + 2>)threshold << 1) -
               (ap_uint<MAX_TABLELOG + 2>)1) -
              (ap_uint<MAX_TABLELOG + 2>)remaining;

        remaining = norm < 0
                        ? (ap_uint<MAX_TABLELOG + 1>)((ap_int<MAX_TABLELOG + 2>)
                                                          remaining +
                                                      norm)
                        : (ap_uint<MAX_TABLELOG + 1>)((ap_int<MAX_TABLELOG + 2>)
                                                          remaining -
                                                      norm);
        count = (ap_uint<MAX_TABLELOG + 2>)(norm + 1);

        if (count >= threshold)
          count += max;
        bitstream_out.write(
            NCountsPack<MAX_TABLELOG>{count, nb_bits - (count < max)});

        msb_index =
            (ap_uint<TABLELOG_WIDTH>)(31 - __builtin_clz((unsigned)remaining));
        nb_bits = msb_index + 1;
        threshold = ((ap_uint<MAX_TABLELOG + 1>)1) << msb_index;

        if (count == 1) {
          state = ZERO_RUN;
          zero_count = 1;
        }
        break;
      case ZERO_RUN:
        if (norm == 0) {
          zero_count += ap_uint<3>(1);
          if (zero_count == ap_uint<3>(4)) {
            bitstream_out.write(NCountsPack<MAX_TABLELOG>{3, 2});
            zero_count = 1;
          }
        } else {
          state = NON_ZERO;

          NCountsPack<MAX_TABLELOG> pack{
              ap_uint<2>(zero_count - ap_uint<3>(1)), 2};
          zero_count = 0;

          max = (((ap_uint<MAX_TABLELOG + 2>)threshold << 1) -
                 (ap_uint<MAX_TABLELOG + 2>)1) -
                (ap_uint<MAX_TABLELOG + 2>)remaining;

          remaining -= norm_abs;
          count = (ap_uint<MAX_TABLELOG + 2>)(norm + 1);

          if (count >= threshold)
            count += max;

          pack.bitstream |=
              ((ap_uint<MAX_TABLELOG + 5>)count << pack.bit_count);
          pack.bit_count += nb_bits - (count < max);

          bitstream_out.write(pack);

          msb_index = (ap_uint<TABLELOG_WIDTH>)(31 - __builtin_clz(
                                                         (unsigned)remaining));
          nb_bits = msb_index + 1;
          threshold = ((ap_uint<MAX_TABLELOG + 1>)1) << msb_index;
        }
        break;
      }
    }
    if (state == ZERO_RUN && zero_count > ap_uint<3>(0)) {
      bitstream_out.write(NCountsPack<MAX_TABLELOG>{
          ap_uint<2>(zero_count - ap_uint<3>(1)), 2});
    }
    bitstream_out.write(NCountsPack<MAX_TABLELOG>{0, 0});
  }
}

template <unsigned char SYMBOL_WIDTH, unsigned char MAX_TABLELOG>
static inline void init_state(SymbolTransform<MAX_TABLELOG> *symbolTT,
                              ap_uint<SYMBOL_WIDTH> symbol,
                              ap_uint<MAX_TABLELOG + 1> &addr) {
#pragma HLS INLINE
  SymbolTransform<MAX_TABLELOG> sym = symbolTT[symbol];
  ap_uint<TABLELOG_WIDTH + 1> len = sym.baseBits + 1;
  ap_uint<MAX_TABLELOG + 1> index = (sym.threshold >> len) + sym.deltaFindState;
  addr = index;
}

template <unsigned MAX> struct FSEEncodeTraits;

template <> struct FSEEncodeTraits<MaxLL> {
  template <typename T> static ap_uint<8> get_code(T symbol) {
#pragma HLS INLINE
    return (symbol > 0xFFFF) ? (ap_uint<8>)MaxLL : ZSTD_LLcode(symbol);
  }

  static ap_uint<SEQUENCE_LENGTH_WIDTH> get_extra_bits(ap_uint<8> code) {
#pragma HLS INLINE
    return LL_bits[code];
  }
};

template <> struct FSEEncodeTraits<MaxOff> {
  template <typename T> static ap_uint<8> get_code(T symbol) {
#pragma HLS INLINE
    return ZSTD_highbit<off_type::width>(symbol);
  }

  static ap_uint<SEQUENCE_LENGTH_WIDTH> get_extra_bits(ap_uint<8> code) {
#pragma HLS INLINE
    return code;
  }
};

template <> struct FSEEncodeTraits<MaxML> {
  template <typename T> static ap_uint<8> get_code(T symbol) {
#pragma HLS INLINE
    return (symbol > 0xFFFF) ? (ap_uint<8>)MaxML : ZSTD_MLcode(symbol);
  }

  static ap_uint<SEQUENCE_LENGTH_WIDTH> get_extra_bits(ap_uint<8> code) {
#pragma HLS INLINE
    return ML_bits[code];
  }
};

template <typename T, unsigned int MAX,
          unsigned char MAX_TABLELOG = FSE_MAX_TABLELOG,
          unsigned MAX_TABLE_SIZE = FSE_MAX_TABLE_SIZE>
void ZSTD_encode_sequence_inline(
    hls::stream<SeqValPack<T>> &reverse_stream_in, const ap_uint<8> mode,
    const ap_uint<MAX_TABLELOG + 1> table_log,
    SymbolTransform<MAX_TABLELOG> symbol_tt[MAX + 1],
    ap_uint<MAX_TABLELOG + 1> state_table[MAX_TABLE_SIZE],
    hls::stream<SequenceEncodePack> &bitstream_out) {
#pragma HLS INLINE

  if (mode == set_rle) {
    const SeqValPack<T> first_symbol_pack = reverse_stream_in.read();
    const T first_symbol = first_symbol_pack.value;
    const ap_uint<CODE_WIDTH> first_code =
        FSEEncodeTraits<MAX>::template get_code<T>(first_symbol);
    const ap_uint<SEQUENCE_LENGTH_WIDTH> first_symbol_bits =
        FSEEncodeTraits<MAX>::get_extra_bits(first_code);
    const ap_uint<SEQUENCE_VALUE_WIDTH> first_extra =
        (ap_uint<SEQUENCE_VALUE_WIDTH>)(first_symbol &
                                        ((ap_uint<32>(1) << first_symbol_bits) -
                                         1));

    bitstream_out.write(
        SequenceEncodePack{first_extra, first_symbol_bits, 0, 0});

  ZSTD_encode_sequence_inline_rle_loop:
    while (1) {
#pragma HLS PIPELINE II = 1
      const SeqValPack<T> symbol_pack = reverse_stream_in.read();
      const T symbol = symbol_pack.value;
      if (symbol_pack.end) {
        bitstream_out.write(SequenceEncodePack{
            0, 0, (ap_uint<32>)(-1), (ap_uint<SEQUENCE_LENGTH_WIDTH>)(-1)});
        break;
      }

      const ap_uint<CODE_WIDTH> code =
          FSEEncodeTraits<MAX>::template get_code<T>(symbol);
      const ap_uint<SEQUENCE_LENGTH_WIDTH> symbol_bits =
          FSEEncodeTraits<MAX>::get_extra_bits(code);
      const ap_uint<32> extra_value =
          symbol & ((ap_uint<32>(1) << symbol_bits) - 1);
      bitstream_out.write(SequenceEncodePack{0, 0, extra_value, symbol_bits});
    }
    return;
  }

  if (table_log == 0) {
    bitstream_out.write(SequenceEncodePack{
        0, 0, (ap_uint<32>)(-1), (ap_uint<SEQUENCE_LENGTH_WIDTH>)(-1)});
    return;
  }

  ap_uint<MAX_TABLELOG + 1> addr;
  const SeqValPack<T> first_symbol_pack = reverse_stream_in.read();
  const T first_symbol = first_symbol_pack.value;
  const ap_uint<CODE_WIDTH> first_code =
      FSEEncodeTraits<MAX>::template get_code<T>(first_symbol);

  init_state<CODE_WIDTH, MAX_TABLELOG>(symbol_tt, first_code, addr);
  const ap_uint<SEQUENCE_LENGTH_WIDTH> first_symbol_bits =
      FSEEncodeTraits<MAX>::get_extra_bits(first_code);
  const ap_uint<SEQUENCE_VALUE_WIDTH> first_bitstream =
      (ap_uint<SEQUENCE_VALUE_WIDTH>)(first_symbol &
                                      ((ap_uint<32>(1) << first_symbol_bits) -
                                       1));

  bitstream_out.write(
      SequenceEncodePack{first_bitstream, first_symbol_bits, 0, 0});

ZSTD_encode_sequence_inline_fse_loop:
  while (1) {
#pragma HLS PIPELINE II = 1
    const SeqValPack<T> symbol_pack = reverse_stream_in.read();
    const T symbol = symbol_pack.value;
    if (symbol_pack.end) {
      const ap_uint<MAX_TABLELOG + 1> last_state = state_table[addr];
      const ap_uint<SEQUENCE_VALUE_WIDTH> value =
          last_state & ((ap_uint<32>(1) << table_log) - 1);
      bitstream_out.write(
          SequenceEncodePack{value, table_log, (ap_uint<32>)(-1),
                             (ap_uint<SEQUENCE_LENGTH_WIDTH>)(-1)});
      break;
    }

    const ap_uint<CODE_WIDTH> code =
        FSEEncodeTraits<MAX>::template get_code<T>(symbol);
    const ap_uint<SEQUENCE_LENGTH_WIDTH> symbol_bits =
        FSEEncodeTraits<MAX>::get_extra_bits(code);
    const SymbolTransform<MAX_TABLELOG> sym = symbol_tt[code];
    const ap_uint<MAX_TABLELOG + 1> current_state = state_table[addr];

    const ap_uint<1> state_below = current_state < sym.threshold;
    const ap_uint<1> use_extra_bit = !state_below;
    const ap_uint<MAX_TABLELOG + 1> shifted_base =
        current_state >> sym.baseBits;
    const ap_uint<MAX_TABLELOG + 1> shifted_extra = shifted_base >> 1;
    const ap_uint<MAX_TABLELOG + 1> addr_base =
        shifted_base + sym.deltaFindState;
    const ap_uint<MAX_TABLELOG + 1> addr_extra =
        shifted_extra + sym.deltaFindState;
    addr = state_below ? addr_base : addr_extra;

    const ap_uint<SEQUENCE_LENGTH_WIDTH> length = sym.baseBits + use_extra_bit;
    ap_uint<SEQUENCE_VALUE_WIDTH> value = 0;
    if (length != 0) {
      value = current_state.range(length - 1, 0);
    }
    const ap_uint<32> extra_value =
        symbol & ((ap_uint<32>(1) << symbol_bits) - 1);

    bitstream_out.write(
        SequenceEncodePack{value, length, extra_value, symbol_bits});
  }
}

template <typename T, unsigned int MAX,
          unsigned char MAX_TABLELOG = FSE_MAX_TABLELOG,
          unsigned MAX_TABLE_SIZE = FSE_MAX_TABLE_SIZE>
void ZSTD_encode_sequence_wrapper(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<SeqValPack<T>> &reverse_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_normalized_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_normalized_stream,
    hls::stream<SequenceEncodePack> &bitstream_out) {
  static_cast<void>(src_size);

  constexpr unsigned WORK_CAPACITY =
      fse_capacity::SequenceTable<MAX, MAX_TABLELOG, MAX_TABLE_SIZE,
                                  MAX_SEQ_NUM, T::width>::value;
  SymbolTransform<MAX_TABLELOG> symbol_tt[MAX + 1];
  ap_uint<MAX_TABLELOG + 1> state_table[WORK_CAPACITY];

ZSTD_encode_sequence_wrapper_block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<8> mode;
    ap_uint<MAX_TABLELOG + 1> table_log;
    ap_uint<CODE_WIDTH> max_symbol;

    FSE_build_tables<MAX, CODE_WIDTH, WORK_CAPACITY, MAX_TABLELOG, true>(
        primary_normalized_stream, m2_normalized_stream, symbol_tt, state_table,
        mode, table_log, max_symbol);

    ZSTD_encode_sequence_inline<T, MAX, MAX_TABLELOG, WORK_CAPACITY>(
        reverse_stream_in, mode, table_log, symbol_tt, state_table,
        bitstream_out);
  }
}

template <typename T, unsigned int MAX,
          unsigned char MAX_TABLELOG = FSE_MAX_TABLELOG,
          unsigned MAX_TABLE_SIZE = FSE_MAX_TABLE_SIZE>
void ZSTD_encode_sequence_wrapper_dict(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<SeqValPack<T>> &reverse_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_normalized_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_normalized_stream,
    hls::stream<DictFseMeta> &dict_meta_stream,
    hls::stream<DictFseSymbolPair<MAX_TABLELOG>> &dict_symbol_stream,
    hls::stream<DictFseStatePair<MAX_TABLELOG>> &dict_state_stream,
    hls::stream<SequenceEncodePack> &bitstream_out) {
  static_cast<void>(src_size);
  static_assert(MAX_TABLE_SIZE == (1U << MAX_TABLELOG),
                "FSE state capacity must equal 2^MAX_TABLELOG");

  SymbolTransform<MAX_TABLELOG> dict_symbol_tt[MAX + 1];
  ap_uint<MAX_TABLELOG + 1> dict_state_table[MAX_TABLE_SIZE];
#pragma HLS bind_storage variable = dict_symbol_tt type = RAM_T2P impl = BRAM
#pragma HLS bind_storage variable = dict_state_table type = RAM_T2P impl = BRAM

  const DictFseMeta dict_meta = dict_meta_stream.read();

ZSTD_encode_sequence_wrapper_dict_load_symbol_loop:
  for (ap_uint<32> pair_i = 0; pair_i < (MAX + 2) / 2; pair_i++) {
#pragma HLS PIPELINE II = 1
    const DictFseSymbolPair<MAX_TABLELOG> pair = dict_symbol_stream.read();
    const ap_uint<32> index = pair_i * 2;
    dict_symbol_tt[index] = pair.value0;
    if (pair.valid1)
      dict_symbol_tt[index + 1] = pair.value1;
  }

ZSTD_encode_sequence_wrapper_dict_load_state_loop:
  for (ap_uint<32> pair_i = 0; pair_i < MAX_TABLE_SIZE / 2; pair_i++) {
#pragma HLS PIPELINE II = 1
    const DictFseStatePair<MAX_TABLELOG> pair = dict_state_stream.read();
    const ap_uint<32> index = pair_i * 2;
    dict_state_table[index] = pair.value0;
    dict_state_table[index + 1] = pair.value1;
  }

  constexpr unsigned WORK_CAPACITY =
      fse_capacity::SequenceTable<MAX, MAX_TABLELOG, MAX_TABLE_SIZE,
                                  MAX_SEQ_NUM, T::width>::value;
  SymbolTransform<MAX_TABLELOG> work_symbol_tt[MAX + 1];
  ap_uint<MAX_TABLELOG + 1> work_state_table[WORK_CAPACITY];

ZSTD_encode_sequence_wrapper_dict_block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<8> mode;
    ap_uint<MAX_TABLELOG + 1> table_log = 0;
    ap_uint<CODE_WIDTH> max_symbol = 0;

    FSE_build_tables<MAX, CODE_WIDTH, WORK_CAPACITY, MAX_TABLELOG, true>(
        primary_normalized_stream, m2_normalized_stream, work_symbol_tt,
        work_state_table, mode, table_log, max_symbol);

    if (mode == set_repeat) {
      ZSTD_encode_sequence_inline<T, MAX, MAX_TABLELOG, MAX_TABLE_SIZE>(
          reverse_stream_in, mode,
          (ap_uint<MAX_TABLELOG + 1>)dict_meta.table_log, dict_symbol_tt,
          dict_state_table, bitstream_out);
    } else {
      ZSTD_encode_sequence_inline<T, MAX, MAX_TABLELOG, WORK_CAPACITY>(
          reverse_stream_in, mode, table_log, work_symbol_tt, work_state_table,
          bitstream_out);
    }
  }
}

template <unsigned int MAX, unsigned char SYMBOL_WIDTH, unsigned MAX_TABLE_SIZE,
          unsigned char MAX_TABLELOG>
void ZSTD_encode_inline(hls::stream<ap_uint<8>> &reverse_stream_in,
                        const ap_uint<MAX_TABLELOG + 1> table_log,
                        SymbolTransform<MAX_TABLELOG> symbol_tt[MAX + 1],
                        ap_uint<MAX_TABLELOG + 1> state_table[MAX_TABLE_SIZE],
                        hls::stream<EncodePack<MAX_TABLELOG>> &bitstream_out) {
#pragma HLS INLINE

  if (table_log == 0) {
    bitstream_out.write(
        EncodePack<MAX_TABLELOG>{(ap_uint<MAX_TABLELOG + 1>)-1, -1});
    return;
  }

  ap_uint<8> max_valid = reverse_stream_in.read();
  const ap_uint<SYMBOL_WIDTH> first_symbol = reverse_stream_in.read();
  const ap_uint<SYMBOL_WIDTH> second_symbol = reverse_stream_in.read();

  ap_uint<MAX_TABLELOG + 1> addr1, addr2;
  if (max_valid & 1) {
    init_state<SYMBOL_WIDTH, MAX_TABLELOG>(symbol_tt, first_symbol, addr1);
    init_state<SYMBOL_WIDTH, MAX_TABLELOG>(symbol_tt, second_symbol, addr2);

    const ap_uint<SYMBOL_WIDTH> symbol = reverse_stream_in.read();
    const SymbolTransform<MAX_TABLELOG> sym = symbol_tt[symbol];
    const ap_uint<MAX_TABLELOG + 1> current_state = state_table[addr1];
    const ap_uint<1> use_extra_bit = current_state >= sym.threshold;
    const ap_uint<MAX_TABLELOG + 1> shifted_base =
        current_state >> sym.baseBits;
    const ap_uint<MAX_TABLELOG + 1> shifted_extra = shifted_base >> 1;
    const ap_uint<MAX_TABLELOG + 1> next_state_val =
        use_extra_bit ? shifted_extra : shifted_base;

    addr1 = next_state_val + sym.deltaFindState;

    const ap_uint<5> length = sym.baseBits + use_extra_bit;
    ap_uint<MAX_TABLELOG + 1> value = 0;
    if (length != 0) {
      value = current_state.range(length - 1, 0);
    }
    bitstream_out.write(EncodePack<MAX_TABLELOG>{value, length});
    max_valid--;
  } else {
    init_state<SYMBOL_WIDTH, MAX_TABLELOG>(symbol_tt, first_symbol, addr2);
    init_state<SYMBOL_WIDTH, MAX_TABLELOG>(symbol_tt, second_symbol, addr1);
  }

  ap_uint<MAX_TABLELOG + 1> active_addr = addr2;
  ap_uint<MAX_TABLELOG + 1> standby_addr = addr1;
ZSTD_encode_inline_fse_loop:
  for (ap_uint<32> i = 2; i < max_valid; i++) {
#pragma HLS PIPELINE II = 1
    const ap_uint<SYMBOL_WIDTH> symbol = reverse_stream_in.read();
    const SymbolTransform<MAX_TABLELOG> sym = symbol_tt[symbol];
    const ap_uint<MAX_TABLELOG + 1> current_state = state_table[active_addr];

    const ap_uint<1> state_below = current_state < sym.threshold;
    const ap_uint<1> use_extra_bit = !state_below;
    const ap_uint<MAX_TABLELOG + 1> shifted_base =
        current_state >> sym.baseBits;
    const ap_uint<MAX_TABLELOG + 1> shifted_extra = shifted_base >> 1;
    const ap_uint<MAX_TABLELOG + 1> next_state_val =
        state_below ? shifted_base : shifted_extra;
    const ap_uint<MAX_TABLELOG + 1> next_addr =
        next_state_val + sym.deltaFindState;

    active_addr = standby_addr;
    standby_addr = next_addr;

    const ap_uint<5> length = sym.baseBits + use_extra_bit;
    ap_uint<FSE_MAX_TABLELOG + 1> value = 0;
    if (length != 0) {
      value = current_state.range(length - 1, 0);
    }
    bitstream_out.write(EncodePack<MAX_TABLELOG>{value, length});
  }

  ap_uint<MAX_TABLELOG + 1> last_state2 = state_table[active_addr];
  ap_uint<MAX_TABLELOG + 1> last_state1 = state_table[standby_addr];
  const ap_uint<MAX_TABLELOG + 1> value2 =
      last_state2 & ((ap_uint<32>(1) << table_log) - 1);
  const ap_uint<MAX_TABLELOG + 1> value1 =
      last_state1 & ((ap_uint<32>(1) << table_log) - 1);

  bitstream_out.write(EncodePack<MAX_TABLELOG>{value2, table_log});
  bitstream_out.write(EncodePack<MAX_TABLELOG>{value1, table_log});
  bitstream_out.write(
      EncodePack<MAX_TABLELOG>{(ap_uint<MAX_TABLELOG + 1>)-1, -1});
}

template <unsigned int MAX, unsigned char SYMBOL_WIDTH, unsigned MAX_TABLE_SIZE,
          unsigned char MAX_TABLELOG>
void ZSTD_encode_wrapper(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<ap_uint<8>> &reverse_stream_in,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &primary_normalized_stream,
    hls::stream<ap_int<MAX_TABLELOG + 2>> &m2_normalized_stream,
    hls::stream<EncodePack<MAX_TABLELOG>> &bitstream_out) {
  static_cast<void>(src_size);

  SymbolTransform<MAX_TABLELOG> symbol_tt[MAX + 1];
  ap_uint<MAX_TABLELOG + 1> state_table[MAX_TABLE_SIZE];
#pragma HLS bind_storage variable = symbol_tt type = RAM_1P impl = LUTRAM
#pragma HLS bind_storage variable = state_table type = RAM_1P impl = BRAM

ZSTD_encode_wrapper_block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<8> mode;
    ap_uint<MAX_TABLELOG + 1> table_log;
    ap_uint<SYMBOL_WIDTH> max_symbol;

    FSE_build_tables<MAX, SYMBOL_WIDTH, MAX_TABLE_SIZE, MAX_TABLELOG, false>(
        primary_normalized_stream, m2_normalized_stream, symbol_tt, state_table,
        mode, table_log, max_symbol);
    static_cast<void>(mode);
    static_cast<void>(max_symbol);

    ZSTD_encode_inline<MAX, SYMBOL_WIDTH, MAX_TABLE_SIZE, MAX_TABLELOG>(
        reverse_stream_in, table_log, symbol_tt, state_table, bitstream_out);
  }
}
