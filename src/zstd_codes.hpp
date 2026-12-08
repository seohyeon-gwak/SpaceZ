#pragma once
#include "zstd_types.hpp"
#include <ap_int.h>

template <int W> ap_uint<8> ZSTD_highbit(ap_uint<W> value) {
#pragma HLS INLINE
  for (int i = W - 1; i >= 0; --i) {
#pragma HLS UNROLL
    if (value[i])
      return (ap_uint<8>)i;
  }
  return 0;
}

static inline ap_uint<8> ZSTD_LLcode(lit_type lit_length) {
#pragma HLS INLINE
  static const ap_uint<8> LL_Code[64] = {
      0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
      16, 16, 17, 17, 18, 18, 19, 19, 20, 20, 20, 20, 21, 21, 21, 21,
      22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 23, 23, 23, 23, 23,
      24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24};
  static const ap_uint<8> LL_deltaCode = 19;
  return (lit_length > 63)
             ? (ap_uint<8>)(ZSTD_highbit<lit_type::width>(lit_length) +
                            LL_deltaCode)
             : LL_Code[lit_length];
}

static inline ap_uint<8> ZSTD_MLcode(ml_type ml_base) {
#pragma HLS INLINE
  static const ap_uint<8> ML_Code[128] = {
      0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
      16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
      32, 32, 33, 33, 34, 34, 35, 35, 36, 36, 36, 36, 37, 37, 37, 37,
      38, 38, 38, 38, 38, 38, 38, 38, 39, 39, 39, 39, 39, 39, 39, 39,
      40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40, 40,
      41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41,
      42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42,
      42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42};
  static const ap_uint<8> ML_deltaCode = 36;
  return (ml_base > 127) ? (ap_uint<8>)(ZSTD_highbit<ml_type::width>(ml_base) +
                                        ML_deltaCode)
                         : ML_Code[ml_base];
}

inline CodePack ZSTD_seqToCodes(const SeqPack &sequence_in) {
#pragma HLS INLINE
  CodePack codes;
  codes.lit_code = sequence_in.lit_length > 0xFFFF
                       ? (ap_uint<8>)MaxLL
                       : ZSTD_LLcode(sequence_in.lit_length);
  codes.off_code = ZSTD_highbit<off_type::width>(sequence_in.off_base);
  codes.ml_code = sequence_in.ml_base > 0xFFFF
                      ? (ap_uint<8>)MaxML
                      : ZSTD_MLcode(sequence_in.ml_base);

  return codes;
}
