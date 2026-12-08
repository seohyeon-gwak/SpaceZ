#pragma once
#include "fse/fse_bitstream.hpp"
#include "huffman/huf_tables.hpp"
#include "../lz77/lz77.hpp"
#include "../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>
#include <hls_streamofblocks.h>

typedef ap_uint<SEQ_COUNT_WIDTH> ll_counts_t[MaxLL + 1];
typedef ap_uint<SEQ_COUNT_WIDTH> off_counts_t[MaxOff + 1];
typedef ap_uint<SEQ_COUNT_WIDTH> ml_counts_t[MaxML + 1];
typedef SeqPack sequence_buffer_t[MAX_SEQ_NUM];
typedef ap_uint<LITERAL_COUNT_WIDTH> literal_counts_t[HUF_NUM_ELEMENTS];
constexpr unsigned int LITERAL_BUFFER_PACK_BYTES = 8;
constexpr unsigned int LITERAL_BUFFER_PACK_BITS = LITERAL_BUFFER_PACK_BYTES * 8;
constexpr unsigned int LITERAL_BUFFER_PACK_WORDS =
    (MAX_LITERALS_SIZE + LITERAL_BUFFER_PACK_BYTES - 1) /
    LITERAL_BUFFER_PACK_BYTES;
typedef ap_uint<LITERAL_BUFFER_PACK_BITS> literal_buffer_word_t;
typedef literal_buffer_word_t literal_buffer_t[LITERAL_BUFFER_PACK_WORDS];

struct LitBlockContext {
  ap_uint<32> total_count;
  ap_uint<8> max_symbol;
  ap_uint<LITERAL_COUNT_WIDTH> largest_count;
  ap_uint<HUF_NUM_ELEMENTS> count_tag;
  ap_uint<1> first_block_of_file;
  ap_uint<HUF_NUM_ELEMENTS> count_tag1 = 0;
};

template <unsigned MAX> struct CountBlockContext {
  ap_uint<SEQ_COUNT_WIDTH> sequence_count;
  ap_uint<CODE_WIDTH> last_symbol;
  ap_uint<CODE_WIDTH> max_symbol;
  ap_uint<CODE_WIDTH> present_symbols;
  ap_uint<SEQ_COUNT_WIDTH> largest_count;
  ap_uint<MAX + 1> count_tag;
  ap_uint<1> first_block_of_file;
};

static inline bool seg_emit(ap_uint<3> &lane, ap_uint<32> &cur_addr,
                            ap_uint<32> &words_left,
                            literal_buffer_word_t &curw,
                            literal_buffer_word_t &pfw, bool &pf_valid,
                            bool active, ap_uint<8> &out_byte) {
#pragma HLS INLINE
  if (!active)
    return false;
  out_byte = (ap_uint<8>)((curw >> (((ap_uint<6>)lane) << 3)) &
                          (literal_buffer_word_t)0xFF);
  if (lane == 0) {
    curw = pfw;
    cur_addr = cur_addr - 1;
    words_left = words_left - 1;
    lane = 7;
    pf_valid = false;
  } else {
    lane = lane - 1;
  }
  return true;
}

template <typename CountArray, typename SymbolT, unsigned MAX>
void count_sequence_symbols(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<SeqValPack<SymbolT>> &in_symbol_stream,
    hls::stream_of_blocks<CountArray> &count_block_stream,
    hls::stream<CountBlockContext<MAX>> &count_meta_stream_out,
    hls::stream<ap_uint<32>> &block_count_entropy) {
  ap_uint<MAX + 1> count_tag = 0;
  ap_uint<32> file_blocks_left = 0;

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<SEQ_COUNT_WIDTH> sequence_count = 0;
    ap_uint<CODE_WIDTH> max_symbol = 0;
    ap_uint<CODE_WIDTH> present_symbols = 0;
    ap_uint<CODE_WIDTH> last_symbol = 0;
    ap_uint<SEQ_COUNT_WIDTH> largest_count = 0;
    ap_uint<1> first_block_of_file = 0;

    if (file_blocks_left == 0) {
      file_blocks_left = block_count_entropy.read();
      first_block_of_file = 1;
    }
    file_blocks_left--;

    hls::write_lock<CountArray> count_block(count_block_stream);

    ap_uint<CODE_WIDTH> prev_symbol = 0;
    ap_uint<SEQ_COUNT_WIDTH> prev_count = 0;
    ap_uint<1> prev_valid = 0;
    count_tag = 0;

  count_loop:
    for (ap_uint<32> i = 0; i < MAX_SEQ_NUM + 1; i++) {
#pragma HLS PIPELINE II = 1

      SeqValPack<SymbolT> symbol_pack = in_symbol_stream.read();
      SymbolT symbol_value = symbol_pack.value;
      if (symbol_pack.end) {
        break;
      }

      ap_uint<CODE_WIDTH> symbol =
          FSEEncodeTraits<MAX>::template get_code<SymbolT>(symbol_value);
      ap_uint<1> first_occurrence = !count_tag.bit(symbol);
      ap_uint<1> reuse_previous = prev_valid && (symbol == prev_symbol);
      count_tag.bit(symbol) = 1;
      ap_uint<SEQ_COUNT_WIDTH> symbol_count = 0;

      if (first_occurrence) {
        symbol_count = 1;
        present_symbols++;
      } else if (reuse_previous) {
        symbol_count = prev_count + 1;
      } else {
        symbol_count = count_block[symbol] + 1;
      }

      prev_symbol = symbol;
      prev_count = symbol_count;
      prev_valid = 1;

      count_block[symbol] = symbol_count;

      last_symbol = symbol;
      sequence_count++;

      if (symbol_count > largest_count)
        largest_count = symbol_count;

      if (symbol > max_symbol)
        max_symbol = symbol;
    }

    count_meta_stream_out.write(CountBlockContext<MAX>{
        sequence_count, last_symbol, max_symbol, present_symbols, largest_count,
        count_tag, first_block_of_file});
  }
}

template <unsigned MAX>
static inline ap_uint<8>
select_fast_sequence_encoding(ap_uint<SEQ_COUNT_WIDTH> sequence_count,
                              ap_uint<CODE_WIDTH> max_symbol,
                              ap_uint<SEQ_COUNT_WIDTH> most_frequent) {
#pragma HLS INLINE
  typedef FSEDefaultTableTraits<MAX> Defaults;
  const ap_uint<1> default_allowed = max_symbol <= Defaults::default_max;

  if (sequence_count == 0) {
    return set_compressed;
  }

  if (most_frequent == sequence_count) {
    if (default_allowed && sequence_count <= 2) {
      return set_basic;
    }
    return set_rle;
  }

  if (default_allowed) {
    const ap_uint<8> mult = 10 - ZSTD_HLS_SEQUENCE_STRATEGY;
    const ap_uint<8> dynamic_min =
        (((ap_uint<16>)1 << Defaults::default_norm_log) * mult) >> 3;

    if (sequence_count < dynamic_min ||
        most_frequent < (sequence_count >> (Defaults::default_norm_log - 1))) {
      return set_basic;
    }
  }

  return set_compressed;
}

template <unsigned MAX>
static inline ap_uint<8> select_fast_sequence_encoding_dict(
    ap_uint<SEQ_COUNT_WIDTH> sequence_count, ap_uint<CODE_WIDTH> max_symbol,
    ap_uint<SEQ_COUNT_WIDTH> most_frequent, FseRepeatMode &repeat_mode) {
#pragma HLS INLINE
  typedef FSEDefaultTableTraits<MAX> Defaults;
  const ap_uint<1> default_allowed = max_symbol <= Defaults::default_max;

  if (sequence_count == 0)
    return set_compressed;

  if (most_frequent == sequence_count) {
    repeat_mode = FSE_REPEAT_NONE;
    return default_allowed && sequence_count <= 2 ? set_basic : set_rle;
  }

  if (default_allowed) {
    const ap_uint<SEQ_COUNT_WIDTH> static_fse_nbseq_max = 1000;
    if (repeat_mode == FSE_REPEAT_VALID &&
        sequence_count < static_fse_nbseq_max)
      return set_repeat;

    const ap_uint<8> mult = 10 - ZSTD_HLS_SEQUENCE_STRATEGY;
    const ap_uint<8> dynamic_fse_nbseq_min =
        (((ap_uint<16>)1 << Defaults::default_norm_log) * mult) >> 3;
    if (sequence_count < dynamic_fse_nbseq_min ||
        most_frequent < (sequence_count >> (Defaults::default_norm_log - 1))) {
      repeat_mode = FSE_REPEAT_NONE;
      return set_basic;
    }
  }

  repeat_mode = FSE_REPEAT_CHECK;
  return set_compressed;
}

template <typename CountArray, unsigned MAX, unsigned FSELOG>
static inline void emit_count_sequence_body(
    hls::read_lock<CountArray> &count_block,
    const CountBlockContext<MAX> context,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &primary_count_stream_out,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2_count_stream_out) {
#pragma HLS INLINE
  ap_uint<SEQ_COUNT_WIDTH> sequence_count = context.sequence_count;
  ap_uint<CODE_WIDTH> last_symbol = context.last_symbol;
  ap_uint<CODE_WIDTH> max_symbol = context.max_symbol;
  ap_uint<CODE_WIDTH> present_symbols = context.present_symbols;
  ap_uint<SEQ_COUNT_WIDTH> largest_count = context.largest_count;
  ap_uint<MAX + 1> count_tag = context.count_tag;

  ap_uint<8> mode = select_fast_sequence_encoding<MAX>(
      sequence_count, max_symbol, largest_count);
  primary_count_stream_out.write(mode);
  m2_count_stream_out.write(mode);
  primary_count_stream_out.write(last_symbol);
  m2_count_stream_out.write(last_symbol);

  if (mode != set_compressed) {
    return;
  }

  ap_uint<SEQ_COUNT_WIDTH> total_count = sequence_count;
  if (sequence_count != 0 && count_block[last_symbol] > 1) {
    total_count--;
  }

  ap_uint<TABLELOG_WIDTH> table_log = 0;
  if (sequence_count != 0) {
    table_log = FSE_optimalTableLog(FSELOG, total_count, max_symbol, 2);
  }

  primary_count_stream_out.write(total_count);
  m2_count_stream_out.write(total_count);
  primary_count_stream_out.write(max_symbol);
  m2_count_stream_out.write(max_symbol);
  primary_count_stream_out.write(table_log);
  m2_count_stream_out.write(table_log);
  primary_count_stream_out.write(present_symbols);
  m2_count_stream_out.write(present_symbols);

  if (sequence_count != 0) {
  count_write_loop:
    for (ap_uint<32> i = 0; i < max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1
      ap_uint<SEQ_COUNT_WIDTH> count =
          count_tag.bit(i) ? count_block[i] : (ap_uint<SEQ_COUNT_WIDTH>)0;
      if (i == last_symbol && count > 1) {
        count--;
      }
      primary_count_stream_out.write(count);
      m2_count_stream_out.write(count);
    }
  }
}

template <typename CountArray, unsigned MAX, unsigned FSELOG>
static inline void emit_count_sequence_dict_body(
    hls::read_lock<CountArray> &count_block,
    const CountBlockContext<MAX> context, const FseRepeatMode dict_repeat_mode,
    FseRepeatMode &repeat_mode,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &primary_count_stream_out,
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &m2_count_stream_out) {
#pragma HLS INLINE
  {
    if (context.first_block_of_file)
      repeat_mode = dict_repeat_mode;

    const ap_uint<8> mode = select_fast_sequence_encoding_dict<MAX>(
        context.sequence_count, context.max_symbol, context.largest_count,
        repeat_mode);

    primary_count_stream_out.write(mode);
    m2_count_stream_out.write(mode);
    primary_count_stream_out.write(context.last_symbol);
    m2_count_stream_out.write(context.last_symbol);

    if (mode == set_compressed) {
      ap_uint<SEQ_COUNT_WIDTH> total_count = context.sequence_count;
      if (context.sequence_count != 0 && count_block[context.last_symbol] > 1) {
        total_count--;
      }

      ap_uint<TABLELOG_WIDTH> table_log = 0;
      if (context.sequence_count != 0) {
        table_log =
            FSE_optimalTableLog(FSELOG, total_count, context.max_symbol, 2);
      }

      primary_count_stream_out.write(total_count);
      m2_count_stream_out.write(total_count);
      primary_count_stream_out.write(context.max_symbol);
      m2_count_stream_out.write(context.max_symbol);
      primary_count_stream_out.write(table_log);
      m2_count_stream_out.write(table_log);
      primary_count_stream_out.write(context.present_symbols);
      m2_count_stream_out.write(context.present_symbols);

      if (context.sequence_count != 0) {
      count_write_loop_dict:
        for (ap_uint<32> i = 0; i < context.max_symbol + 1; i++) {
#pragma HLS PIPELINE II = 1
          ap_uint<SEQ_COUNT_WIDTH> count = context.count_tag.bit(i)
                                               ? count_block[i]
                                               : (ap_uint<SEQ_COUNT_WIDTH>)0;
          if (i == context.last_symbol && count > 1)
            count--;
          primary_count_stream_out.write(count);
          m2_count_stream_out.write(count);
        }
      }
    }

    if (MAX == MaxOff && repeat_mode == FSE_REPEAT_VALID)
      repeat_mode = FSE_REPEAT_CHECK;
  }
}

void count_literals(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<LiteralPack> &literal_stream_in,
    hls::stream_of_blocks<literal_counts_t> &literal_count_stream,
    hls::stream_of_blocks<literal_buffer_t> &literal_buffer_stream,
    hls::stream<LitBlockContext> &context_stream,
    hls::stream<LiteralPack> &raw_literal_stream_out,
    hls::stream<ap_uint<32>> &block_count_entropy) {

  ap_uint<HUF_NUM_ELEMENTS> count_tag = 0;
  ap_uint<32> file_blocks_left = 0;
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<32> total_size = 0;
    ap_uint<8> max_symbol = 0;
    ap_uint<LITERAL_COUNT_WIDTH> largest_count = 0;

    hls::write_lock<literal_counts_t> literal_count(literal_count_stream);
    count_tag = 0;

    hls::write_lock<literal_buffer_t> literal_buffer(literal_buffer_stream);
    literal_buffer_word_t literal_pack = 0;
    ap_uint<3> literal_pack_lane = 0;
    ap_uint<32> literal_pack_word = 0;

    ap_uint<8> pending_lit = 0;
    ap_uint<LITERAL_COUNT_WIDTH> pending_count = 0;
    ap_uint<1> pending_valid = false;

    ap_uint<1> first_block_of_file = 0;
    if (file_blocks_left == 0) {
      file_blocks_left = block_count_entropy.read();
      first_block_of_file = 1;
    }
    file_blocks_left--;

  literal_read_loop:
    while (1) {
#pragma HLS PIPELINE II = 1
      LiteralPack literal_in = literal_stream_in.read();
      if (literal_in.end)
        break;
      raw_literal_stream_out.write(literal_in);

      ap_uint<8> lit = literal_in.literal;
      ap_uint<LITERAL_COUNT_WIDTH> base_count = 0;
      ap_uint<1> first_occurrence = !count_tag.bit(lit);
      ap_uint<1> reuse_pending = pending_valid && (lit == pending_lit);
      count_tag.bit(lit) = 1;
      ap_uint<6> bit_offset = ((ap_uint<6>)literal_pack_lane) << 3;
      literal_pack |= ((literal_buffer_word_t)lit) << bit_offset;
      if (literal_pack_lane == LITERAL_BUFFER_PACK_BYTES - 1) {
        literal_buffer[literal_pack_word++] = literal_pack;
        literal_pack = 0;
        literal_pack_lane = 0;
      } else {
        literal_pack_lane++;
      }
      total_size++;

      if (!first_occurrence) {
        if (reuse_pending) {
          base_count = pending_count;
        } else {
          base_count = literal_count[lit];
        }
      }
      ap_uint<LITERAL_COUNT_WIDTH> curr_count = base_count + 1;

      if (pending_valid) {
        literal_count[pending_lit] = pending_count;
        if (pending_count > largest_count)
          largest_count = pending_count;
      }

      pending_lit = lit;
      pending_count = curr_count;
      pending_valid = true;

      if (lit > max_symbol)
        max_symbol = lit;
    }

    if (pending_valid) {
      literal_count[pending_lit] = pending_count;
      if (pending_count > largest_count)
        largest_count = pending_count;
    }

    if (literal_pack_lane != 0) {
      literal_buffer[literal_pack_word] = literal_pack;
    }

    raw_literal_stream_out.write(LiteralPack{0, 1});

    context_stream.write(LitBlockContext{total_size, max_symbol, largest_count,
                                         count_tag, first_block_of_file});
  }
}

void buffer_sequences(
    const ap_uint<32> src_size, const ap_uint<32> block_num,
    hls::stream<SeqPack> &in_sequence_stream,
    hls::stream_of_blocks<sequence_buffer_t> &sequence_buffer_stream,
#if ZSTD_MULTI_ENGINE
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_count_stream_out,
    hls::stream<BlockTask> &task_in, hls::stream<BlockTask> &ready_out) {
#else
    hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_count_stream_out) {
#endif

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
#if ZSTD_MULTI_ENGINE
    const BlockTask task = task_in.read();
#endif
    ap_uint<SEQ_COUNT_WIDTH> sequence_count = 0;

    {
      hls::write_lock<sequence_buffer_t> sequence_buffer(
          sequence_buffer_stream);
    sequence_read_loop:
      while (1) {
#pragma HLS PIPELINE II = 1
        SeqPack sequence = in_sequence_stream.read();
        if (sequence.ml_base == (ml_type)-1) {
          break;
        }
        sequence_buffer[sequence_count++] = sequence;
      }
    }

    sequence_count_stream_out.write(sequence_count);
#if ZSTD_MULTI_ENGINE
    ready_out.write(task);
#endif
  }
}

constexpr unsigned int COMPRESS_LITERALS_SIZE_MIN = 63;

static inline ap_uint<8>
select_literal_encoding(ap_uint<32> total_size,
                        ap_uint<LITERAL_COUNT_WIDTH> largest_count) {
#pragma HLS INLINE
  if (total_size <= COMPRESS_LITERALS_SIZE_MIN)
    return set_basic;
  if (largest_count == total_size)
    return set_rle;
  if (largest_count <= ((total_size >> 7) + 4))
    return set_basic;
  return set_compressed;
}

static inline ap_uint<8>
select_literal_encoding_dict(ap_uint<32> total_size,
                             ap_uint<LITERAL_COUNT_WIDTH> largest_count,
                             ap_uint<1> dict_huf_valid) {
#pragma HLS INLINE
  const ap_uint<7> min_literals = dict_huf_valid ? 6 : 64;
  const ap_uint<1> prefer_dict_repeat = dict_huf_valid && total_size <= 1024;
  if (total_size < min_literals)
    return set_basic;
  if (largest_count == total_size)
    return set_rle;
  if (!prefer_dict_repeat && largest_count <= ((total_size >> 7) + 4))
    return set_basic;
  return set_compressed;
}

static inline void
reverse_sequences_body(hls::read_lock<sequence_buffer_t> &sequence_buffer,
                       ap_uint<SEQ_COUNT_WIDTH> sequence_count,
                       hls::stream<SeqValPack<lit_type>> &reverse_ll_out,
                       hls::stream<SeqValPack<off_type>> &reverse_off_out,
                       hls::stream<SeqValPack<ml_type>> &reverse_ml_out,
                       hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &total_count_out) {
#pragma HLS INLINE
  total_count_out.write(sequence_count);

  if (sequence_count) {
  reverse_stream_loop:
    for (ap_uint<32> i = 0; i < sequence_count; i++) {
#pragma HLS PIPELINE II = 1
      SeqPack sequence = sequence_buffer[sequence_count - 1 - i];
      reverse_ll_out.write(SeqValPack<lit_type>{sequence.lit_length, 0});
      reverse_off_out.write(SeqValPack<off_type>{sequence.off_base, 0});
      reverse_ml_out.write(SeqValPack<ml_type>{sequence.ml_base, 0});
    }
    reverse_ll_out.write(SeqValPack<lit_type>{0, 1});
    reverse_off_out.write(SeqValPack<off_type>{0, 1});
    reverse_ml_out.write(SeqValPack<ml_type>{0, 1});
  }
}

static inline void replay_literal_buffer(
    hls::read_lock<literal_buffer_t> &literal_buffer, ap_uint<32> total_size,
    ap_uint<8> lit_mode, hls::stream<LiteralPack> &reverse_stream_out1,
    hls::stream<LiteralPack> &reverse_stream_out2,
    hls::stream<LiteralPack> &reverse_stream_out3,
    hls::stream<LiteralPack> &reverse_stream_out4) {
#pragma HLS INLINE
  if (lit_mode == set_compressed) {
    ap_uint<1> single_stream = total_size < 256;
    ap_uint<32> segment_size = (total_size + 3) >> 2;
    ap_uint<32> seg1_size = 0;
    ap_uint<32> seg2_size = 0;
    ap_uint<32> seg3_size = 0;
    ap_uint<32> seg4_size = 0;

    if (single_stream) {
      segment_size = total_size;
      seg1_size = total_size;
    } else {
      seg1_size = segment_size;
      seg2_size = segment_size;
      seg3_size = segment_size;
      seg4_size = total_size - 3 * segment_size;
    }
    ap_uint<32> seg2_start = seg1_size;
    ap_uint<32> seg3_start = seg1_size + seg2_size;
    ap_uint<32> seg4_start = seg3_start + seg3_size;

    ap_uint<32> seg_start_a[4];
    ap_uint<32> seg_len_a[4];
    seg_start_a[0] = 0;
    seg_len_a[0] = seg1_size;
    seg_start_a[1] = seg2_start;
    seg_len_a[1] = seg2_size;
    seg_start_a[2] = seg3_start;
    seg_len_a[2] = seg3_size;
    seg_start_a[3] = seg4_start;
    seg_len_a[3] = seg4_size;
#pragma HLS ARRAY_PARTITION variable = seg_start_a complete
#pragma HLS ARRAY_PARTITION variable = seg_len_a complete

    ap_uint<32> cur_addr[4];
    ap_uint<32> words_left[4];
    ap_uint<3> lane[4];
    literal_buffer_word_t curw[4];
    literal_buffer_word_t pfw[4];
    bool pf_valid[4];
#pragma HLS ARRAY_PARTITION variable = cur_addr complete
#pragma HLS ARRAY_PARTITION variable = words_left complete
#pragma HLS ARRAY_PARTITION variable = lane complete
#pragma HLS ARRAY_PARTITION variable = curw complete
#pragma HLS ARRAY_PARTITION variable = pfw complete
#pragma HLS ARRAY_PARTITION variable = pf_valid complete

  seg_setup_loop:
    for (int s = 0; s < 4; s++) {
      ap_uint<32> first_idx = seg_start_a[s] + seg_len_a[s] - 1;
      ap_uint<32> start_word = seg_start_a[s] >> 3;
      pf_valid[s] = false;
      if (seg_len_a[s] != 0) {
        cur_addr[s] = first_idx >> 3;
        lane[s] = (ap_uint<3>)(first_idx & 0x7);
        words_left[s] =
            (first_idx >> 3) - start_word;
        curw[s] = literal_buffer[cur_addr[s]];
        if (words_left[s] != 0) {
          pfw[s] = literal_buffer[cur_addr[s] - 1];
          pf_valid[s] = true;
        }
      } else {
        cur_addr[s] = 0;
        lane[s] = 0;
        words_left[s] = 0;
      }
    }

  literal_bitstream_4x_loop:
    for (ap_uint<32> i = 0; i < segment_size; i++) {
#pragma HLS PIPELINE II = 1
      bool need0 = (i < seg_len_a[0]) && !pf_valid[0] && (words_left[0] != 0);
      bool need1 = (i < seg_len_a[1]) && !pf_valid[1] && (words_left[1] != 0);
      bool need2 = (i < seg_len_a[2]) && !pf_valid[2] && (words_left[2] != 0);
      bool need3 = (i < seg_len_a[3]) && !pf_valid[3] && (words_left[3] != 0);
      int g = need0 ? 0 : need1 ? 1 : need2 ? 2 : need3 ? 3 : -1;
      if (g >= 0) {
        pfw[g] = literal_buffer[cur_addr[g] - 1];
        pf_valid[g] = true;
      }

      ap_uint<8> b;
      if (seg_emit(lane[0], cur_addr[0], words_left[0], curw[0], pfw[0],
                   pf_valid[0], i < seg_len_a[0], b))
        reverse_stream_out1.write(LiteralPack{b, 0});
      if (seg_emit(lane[1], cur_addr[1], words_left[1], curw[1], pfw[1],
                   pf_valid[1], i < seg_len_a[1], b))
        reverse_stream_out2.write(LiteralPack{b, 0});
      if (seg_emit(lane[2], cur_addr[2], words_left[2], curw[2], pfw[2],
                   pf_valid[2], i < seg_len_a[2], b))
        reverse_stream_out3.write(LiteralPack{b, 0});
      if (seg_emit(lane[3], cur_addr[3], words_left[3], curw[3], pfw[3],
                   pf_valid[3], i < seg_len_a[3], b))
        reverse_stream_out4.write(LiteralPack{b, 0});
    }
  }
  reverse_stream_out1.write(LiteralPack{0, 1});
  reverse_stream_out2.write(LiteralPack{0, 1});
  reverse_stream_out3.write(LiteralPack{0, 1});
  reverse_stream_out4.write(LiteralPack{0, 1});
}

static inline void reverse_literals_body(
    hls::read_lock<literal_counts_t> &literal_count,
    hls::read_lock<literal_buffer_t> &literal_buffer, LitBlockContext context,
#if ZSTD_ENABLE_DICTIONARY
    const ap_uint<1> dict_huf_valid,
#endif
    hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &count_stream_out,
    hls::stream<LiteralPack> &reverse_stream_out1,
    hls::stream<LiteralPack> &reverse_stream_out2,
    hls::stream<LiteralPack> &reverse_stream_out3,
    hls::stream<LiteralPack> &reverse_stream_out4,
    hls::stream<ap_uint<8>> &mode_stream_out,
    hls::stream<ap_uint<1>> &first_block_stream,
    hls::stream<ap_uint<32>> &size_stream_out) {
#pragma HLS INLINE
  {
    ap_uint<32> total_size = context.total_count;
    ap_uint<8> max_symbol = context.max_symbol;
    ap_uint<LITERAL_COUNT_WIDTH> largest_count = context.largest_count;
    ap_uint<HUF_NUM_ELEMENTS> count_tag = context.count_tag;
    ap_uint<1> first_block_of_file = context.first_block_of_file;

    first_block_stream.write(first_block_of_file);
#if ZSTD_ENABLE_DICTIONARY
    ap_uint<8> lit_mode =
        select_literal_encoding_dict(total_size, largest_count, dict_huf_valid);
#else
    ap_uint<8> lit_mode = select_literal_encoding(total_size, largest_count);
#endif
    mode_stream_out.write(lit_mode);

    if (lit_mode != set_compressed) {
      count_stream_out.write(0);
    } else {
      {
        ap_uint<32> huf_table_log =
            FSE_optimalTableLog(LitHufLog, total_size, max_symbol, 1);
        ap_uint<9> max_symbols = ((ap_uint<9>)max_symbol) + 1;

        count_stream_out.write(huf_table_log);
        count_stream_out.write((ap_uint<LITERAL_COUNT_WIDTH>)max_symbols);
        count_stream_out.write(largest_count);

      count_write_loop:
        for (ap_uint<9> i = 0; i < max_symbols; i++) {
#pragma HLS PIPELINE II = 1
          count_stream_out.write(count_tag.bit(i)
                                     ? literal_count[i]
                                     : (ap_uint<LITERAL_COUNT_WIDTH>)0);
        }
      }

    }
    replay_literal_buffer(literal_buffer, total_size, lit_mode,
                          reverse_stream_out1, reverse_stream_out2,
                          reverse_stream_out3, reverse_stream_out4);
    size_stream_out.write(total_size);
  }
}
