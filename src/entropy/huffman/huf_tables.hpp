#pragma once
#include "../../dictionary_layout.hpp"
#include "../../zstd_types.hpp"
#include <ap_int.h>
#include <hls_stream.h>

#define HUF_SYMBOLVALUE_MAX 255
#define HUF_NUM_ELEMENTS (HUF_SYMBOLVALUE_MAX + 1)
constexpr unsigned int HUF_RADIX_BITS = 6;
constexpr unsigned int HUF_RADIX_SIZE = 1 << HUF_RADIX_BITS;
constexpr unsigned int HUF_RADIX_MASK = HUF_RADIX_SIZE - 1;
constexpr unsigned int HUF_RADIX_PASSES =
    (LITERAL_COUNT_WIDTH + HUF_RADIX_BITS - 1) / HUF_RADIX_BITS;
typedef ap_uint<HUF_RADIX_BITS> HufRadixDigit;
typedef ap_uint<HUF_RADIX_BITS + 1> HufRadixIndex;

struct HufTablePack {
  ap_uint<9> code;
  ap_uint<4> length;
};

struct HufTablePair {
  HufTablePack entry0;
  HufTablePack entry1;
};

typedef ap_uint<2> HufRepeatMode;
const HufRepeatMode HUF_REPEAT_NONE = DICT_HUF_REPEAT_NONE;
const HufRepeatMode HUF_REPEAT_VALID = DICT_HUF_REPEAT_VALID;

static_assert(DICT_HUF_TABLE_ENTRIES == HUF_NUM_ELEMENTS,
              "host/kernel Huffman table size mismatch");
static_assert(DICT_HUF_CODE_BITS == 9 && DICT_HUF_LENGTH_BITS == 4,
              "requires 9-bit codes and 4-bit lengths");

void unpack_dictionary_huf(
    hls::stream<ap_uint<64>> &dict_huf_word_stream,
    hls::stream<HufTablePair> &canonize_stream,
    hls::stream<HufTablePair> &encode_stream1,
    hls::stream<HufTablePair> &encode_stream2,
    hls::stream<HufTablePair> &encode_stream3,
    hls::stream<HufTablePair> &encode_stream4,
    hls::stream<HufRepeatMode> &reverse_repeat_mode_stream,
    hls::stream<HufRepeatMode> &canonize_repeat_mode_stream) {
  static_assert((DICT_HUF_TABLE_ENTRIES % 2) == 0,
                "Huffman dictionary table must contain whole pairs");
  constexpr unsigned int pair_count = DICT_HUF_TABLE_ENTRIES / 2;

  static_assert(DICT_HUF_META_MAX_SYMBOL_OFFSET < DICT_HUF_METADATA_BYTES,
                "Huffman metadata offset exceeds lane bounds");

unpack_dictionary_huf_loop:
  for (ap_uint<8> i = 0; i < pair_count; i++) {
#pragma HLS PIPELINE II = 1
    const ap_uint<64> word = dict_huf_word_stream.read();

    if (i == 0) {
      const ap_uint<32> metadata = word.range(63, 32);
      const HufRepeatMode repeat_mode =
          metadata.range(8 * DICT_HUF_META_REPEAT_MODE_OFFSET + 7,
                         8 * DICT_HUF_META_REPEAT_MODE_OFFSET);
      reverse_repeat_mode_stream.write(repeat_mode);
      canonize_repeat_mode_stream.write(repeat_mode);
    }

    const ap_uint<32> pair_word = word.range(31, 0);
    const ap_uint<16> packed0 = pair_word.range(15, 0);
    const ap_uint<16> packed1 = pair_word.range(31, 16);

    HufTablePair pair{};
    pair.entry0.code = packed0.range(DICT_HUF_CODE_BITS - 1, 0);
    pair.entry0.length = packed0.range(
        DICT_HUF_CODE_BITS + DICT_HUF_LENGTH_BITS - 1, DICT_HUF_CODE_BITS);
    pair.entry1.code = packed1.range(DICT_HUF_CODE_BITS - 1, 0);
    pair.entry1.length = packed1.range(
        DICT_HUF_CODE_BITS + DICT_HUF_LENGTH_BITS - 1, DICT_HUF_CODE_BITS);
    canonize_stream.write(pair);
    encode_stream1.write(pair);
    encode_stream2.write(pair);
    encode_stream3.write(pair);
    encode_stream4.write(pair);
  }
}

struct HufNode {
  ap_uint<LITERAL_COUNT_WIDTH> count;
  ap_uint<8> symbol;
};

static inline void huf_insert_count(HufNode cells[HUF_NUM_ELEMENTS],
    ap_uint<LITERAL_COUNT_WIDTH> count, ap_uint<8> symbol) {
#pragma HLS INLINE
  HufNode incoming;
  incoming.count = count;
  incoming.symbol = symbol;

  ap_uint<1> pred[HUF_NUM_ELEMENTS];
#pragma HLS ARRAY_PARTITION variable = pred complete dim = 1

insert_compare:
  for (int k = 0; k < HUF_NUM_ELEMENTS; k++) {
#pragma HLS UNROLL
    pred[k] = incoming.count < cells[k].count;
  }

insert_shift:
  for (int k = HUF_NUM_ELEMENTS - 1; k > 0; k--) {
#pragma HLS UNROLL
    if (pred[k]) {
      cells[k] = pred[k - 1] ? cells[k - 1] : incoming;
    }
  }

  if (pred[0]) {
    cells[0] = incoming;
  }
}

void huf_sort(const ap_uint<32> src_size, const ap_uint<32> block_num,
              hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &count_stream,
              hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &sorted_count_stream,
              hls::stream<HufNode> &sorted_node_canon_stream) {
  const ap_uint<LITERAL_COUNT_WIDTH> SORT_INF =
      ~((ap_uint<LITERAL_COUNT_WIDTH>)0);

  HufNode cells[HUF_NUM_ELEMENTS];
#pragma HLS ARRAY_PARTITION variable = cells complete dim = 1

init_cells:
  for (int k = 0; k < HUF_NUM_ELEMENTS; k++) {
#pragma HLS UNROLL
    cells[k].count = SORT_INF;
    cells[k].symbol = 0;
  }

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<9> non_zero_count = 0;

    const ap_uint<LITERAL_COUNT_WIDTH> huf_table_log = count_stream.read();
    sorted_count_stream.write(huf_table_log);

    if (huf_table_log == 0) {
      sorted_node_canon_stream.write(HufNode{0, 0});
      continue;
    }

    const ap_uint<9> max_symbols = count_stream.read();

    const ap_uint<LITERAL_COUNT_WIDTH> largest_count = count_stream.read();
    (void)largest_count;

  count_read_insert:
    for (ap_uint<9> i = 0; i < max_symbols; i++) {
#pragma HLS PIPELINE II = 1
      const ap_uint<LITERAL_COUNT_WIDTH> current_count = count_stream.read();

      if (current_count != 0) {
        huf_insert_count(cells, current_count, i);
        non_zero_count++;
      }
    }

    sorted_count_stream.write(non_zero_count);
    sorted_node_canon_stream.write(HufNode{non_zero_count, 0});

  sorted_write_loop:
    for (ap_uint<9> i = 0; i < non_zero_count; i++) {
#pragma HLS PIPELINE II = 1
      const HufNode node = cells[i];
      sorted_count_stream.write(node.count);
      sorted_node_canon_stream.write(node);
    }

  reset_cells:
    for (int k = 0; k < HUF_NUM_ELEMENTS; k++) {
#pragma HLS UNROLL
      cells[k].count = SORT_INF;
      cells[k].symbol = 0;
    }
  }
}

static inline ap_uint<4>
huf_required_passes(ap_uint<LITERAL_COUNT_WIDTH> largest_count) {
#pragma HLS INLINE
  ap_uint<4> passes = 1;
huf_required_passes_loop:
  for (unsigned p = 1; p < HUF_RADIX_PASSES; p++) {
#pragma HLS UNROLL
    if ((largest_count >> (p * HUF_RADIX_BITS)) != 0)
      passes = p + 1;
  }
  return passes;
}

static void huf_radix_sort_loaded(HufNode data_A[HUF_NUM_ELEMENTS],
    HufNode data_B[HUF_NUM_ELEMENTS], ap_uint<9> (&digit_histogram)[HUF_RADIX_SIZE],
    ap_uint<9> non_zero_count, ap_uint<4> required_passes) {
#pragma HLS INLINE
  ap_uint<9> digit_location[HUF_RADIX_SIZE];
  constexpr unsigned int TOP_RADIX_SIZE =
      1U << (LITERAL_COUNT_WIDTH - (HUF_RADIX_PASSES - 1) * HUF_RADIX_BITS);
  HufRadixIndex last_digit_hist = HUF_RADIX_SIZE;
  ap_uint<9> last_count_hist = 0;
      digit_location[0] = 0;

    pass0_find_digit_location:
      for (HufRadixIndex i = 1; i < HUF_RADIX_SIZE; i++) {
#pragma HLS PIPELINE II = 1
        digit_location[i] = digit_location[i - 1] + digit_histogram[i - 1];
        digit_histogram[i - 1] = 0;
      }
      digit_histogram[HUF_RADIX_SIZE - 1] = 0;

      HufRadixIndex last_digit_loc = HUF_RADIX_SIZE;
      ap_uint<9> last_pos_loc = 0;
      last_digit_hist = HUF_RADIX_SIZE;
      last_count_hist = 0;

    pass0_sort_A_to_B:
      for (ap_uint<9> j = 0; j < non_zero_count; j++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = digit_location inter false
#pragma HLS DEPENDENCE variable = digit_histogram inter false

        HufNode node = data_A[j];
        HufRadixDigit digit = node.count & HUF_RADIX_MASK;

        ap_uint<9> pos;

        if (last_digit_loc == digit) {
          pos = last_pos_loc;
        } else {
          pos = digit_location[digit];
        }

        data_B[pos] = node;

        ap_uint<9> new_pos = pos + 1;

        digit_location[digit] = new_pos;

        last_digit_loc = digit;
        last_pos_loc = new_pos;

        if (HUF_RADIX_PASSES > 1 && required_passes > 1) {
          HufRadixDigit next_digit =
              (node.count >> HUF_RADIX_BITS) & HUF_RADIX_MASK;
          ap_uint<9> count = (last_digit_hist == next_digit)
                                 ? last_count_hist
                                 : digit_histogram[next_digit];
          ap_uint<9> new_count = count + 1;
          digit_histogram[next_digit] = new_count;
          last_digit_hist = next_digit;
          last_count_hist = new_count;
        }
      }

    {
    radix_sort_pass:
      for (ap_uint<4> pass = 1; pass < required_passes; pass++) {
#pragma HLS LOOP_TRIPCOUNT min = 0 max = 3
        ap_uint<5> shift = pass * HUF_RADIX_BITS;
        ap_uint<5> next_shift = shift + HUF_RADIX_BITS;
        const bool has_next_pass = pass + 1 < required_passes;

        HufRadixIndex last_digit_hist = HUF_RADIX_SIZE;
        ap_uint<9> last_count_hist = 0;

        digit_location[0] = 0;
        const HufRadixIndex radix_size =
            (pass == HUF_RADIX_PASSES - 1) ? TOP_RADIX_SIZE : HUF_RADIX_SIZE;

      find_digit_location:
        for (HufRadixIndex i = 1; i < radix_size; i++) {
#pragma HLS PIPELINE II = 1
          digit_location[i] = digit_location[i - 1] + digit_histogram[i - 1];
          digit_histogram[i - 1] = 0;
        }
        digit_histogram[radix_size - 1] = 0;

        if ((pass & 1) == 0) {
          HufRadixIndex last_digit_loc = HUF_RADIX_SIZE;
          ap_uint<9> last_pos_loc = 0;

        re_sort_A_to_B:
          for (ap_uint<9> j = 0; j < non_zero_count; j++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = digit_location inter false
#pragma HLS DEPENDENCE variable = digit_histogram inter false

            HufNode node = data_A[j];
            HufRadixDigit digit = (node.count >> shift) & HUF_RADIX_MASK;

            ap_uint<9> pos;

            if (last_digit_loc == digit) {
              pos = last_pos_loc;
            } else {
              pos = digit_location[digit];
            }

            data_B[pos] = node;

            ap_uint<9> new_pos = pos + 1;

            digit_location[digit] = new_pos;

            last_digit_loc = digit;
            last_pos_loc = new_pos;

            if (HUF_RADIX_PASSES > 3 && has_next_pass) {
              HufRadixDigit next_digit =
                  (node.count >> next_shift) & HUF_RADIX_MASK;
              ap_uint<9> count = (last_digit_hist == next_digit)
                                     ? last_count_hist
                                     : digit_histogram[next_digit];
              ap_uint<9> new_count = count + 1;
              digit_histogram[next_digit] = new_count;
              last_digit_hist = next_digit;
              last_count_hist = new_count;
            }
          }
        } else {
          HufRadixIndex last_digit_loc = HUF_RADIX_SIZE;
          ap_uint<9> last_pos_loc = 0;

        re_sort_B_to_A:
          for (ap_uint<9> j = 0; j < non_zero_count; j++) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = digit_location inter false
#pragma HLS DEPENDENCE variable = digit_histogram inter false

            HufNode node = data_B[j];
            HufRadixDigit digit = (node.count >> shift) & HUF_RADIX_MASK;

            ap_uint<9> pos;

            if (last_digit_loc == digit) {
              pos = last_pos_loc;
            } else {
              pos = digit_location[digit];
            }

            data_A[pos] = node;

            ap_uint<9> new_pos = pos + 1;

            digit_location[digit] = new_pos;

            last_digit_loc = digit;
            last_pos_loc = new_pos;

            if (HUF_RADIX_PASSES > 2 && has_next_pass) {
              HufRadixDigit next_digit =
                  (node.count >> next_shift) & HUF_RADIX_MASK;
              ap_uint<9> count = (last_digit_hist == next_digit)
                                     ? last_count_hist
                                     : digit_histogram[next_digit];
              ap_uint<9> new_count = count + 1;
              digit_histogram[next_digit] = new_count;
              last_digit_hist = next_digit;
              last_count_hist = new_count;
            }
          }
        }
      }
    }

}

constexpr unsigned int NODE_WIDTH = LITERAL_COUNT_WIDTH + 1;

void huf_build_tree(const ap_uint<32> src_size, const ap_uint<32> block_num,
                    hls::stream<ap_uint<LITERAL_COUNT_WIDTH>> &sorted_stream,
                    hls::stream<ap_uint<9>> &tree_parent_stream,
                    hls::stream<ap_uint<2>> &tree_leafc_stream) {
  ap_uint<NODE_WIDTH> Symbols[HUF_NUM_ELEMENTS + 8];
#pragma HLS BIND_STORAGE variable = Symbols type = RAM_1WNR impl = bram
  ap_uint<NODE_WIDTH> Internals[HUF_NUM_ELEMENTS - 1 + 8];
#pragma HLS BIND_STORAGE variable = Internals type = RAM_1WNR impl =           \
    bram latency = 1
  ap_uint<2> leaf_count[HUF_NUM_ELEMENTS - 1];
  ap_uint<9> Parent[HUF_NUM_ELEMENTS - 1];

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<9> tree_count = 0;

    ap_uint<LITERAL_COUNT_WIDTH> huf_table_log = sorted_stream.read();
    tree_parent_stream.write(huf_table_log);

    if (huf_table_log == 0) {
      continue;
    }

    ap_uint<9> non_zero_count = sorted_stream.read();
    ap_uint<9> S_head = 0;

    const ap_uint<NODE_WIDTH> INF = ~((ap_uint<NODE_WIDTH>)0);

  init_Symbols_queue:
    for (ap_uint<9> i = 0; i < non_zero_count + 8; i++) {
#pragma HLS PIPELINE II = 1
      Symbols[i] = (i < non_zero_count)
                       ? (ap_uint<NODE_WIDTH>)sorted_stream.read()
                       : INF;
    }

    ap_uint<NODE_WIDTH> h0 = INF, h1 = INF, h2 = INF, h3 = INF;
    ap_uint<NODE_WIDTH> s0 = Symbols[0], s1 = Symbols[1], s2 = Symbols[2],
                        s3 = Symbols[3];
    ap_uint<2> c_prev = 0, sc_prev = 0;
    ap_uint<NODE_WIDTH> dp0 = INF, dp1 = INF, dp2 = INF, dp3 = INF;
    ap_uint<NODE_WIDTH> sp0 = Symbols[4], sp1 = Symbols[5], sp2 = Symbols[6],
                        sp3 = Symbols[7];
    ap_uint<NODE_WIDTH> prev1 = INF, prev2 = INF;

    ap_uint<1> ec1 = (ap_uint<9>)0 < non_zero_count;
    ap_uint<1> ec2 = (ap_uint<9>)1 < non_zero_count;

  create_tree_loop:
    for (ap_int<10> pos = 0; pos < non_zero_count - 1; pos++) {
#pragma HLS PIPELINE II = 1
#pragma HLS dependence variable = Parent type = inter direction = WAW false
#pragma HLS dependence variable = Internals type = inter direction = RAW false

      if (pos > 0)
        Internals[pos - 1] = prev1;

      ap_uint<NODE_WIDTH> internal1 = h0, internal2 = h1;
      ap_uint<NODE_WIDTH> symbol1 = s0, symbol2 = s1;

      ap_uint<1> chlid_compare1 = symbol1 < internal1;
      ap_uint<1> chlid_compare2 = symbol1 < internal2;
      ap_uint<1> chlid_compare3 = symbol2 < internal1;

      ap_uint<1> empty_check1 = ec1;
      ap_uint<1> empty_check2 = ec2;
      ap_uint<1> end_check1 = tree_count == pos;
      ap_uint<1> end_check2 = (tree_count + 1) == pos;

      ap_uint<NODE_WIDTH> internal_cand1 = symbol1 + symbol2;
      ap_uint<NODE_WIDTH> internal_cand2 = symbol1 + internal1;
      ap_uint<NODE_WIDTH> internal_cand3 = internal1 + internal2;

      ap_uint<1> cond12 =
          end_check1 || (empty_check2 && chlid_compare1 && chlid_compare3);
      ap_uint<1> cond13 = end_check1 || end_check2 ||
                          (empty_check1 && (chlid_compare1 || chlid_compare2));

      ap_uint<NODE_WIDTH> prev_new;
      ap_uint<2> c, sc;
      if (cond12) {
        prev_new = internal_cand1;
        sc = 2;
        c = 0;
        leaf_count[pos] = 2;
      } else if (cond13) {
        prev_new = internal_cand2;
        sc = 1;
        c = 1;
        leaf_count[pos] = 1;
      } else {
        prev_new = internal_cand3;
        sc = 0;
        c = 2;
        leaf_count[pos] = 0;
      }

      ap_uint<9> tc_new = tree_count + c;
      ap_uint<9> sh_new = S_head + sc;

      if (!cond12 && cond13) {
        Parent[tc_new - 1] = pos;
      } else if (!cond12) {
        Parent[tc_new - 2] = pos;
        Parent[tc_new - 1] = pos;
      }

      ap_int<10> occ = (ap_int<10>)pos - (ap_int<10>)tree_count;

      ap_uint<NODE_WIDTH> hh_c = (c == 0) ? h0 : (c == 1) ? h1 : h2;
      ap_uint<NODE_WIDTH> hh_c1 = (c == 0) ? h1 : (c == 1) ? h2 : h3;
      ap_uint<NODE_WIDTH> nh0 = (c == occ) ? prev_new : hh_c;
      ap_uint<NODE_WIDTH> nh1 = (c == occ)         ? INF
                                : ((c + 1) == occ) ? prev_new
                                                   : hh_c1;

      ap_uint<NODE_WIDTH> dsel0 = (c_prev == 0)   ? dp0
                                  : (c_prev == 1) ? dp1
                                                  : dp2;
      ap_uint<NODE_WIDTH> dsel1 = (c_prev == 0)   ? dp1
                                  : (c_prev == 1) ? dp2
                                                  : dp3;

      ap_uint<NODE_WIDTH> deep0 = (occ == 5)   ? prev1
                                  : (occ == 6) ? prev2
                                               : dsel0;
      ap_uint<NODE_WIDTH> deep1 = (occ == 6)   ? prev1
                                  : (occ == 7) ? prev2
                                               : dsel1;
      ap_uint<NODE_WIDTH> nh2;
      if ((c + 2) > occ)
        nh2 = INF;
      else if ((c + 2) == occ)
        nh2 = prev_new;
      else if (c <= 1)
        nh2 = (c == 0) ? h2 : h3;
      else
        nh2 = deep0;
      ap_uint<NODE_WIDTH> nh3;
      if ((c + 3) > occ)
        nh3 = INF;
      else if ((c + 3) == occ)
        nh3 = prev_new;
      else if (c == 0)
        nh3 = h3;
      else
        nh3 = (c == 1) ? deep0 : deep1;

      ap_uint<NODE_WIDTH> ssel0 = (sc_prev == 0)   ? sp0
                                  : (sc_prev == 1) ? sp1
                                                   : sp2;
      ap_uint<NODE_WIDTH> ssel1 = (sc_prev == 0)   ? sp1
                                  : (sc_prev == 1) ? sp2
                                                   : sp3;
      ap_uint<NODE_WIDTH> ns0 = (sc == 0) ? s0 : (sc == 1) ? s1 : s2;
      ap_uint<NODE_WIDTH> ns1 = (sc == 0) ? s1 : (sc == 1) ? s2 : s3;
      ap_uint<NODE_WIDTH> ns2 = (sc <= 1) ? ((sc == 0) ? s2 : s3) : ssel0;
      ap_uint<NODE_WIDTH> ns3 = (sc == 0) ? s3 : (sc == 1) ? ssel0 : ssel1;

      ap_uint<NODE_WIDTH> ndp0 = Internals[tree_count + 4];
      ap_uint<NODE_WIDTH> ndp1 = Internals[tree_count + 5];
      ap_uint<NODE_WIDTH> ndp2 = Internals[tree_count + 6];
      ap_uint<NODE_WIDTH> ndp3 = Internals[tree_count + 7];
      ap_uint<NODE_WIDTH> nsp0 = Symbols[S_head + 4];
      ap_uint<NODE_WIDTH> nsp1 = Symbols[S_head + 5];
      ap_uint<NODE_WIDTH> nsp2 = Symbols[S_head + 6];
      ap_uint<NODE_WIDTH> nsp3 = Symbols[S_head + 7];

      tree_count = tc_new;
      S_head = sh_new;
      c_prev = c;
      sc_prev = sc;
      h0 = nh0;
      h1 = nh1;
      h2 = nh2;
      h3 = nh3;
      s0 = ns0;
      s1 = ns1;
      s2 = ns2;
      s3 = ns3;
      dp0 = ndp0;
      dp1 = ndp1;
      dp2 = ndp2;
      dp3 = ndp3;
      sp0 = nsp0;
      sp1 = nsp1;
      sp2 = nsp2;
      sp3 = nsp3;
      prev2 = prev1;
      prev1 = prev_new;
      ec1 = sh_new < non_zero_count;
      ec2 = (sh_new + 1) < non_zero_count;
    }

    tree_parent_stream.write(non_zero_count);
    tree_leafc_stream.write(leaf_count[non_zero_count - 2]);
    for (ap_int<10> i = non_zero_count - 3; i >= 0; i--) {
#pragma HLS PIPELINE II = 1
      tree_parent_stream.write(Parent[i]);
      tree_leafc_stream.write(leaf_count[i]);
    }
  }
}

void huf_compute_bitlen(const ap_uint<32> src_size, const ap_uint<32> block_num,
                        hls::stream<ap_uint<9>> &tree_parent_stream,
                        hls::stream<ap_uint<2>> &tree_leafc_stream,
                        hls::stream<ap_uint<9>> &hist_stream) {
  ap_uint<9> child_depth[HUF_NUM_ELEMENTS - 1];
  ap_uint<9> length_histogram[HUF_NUM_ELEMENTS - 1];

init_hist:
  for (int i = 0; i < HUF_NUM_ELEMENTS - 1; i++) {
#pragma HLS PIPELINE II = 1
    length_histogram[i] = 0;
  }

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<9> huf_table_log = tree_parent_stream.read();
    hist_stream.write(huf_table_log);

    if (huf_table_log == 0) {
      continue;
    }

    ap_uint<9> non_zero_count = tree_parent_stream.read();
    ap_uint<2> root_leaf_count = tree_leafc_stream.read();
    child_depth[non_zero_count - 2] = 1;
    length_histogram[1] = root_leaf_count;
    ap_uint<9> max_length = 1;
  cumul_hist:
    for (ap_int<10> i = non_zero_count - 3; i >= 0; i--) {
#pragma HLS PIPELINE II = 1
      ap_uint<9> parent = tree_parent_stream.read();
      ap_uint<2> leaf_count = tree_leafc_stream.read();

      ap_uint<9> length = child_depth[parent] + 1;
      max_length = length > max_length ? length : max_length;
      child_depth[i] = length;
      length_histogram[length] += leaf_count;
    }

    hist_stream.write(max_length);
  write_hist:
    for (ap_uint<9> i = 0; i < max_length + 1; i++) {
#pragma HLS PIPELINE II = 1
      hist_stream.write(length_histogram[i]);
      length_histogram[i] = 0;
    }
  }
}

void huf_tree_trucate(const ap_uint<32> src_size, const ap_uint<32> block_num,
                      hls::stream<ap_uint<9>> &hist_stream,
                      hls::stream<ap_uint<9>> &trucated_canonize_stream,
                      hls::stream<ap_uint<9>> &trucated_codeword_stream) {
  constexpr unsigned int TRUNC_HIST_SIZE = 32;
  ap_uint<9> length_histogram[TRUNC_HIST_SIZE];
#pragma HLS ARRAY_PARTITION variable = length_histogram complete dim = 1

block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    ap_uint<9> table_log = hist_stream.read();

    if (table_log == 0) {
      trucated_codeword_stream.write(0);
      continue;
    }

    ap_uint<9> max_length = hist_stream.read();
  init_hist:
    for (ap_uint<9> i = 0; i < max_length + 1; i++) {
#pragma HLS PIPELINE II = 1
      length_histogram[i] = hist_stream.read();
    }

    enum truncate_state { OVERFLOW_CHECK, FIND_SPLIT, TRUNCATE };
    truncate_state state = OVERFLOW_CHECK;
    truncate_state prev_state = OVERFLOW_CHECK;

    ap_uint<9> split_depth = table_log;
    ap_uint<6> overflow_depth = max_length;

  trucate_loop:
    while (overflow_depth > table_log) {
#pragma HLS PIPELINE II = 1
      switch (state) {
      case OVERFLOW_CHECK:
        if (prev_state == TRUNCATE) {
          length_histogram[overflow_depth - 1] += 1;
          length_histogram[overflow_depth] -= 2;
        }
        prev_state = OVERFLOW_CHECK;
        if (length_histogram[overflow_depth] == 0) {
          overflow_depth--;
        } else if (split_depth == table_log) {
          state = FIND_SPLIT;
        } else {
          state = TRUNCATE;
        }
        break;

      case FIND_SPLIT:
        split_depth--;
        if (length_histogram[split_depth] != 0) {
          state = TRUNCATE;
        }
        prev_state = FIND_SPLIT;
        break;

      case TRUNCATE:
        length_histogram[split_depth] -= 1;
        length_histogram[split_depth + 1] += 2;

        split_depth++;
        prev_state = TRUNCATE;
        state = OVERFLOW_CHECK;
        break;
      }
    }

    trucated_canonize_stream.write(overflow_depth);
    trucated_codeword_stream.write(overflow_depth);
  write_loop:
    for (ap_int<5> i = overflow_depth; i >= 0; i--) {
#pragma HLS PIPELINE II = 1
      trucated_canonize_stream.write(length_histogram[i]);
      if (i > 0)
        trucated_codeword_stream.write(length_histogram[i]);
    }
  }
}

static const ap_uint<12> HUF_WEIGHT_LOG2_Q8[257] = {
    0,    0,    256,  406,  512,  594,  662,  719,  768,  812,  850,  886,
    918,  947,  975,  1000, 1024, 1046, 1068, 1087, 1106, 1124, 1142, 1158,
    1174, 1189, 1203, 1217, 1231, 1244, 1256, 1268, 1280, 1291, 1302, 1313,
    1324, 1334, 1343, 1353, 1362, 1372, 1380, 1389, 1398, 1406, 1414, 1422,
    1430, 1437, 1445, 1452, 1459, 1466, 1473, 1480, 1487, 1493, 1500, 1506,
    1512, 1518, 1524, 1530, 1536, 1542, 1547, 1553, 1558, 1564, 1569, 1574,
    1580, 1585, 1590, 1595, 1599, 1604, 1609, 1614, 1618, 1623, 1628, 1632,
    1636, 1641, 1645, 1649, 1654, 1658, 1662, 1666, 1670, 1674, 1678, 1682,
    1686, 1690, 1693, 1697, 1701, 1705, 1708, 1712, 1715, 1719, 1722, 1726,
    1729, 1733, 1736, 1739, 1743, 1746, 1749, 1752, 1756, 1759, 1762, 1765,
    1768, 1771, 1774, 1777, 1780, 1783, 1786, 1789, 1792, 1795, 1798, 1801,
    1803, 1806, 1809, 1812, 1814, 1817, 1820, 1822, 1825, 1828, 1830, 1833,
    1836, 1838, 1841, 1843, 1846, 1848, 1851, 1853, 1855, 1858, 1860, 1863,
    1865, 1867, 1870, 1872, 1874, 1877, 1879, 1881, 1884, 1886, 1888, 1890,
    1892, 1895, 1897, 1899, 1901, 1903, 1905, 1908, 1910, 1912, 1914, 1916,
    1918, 1920, 1922, 1924, 1926, 1928, 1930, 1932, 1934, 1936, 1938, 1940,
    1942, 1944, 1946, 1947, 1949, 1951, 1953, 1955, 1957, 1959, 1961, 1962,
    1964, 1966, 1968, 1970, 1971, 1973, 1975, 1977, 1978, 1980, 1982, 1984,
    1985, 1987, 1989, 1990, 1992, 1994, 1995, 1997, 1999, 2000, 2002, 2004,
    2005, 2007, 2008, 2010, 2012, 2013, 2015, 2016, 2018, 2020, 2021, 2023,
    2024, 2026, 2027, 2029, 2030, 2032, 2033, 2035, 2036, 2038, 2039, 2041,
    2042, 2044, 2045, 2047, 2048};

constexpr unsigned int HUF_REPEAT_CONTEXTS = LZ_MAX_SET_SIZE;
typedef ap_uint<HUF_REPEAT_CONTEXTS <= 1 ? 1 : clog2(HUF_REPEAT_CONTEXTS)>
    HufRepeatCtx;

constexpr unsigned int HUF_TABLE_SEL_NEW = 0;
constexpr unsigned int HUF_TABLE_SEL_REPEAT = 1;
constexpr unsigned int HUF_TABLE_SEL_RAW = 2;

constexpr unsigned int HUF_TABLE_SEL_DICT_REPEAT = 3;
