#pragma once
#include "huf_tables.hpp"
#include "../fse/fse_tables.hpp"
#include <ap_int.h>
#include <hls_stream.h>

#define MAX_FSE_TABLELOG_FOR_HUFF_HEADER 6
constexpr unsigned int MAX_FSE_TABLESIZE_FOR_HUFF_HEADER =
    (1 << MAX_FSE_TABLELOG_FOR_HUFF_HEADER);

constexpr unsigned int HUF_TABLE_DICT_REPEAT = 0x1FD;
constexpr unsigned int HUF_TABLE_REPEAT = 0x1FE;
constexpr unsigned int HUF_TABLE_RAW = 0x1FF;
static_assert(HUF_REPEAT_CONTEXTS <= 16,
              "Huffman repeat supports at most 16 contexts");

void huf_table_hist(const ap_uint<32> src_size, const ap_uint<32> block_num,
                    hls::stream<ap_uint<9>> &symbol_bits_stream,
                    hls::stream<ap_uint<HUF_COUNT_WIDTH>> &primary_count_stream,
                    hls::stream<ap_uint<HUF_COUNT_WIDTH>> &m2_count_stream,
                    hls::stream<ap_uint<9>> &raw_weight_stream) {
  ap_uint<9> weight_count[LitHufLog + 1];

init_count:
  for (ap_uint<4> i = 0; i < LitHufLog + 1; i++) {
#pragma HLS PIPELINE II = 1
    weight_count[i] = 0;
  }

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<4> max_weight = 0;
    ap_uint<TABLELOG_WIDTH> huf_table_log = symbol_bits_stream.read();
    if (huf_table_log == 0) {
      raw_weight_stream.write(0);
      raw_weight_stream.write(0);
    no_compress_count_write:
      for (ap_uint<3> i = 0; i < 4; i++) {
#pragma HLS PIPELINE II = 1
        primary_count_stream.write(0);
        m2_count_stream.write(0);
      }
      continue;
    }

    ap_uint<HUF_COUNT_WIDTH> max_symbol = symbol_bits_stream.read();
    raw_weight_stream.write((ap_uint<9>)max_symbol);

    ap_uint<HUF_SYMBOL_WIDTH> present_symbols = 0;

  weight_hist:
    for (ap_uint<9> i = 0; i < max_symbol; i++) {
#pragma HLS PIPELINE II = 1
      ap_uint<HUF_SYMBOL_WIDTH> length = symbol_bits_stream.read();
      ap_uint<HUF_SYMBOL_WIDTH> weight =
          length > 0 ? (ap_uint<HUF_SYMBOL_WIDTH>)(huf_table_log + 1 - length)
                     : length;
      raw_weight_stream.write((ap_uint<9>)weight);
      max_weight = weight > max_weight ? weight : max_weight;
      ap_uint<SEQ_COUNT_WIDTH> count = weight_count[weight] + 1;

      if (count == 1)
        present_symbols++;

      weight_count[weight] = count;
    }

    raw_weight_stream.write((ap_uint<9>)(present_symbols < 2 ? 1 : 0));

    ap_uint<4> fse_table_log = FSE_optimalTableLog(
        MAX_FSE_TABLELOG_FOR_HUFF_HEADER, max_symbol, max_weight, 2);

    primary_count_stream.write(max_symbol);
    m2_count_stream.write(max_symbol);
    primary_count_stream.write(max_weight);
    m2_count_stream.write(max_weight);
    primary_count_stream.write(fse_table_log);
    m2_count_stream.write(fse_table_log);
    primary_count_stream.write(present_symbols);
    m2_count_stream.write(present_symbols);
  count_write:
    for (ap_uint<4> i = 0; i < max_weight + 1; i++) {
#pragma HLS PIPELINE II = 1
      primary_count_stream.write(weight_count[i]);
      m2_count_stream.write(weight_count[i]);
      weight_count[i] = 0;
    }
  }
}
