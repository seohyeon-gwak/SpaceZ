#pragma once
#include "huffman_table4x.hpp"
#if ZSTD_ENABLE_DICTIONARY
void huf_canonize_dict_4x(const ap_uint<32> src_size, const ap_uint<32> block_num,
                          hls::stream<HufRepeatMode> &dict_huf_repeat_mode_stream,
                          hls::stream<HufTablePair> &dict_huf_stream,
#if ZSTD_MULTI_ENGINE
                          hls::stream<ap_uint<8>> &huf_ctx_stream,
#endif
                          hls::stream<ap_uint<1>> &first_block_stream,
                          hls::stream<ap_uint<1>> &meta_first_block_stream,
                          hls::stream<HufNode> &sorted_node_stream,
                          hls::stream<ap_uint<9>> &trucated_stream,
                          hls::stream<HufLengths4> &symbol_bits_encode_stream,
                          hls::stream<HufLengths4> &symbol_bits_write_stream,
                          hls::stream<ap_uint<8>> &weights_reverse_stream,
                          hls::stream<ap_uint<2>> &repeat_flag_stream,
                          hls::stream<ap_uint<2>> &codeword_repeat_flag_stream) {
  ap_uint<40> symbol_rank[4][HUF_NUM_ELEMENTS / 4];
#pragma HLS ARRAY_PARTITION variable = symbol_rank complete dim = 1
#pragma HLS BIND_STORAGE variable = symbol_rank type = RAM_S2P impl = LUTRAM latency = 1
  ap_uint<LITERAL_COUNT_WIDTH + 4> sorted_data[4][HUF_NUM_ELEMENTS / 4];
#pragma HLS ARRAY_PARTITION variable = sorted_data complete dim = 1
#pragma HLS BIND_STORAGE variable = sorted_data type = RAM_S2P impl = LUTRAM latency = 1
  ap_uint<16> prev_packed[HUF_REPEAT_CONTEXTS][HUF_NUM_ELEMENTS / 4];
#pragma HLS BIND_STORAGE variable = prev_packed type = RAM_S2P impl = LUTRAM latency = 1
  ap_uint<8> prev_max_symbol[HUF_REPEAT_CONTEXTS];
  ap_uint<1> prev_valid[HUF_REPEAT_CONTEXTS];
  ap_uint<1> prev_is_dict[HUF_REPEAT_CONTEXTS];
  ap_uint<8> dict_lengths[HUF_NUM_ELEMENTS / 2];
#pragma HLS BIND_STORAGE variable = dict_lengths type = RAM_S2P impl = BRAM latency = 1
  ap_uint<8> dict_max_symbol = 0;
load_dictionary_lengths:
  for (ap_uint<8> i = 0; i < HUF_NUM_ELEMENTS / 2; ++i) {
#pragma HLS PIPELINE II = 1
    const HufTablePair pair = dict_huf_stream.read();
    ap_uint<8> word = 0;
    word.range(3, 0) = pair.entry0.length;
    word.range(7, 4) = pair.entry1.length;
    dict_lengths[i] = word;
    if (pair.entry0.length != 0)
      dict_max_symbol = ap_uint<8>(i << 1);
    if (pair.entry1.length != 0)
      dict_max_symbol = ap_uint<8>((i << 1) + 1);
  }
  const HufRepeatMode dict_huf_repeat_mode = dict_huf_repeat_mode_stream.read();
  const ap_uint<1> dict_huf_available = dict_huf_repeat_mode != HUF_REPEAT_NONE;

init_rank_map:
  for (unsigned row = 0; row < HUF_NUM_ELEMENTS / 4; ++row) {
#pragma HLS PIPELINE II = 1
    for (unsigned bank = 0; bank < 4; ++bank) {
#pragma HLS UNROLL
      symbol_rank[bank][row] = 0;
    }
  }
  for (unsigned c = 0; c < HUF_REPEAT_CONTEXTS; ++c) {
#pragma HLS UNROLL
    prev_valid[c] = 0;
    prev_is_dict[c] = 0;
    prev_max_symbol[c] = 0;
  }

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
#if ZSTD_MULTI_ENGINE
    const HufRepeatCtx ctx = (HufRepeatCtx)huf_ctx_stream.read();
#else
    const HufRepeatCtx ctx = 0;
#endif

    const ap_uint<1> first_block_of_file = first_block_stream.read();
    meta_first_block_stream.write(first_block_of_file);
    if (first_block_of_file) {
      prev_valid[ctx] = dict_huf_available;
      prev_is_dict[ctx] = dict_huf_available;
      prev_max_symbol[ctx] = dict_max_symbol;
    }

    HufNode sorted_header = sorted_node_stream.read();
    ap_uint<9> non_zero_count = sorted_header.count;

    if (non_zero_count == 0) {
      repeat_flag_stream.write(HUF_TABLE_SEL_NEW);
      symbol_bits_write_stream.write(HufLengths4{0, 0});
      continue;
    }

    const ap_uint<32> block_tag = block_i + 1;
    const ap_uint<8> ctx_prev_max_symbol = prev_max_symbol[ctx];
    const ap_uint<1> ctx_prev_valid = prev_valid[ctx];
    const ap_uint<1> repeat_uses_dict = prev_is_dict[ctx];
    ap_uint<8> max_symbol = 0;
    ap_uint<8> max_symbol_rank = 0;
    ap_uint<32> total_size = 0;
  init_sorted:
    for (ap_uint<9> i = 0; i < non_zero_count; i++) {
#pragma HLS PIPELINE II = 1
      HufNode node = sorted_node_stream.read();
      ap_uint<40> entry = 0;
      entry.range(39, 8) = block_tag;
      entry.range(7, 0) = ap_uint<8>(i);
      symbol_rank[node.symbol & 3][node.symbol >> 2] = entry;
      ap_uint<4> old_length = 0;
      if (ctx_prev_valid && node.symbol <= ctx_prev_max_symbol) {
        if (repeat_uses_dict) {
          const ap_uint<8> packed = dict_lengths[node.symbol >> 1];
          old_length = packed >> (ap_uint<3>(node.symbol & 1) << 2);
        } else {
          const ap_uint<16> packed = prev_packed[ctx][node.symbol >> 2];
          old_length = packed >> (ap_uint<4>(node.symbol & 3) << 2);
        }
      }
      ap_uint<LITERAL_COUNT_WIDTH + 4> record = 0;
      record.range(LITERAL_COUNT_WIDTH - 1, 0) = node.count;
      record.range(LITERAL_COUNT_WIDTH + 3, LITERAL_COUNT_WIDTH) = old_length;
      sorted_data[i & 3][i >> 2] = record;
      if (node.symbol >= max_symbol) {
        max_symbol = node.symbol;
        max_symbol_rank = i;
      }
      total_size += node.count;
    }

    ap_uint<5> max_symbol_length = 0;
    ap_uint<32> new_bits_total = 0;
    ap_uint<32> old_bits_total = 0;

    ap_uint<9> weight_hist[16];
#pragma HLS ARRAY_PARTITION variable = weight_hist complete
    weight_hist[0] = 0;
    ap_uint<24> ent_neg_q8 = 0;

    ap_uint<1> repeat_ok = ctx_prev_valid;
    ap_uint<9> max_length = trucated_stream.read();
    ap_uint<9> rank_begin[LitHufLog + 1], rank_end[LitHufLog + 1];
#pragma HLS ARRAY_PARTITION variable = rank_begin complete
#pragma HLS ARRAY_PARTITION variable = rank_end complete
    for (unsigned l = 0; l <= LitHufLog; ++l) {
#pragma HLS UNROLL
      rank_begin[l] = rank_end[l] = 0;
    }
    ap_uint<9> rank = 0;
  read_length_intervals:
    for (ap_int<5> length = max_length; length >= 0; --length) {
#pragma HLS PIPELINE II = 1
      const ap_uint<9> count = trucated_stream.read();
      rank_begin[length] = rank;
      rank += count;
      rank_end[length] = rank;
      if (length > 0) {
        weight_hist[length] = count;
        ent_neg_q8 += (ap_uint<24>)count * HUF_WEIGHT_LOG2_Q8[count];
      }
    }
    ap_uint<32> new_partial[4] = {}, old_partial[4] = {};
    ap_uint<1> valid_partial[4];
#pragma HLS ARRAY_PARTITION variable = new_partial complete
#pragma HLS ARRAY_PARTITION variable = old_partial complete
#pragma HLS ARRAY_PARTITION variable = valid_partial complete
    max_symbol_length = huf_length_from_rank_4x(max_symbol_rank, rank_begin, rank_end);
    for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
      valid_partial[lane] = repeat_ok;
      new_partial[lane] = old_partial[lane] = 0;
    }
  symbol_length_4x:
    for (ap_uint<7> group = 0; group < (non_zero_count + 3) / 4; ++group) {
#pragma HLS PIPELINE II = 1
      const ap_uint<9> base = ap_uint<9>(group) << 2;
      for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
        const ap_uint<9> i = base + lane;
        if (i < non_zero_count) {
          const ap_uint<4> length =
              huf_length_from_rank_4x(ap_uint<8>(i), rank_begin, rank_end);
          const ap_uint<LITERAL_COUNT_WIDTH + 4> record = sorted_data[lane][group];
          const ap_uint<LITERAL_COUNT_WIDTH> count =
              record.range(LITERAL_COUNT_WIDTH - 1, 0);
          const ap_uint<4> old =
              record.range(LITERAL_COUNT_WIDTH + 3, LITERAL_COUNT_WIDTH);
          new_partial[lane] += (ap_uint<32>)count * length;
          old_partial[lane] += (ap_uint<32>)count * old;
          valid_partial[lane] &= old != 0;
        }
      }
    }
    for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
      new_bits_total += new_partial[lane];
      old_bits_total += old_partial[lane];
      repeat_ok &= valid_partial[lane];
    }

    ap_uint<16> raw_h_size_upper = 1 + (((ap_uint<16>)max_symbol + 1) >> 1);
    ap_uint<16> repeat_budget = 0;
    ap_uint<9> zero_cnt = (ap_uint<9>)((ap_uint<9>)max_symbol + 1 - non_zero_count);
    ap_uint<9> mbin = weight_hist[max_symbol_length];
    ap_uint<9> mbin_dec = (mbin == 0) ? (ap_uint<9>)0 : (ap_uint<9>)(mbin - 1);
    ap_int<26> ent_neg =
        (ap_int<26>)ent_neg_q8 +
        (ap_int<26>)((ap_uint<24>)zero_cnt * HUF_WEIGHT_LOG2_Q8[zero_cnt]) +
        (ap_int<26>)((ap_uint<24>)mbin_dec * HUF_WEIGHT_LOG2_Q8[mbin_dec]) -
        (ap_int<26>)((ap_uint<24>)mbin * HUF_WEIGHT_LOG2_Q8[mbin]);
    ap_int<26> ent_pos =
        (ap_int<26>)((ap_uint<24>)max_symbol * HUF_WEIGHT_LOG2_Q8[max_symbol]);
    ap_int<26> ent_q8 = ent_pos - ent_neg;
    if (ent_q8 < 0)
      ent_q8 = 0;
    ap_uint<16> h_size_est =
        (ap_uint<16>)(((ap_uint<26>)ent_q8 + ((1 << 11) - 1)) >> 11) +
        HUF_REPEAT_HEADER_OVERHEAD_BYTES;
    if (h_size_est < 2)
      h_size_est = 2;
    repeat_budget = h_size_est;
    if (repeat_budget > raw_h_size_upper)
      repeat_budget = raw_h_size_upper;

    const ap_uint<1> single_stream = total_size < 256;
    const ap_uint<4> stream_end_upper = single_stream ? 1 : 4;
    const ap_uint<4> jump_table_bytes = single_stream ? 0 : 6;

    ap_uint<32> repeat_payload_upper =
        ((old_bits_total + 7) >> 3) + stream_end_upper + jump_table_bytes;
    const ap_uint<1> prefer_dict_repeat = repeat_uses_dict &&
                                          dict_huf_repeat_mode == HUF_REPEAT_VALID &&
                                          total_size <= 1024;
    ap_uint<1> use_repeat =
        repeat_ok && (repeat_payload_upper < total_size) &&
        (prefer_dict_repeat ||
         (old_bits_total <= new_bits_total + ((ap_uint<32>)repeat_budget << 3)) ||
         ((ap_uint<32>)repeat_budget + 12 >= total_size));

    ap_uint<16> h_content_upper =
        (max_symbol <= 128) ? (ap_uint<16>)(((ap_uint<16>)max_symbol + 1) >> 1)
                            : (ap_uint<16>)127;
    ap_uint<32> payload_upper = (ap_uint<32>)h_content_upper + 1 + jump_table_bytes +
                                ((new_bits_total + 7) >> 3) + stream_end_upper;
    ap_uint<1> force_raw = (!use_repeat) && (payload_upper >= total_size);

    ap_uint<2> table_sel = use_repeat  ? (ap_uint<2>)HUF_TABLE_SEL_REPEAT
                           : force_raw ? (ap_uint<2>)HUF_TABLE_SEL_RAW
                                       : (ap_uint<2>)HUF_TABLE_SEL_NEW;
    repeat_flag_stream.write(table_sel);
    codeword_repeat_flag_stream.write(use_repeat && repeat_uses_dict
                                          ? ap_uint<2>(HUF_TABLE_SEL_DICT_REPEAT)
                                          : table_sel);

    if (use_repeat || force_raw) {
      symbol_bits_write_stream.write(HufLengths4{0, 0});

      continue;
    }

    prev_max_symbol[ctx] = max_symbol;
    prev_valid[ctx] = 1;
    prev_is_dict[ctx] = 0;

    symbol_bits_write_stream.write(HufLengths4{0, max_length});
    symbol_bits_encode_stream.write(HufLengths4{0, max_symbol});
    symbol_bits_write_stream.write(HufLengths4{0, max_symbol});
  symbits_write_4x:
    for (ap_uint<7> group = 0; group < (ap_uint<9>(max_symbol) + 4) / 4; ++group) {
#pragma HLS PIPELINE II = 1
      const ap_uint<9> base = ap_uint<9>(group) << 2;
      HufLengths4 packet{0, 0};
      for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
        const ap_uint<9> i = base + lane;
        if (i <= max_symbol) {
          const ap_uint<4> bits = huf_length_from_entry_4x(
              symbol_rank[lane][group], block_tag, rank_begin, rank_end);
          packet.bits.range(4 * lane + 3, 4 * lane) = bits;
        }
      }
      prev_packed[ctx][group] = packet.bits;
      symbol_bits_encode_stream.write(packet);
      if (base < max_symbol)
        symbol_bits_write_stream.write(packet);
    }
    weights_reverse_stream.write(max_symbol);
  weight_reverse_write:
    for (ap_uint<9> i = 0; i < max_symbol; i++) {
#pragma HLS PIPELINE II = 1
      const ap_uint<8> symbol = max_symbol - 1 - i;
      const ap_uint<HUF_SYMBOL_WIDTH> symbit = huf_length_from_entry_4x(
          symbol_rank[symbol & 3][symbol >> 2], block_tag, rank_begin, rank_end);
      ap_uint<HUF_SYMBOL_WIDTH> weight =
          (symbit == 0) ? (ap_uint<HUF_SYMBOL_WIDTH>)0
                        : (ap_uint<HUF_SYMBOL_WIDTH>)(max_length + 1 - symbit);
      weights_reverse_stream.write(weight);
    }
  }
}

void huf_codeword_dict_4x(ap_uint<32> blocks,
#if ZSTD_MULTI_ENGINE
                          hls::stream<ap_uint<8>> &contexts,
#endif
                          hls::stream<ap_uint<9>> &hist, hls::stream<ap_uint<2>> &modes,
                          hls::stream<HufLengths4> &lengths,
                          hls::stream<HufTableWord4> &t0,
                          hls::stream<HufTableWord4> &t1,
                          hls::stream<HufTableWord4> &t2,
                          hls::stream<HufTableWord4> &t3) {
#pragma HLS INLINE off
  ap_uint<9> rank[LitHufLog + 1];
#pragma HLS ARRAY_PARTITION variable = rank complete
  for (ap_uint<32> b = 0; b < blocks; ++b) {
#if ZSTD_MULTI_ENGINE
    const HufRepeatCtx ctx = HufRepeatCtx(contexts.read());
#else
    const HufRepeatCtx ctx = 0;
#endif
    const ap_uint<9> max_length = hist.read();
    if (max_length == 0) {
      const auto control = huf_table4_control(HUF_TABLE_RAW, 0);
      t0.write(control);
      t1.write(control);
      t2.write(control);
      t3.write(control);
      continue;
    }
    for (unsigned l = 0; l <= LitHufLog; ++l) {
#pragma HLS UNROLL
      rank[l] = 0;
    }
    ap_uint<9> first = 0;
  table4_first_codes:
    for (ap_int<5> l = max_length; l > 0; --l) {
#pragma HLS PIPELINE II = 1
      rank[l] = first;
      first += hist.read();
      first >>= 1;
    }
    const ap_uint<2> mode = modes.read();
    if (mode != HUF_TABLE_SEL_NEW) {
      const auto control =
          huf_table4_control(mode == HUF_TABLE_SEL_DICT_REPEAT ? HUF_TABLE_DICT_REPEAT
                             : mode == HUF_TABLE_SEL_REPEAT    ? HUF_TABLE_REPEAT
                                                               : HUF_TABLE_RAW,
                             mode == HUF_TABLE_SEL_REPEAT ? ctx : HufRepeatCtx(0));
      t0.write(control);
      t1.write(control);
      t2.write(control);
      t3.write(control);
      continue;
    }
    const ap_uint<9> last = lengths.read().meta;
    const auto control = huf_table4_control(last, ctx);
    t0.write(control);
    t1.write(control);
    t2.write(control);
    t3.write(control);
  table4_codewords:
    for (ap_uint<9> base = 0; base < last + 1; base += 4) {
#pragma HLS PIPELINE II = 1
      const HufLengths4 pack = lengths.read();
      ap_uint<4> len[4];
#pragma HLS ARRAY_PARTITION variable = len complete
      for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
        len[lane] =
            base + lane <= last ? ap_uint<4>(pack.bits >> (4 * lane)) : ap_uint<4>(0);
      }
      HufTableWord4 word = 0;
      for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
        ap_uint<3> preceding = 0;
        for (unsigned j = 0; j < lane; ++j) {
#pragma HLS UNROLL
          preceding += len[j] == len[lane] ? 1 : 0;
        }
        const ap_uint<9> code =
            len[lane] != 0 ? ap_uint<9>(rank[len[lane]] + preceding) : ap_uint<9>(0);
        word.range(13 * lane + 8, 13 * lane) = code;
        word.range(13 * lane + 12, 13 * lane + 9) = len[lane];
      }
      for (unsigned l = 1; l <= LitHufLog; ++l) {
#pragma HLS UNROLL
        ap_uint<3> increment = 0;
        for (unsigned lane = 0; lane < 4; ++lane) {
#pragma HLS UNROLL
          increment += len[lane] == l ? 1 : 0;
        }
        rank[l] += increment;
      }
      t0.write(word);
      t1.write(word);
      t2.write(word);
      t3.write(word);
    }
  }
}

void huf_encode_dict_table4x_2x(ap_uint<32> blocks,
                                hls::stream<HufTablePair> &dict_tables,
                                hls::stream<HufTableWord4> &tables,
                                hls::stream<HufLiteralPair> &literals,
                                hls::stream<HufBitstreamPair> &out) {
#pragma HLS INLINE off
  HufTablePack dict_table[HUF_NUM_ELEMENTS];
#pragma HLS aggregate variable = dict_table compact = bit
#pragma HLS BIND_STORAGE variable = dict_table type = RAM_T2P impl = BRAM
load_dictionary_codes:
  for (ap_uint<8> i = 0; i < HUF_NUM_ELEMENTS / 2; ++i) {
#pragma HLS PIPELINE II = 1
    const HufTablePair pair = dict_tables.read();
    dict_table[2 * i] = pair.entry0;
    dict_table[2 * i + 1] = pair.entry1;
  }
  HufTableWord4 table[HUF_REPEAT_CONTEXTS][HUF_NUM_ELEMENTS / 4];
#pragma HLS BIND_STORAGE variable = table type = RAM_T2P impl = BRAM
  for (ap_uint<32> b = 0; b < blocks; ++b) {
    const HufTableWord4 control = tables.read();
    const ap_uint<9> mode = control.range(8, 0);
    const HufRepeatCtx ctx = HufRepeatCtx(control.range(12, 9));
    const bool raw = mode == HUF_TABLE_RAW;
    const bool dict = mode == HUF_TABLE_DICT_REPEAT;
    if (!raw && !dict && mode != HUF_TABLE_REPEAT) {
    table4_load:
      for (ap_uint<9> i = 0; i < (mode + 4) / 4; ++i) {
#pragma HLS PIPELINE II = 1
        table[ctx][i] = tables.read();
      }
    }
  table4_encode_pairs:
    while (true) {
#pragma HLS PIPELINE II = 1
      const HufLiteralPair p = literals.read();
      if (p.end) {
        out.write(HufBitstreamPair{0, 0, 1, raw});
        break;
      }
      const ap_uint<8> a = p.bytes.range(7, 0), b = p.bytes.range(15, 8);
      HufTablePack c0{0, 0}, c1{0, 0};
      if (raw) {
        c0 = HufTablePack{a, 8};
        if (p.count == 2)
          c1 = HufTablePack{b, 8};
      } else if (dict) {
        c0 = dict_table[a];
        if (p.count == 2)
          c1 = dict_table[b];
      } else {
        const ap_uint<13> v0 = table[ctx][a >> 2] >> (ap_uint<6>(a & 3) * 13);
        c0 = HufTablePack{v0.range(8, 0), v0.range(12, 9)};
        if (p.count == 2) {
          const ap_uint<13> v1 = table[ctx][b >> 2] >> (ap_uint<6>(b & 3) * 13);
          c1 = HufTablePack{v1.range(8, 0), v1.range(12, 9)};
        }
      }
      const ap_uint<HUF_PAIR_BITS> mask0 = (ap_uint<HUF_PAIR_BITS>(1) << c0.length) - 1;
      const ap_uint<HUF_PAIR_BITS> mask1 = (ap_uint<HUF_PAIR_BITS>(1) << c1.length) - 1;
      const ap_uint<HUF_PAIR_BITS> bits =
          (ap_uint<HUF_PAIR_BITS>(c0.code) & mask0) |
          ((ap_uint<HUF_PAIR_BITS>(c1.code) & mask1) << c0.length);
      out.write(HufBitstreamPair{bits, ap_uint<5>(c0.length) + c1.length, 0, raw});
    }
  }
}

#endif
