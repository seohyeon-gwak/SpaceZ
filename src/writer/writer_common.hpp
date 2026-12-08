#pragma once
#include <ap_int.h>

template <unsigned int W> struct OutWordPack {
  ap_uint<W> word;
  ap_uint<1> last;
};

#ifndef ZSTD_WRITER_USE_STREAM_SIZE
#define ZSTD_WRITER_USE_STREAM_SIZE 1
#endif

template <unsigned int BEATS, typename StreamT>
inline bool chunk_ready(StreamT &word_stream) {
#pragma HLS INLINE
#if ZSTD_WRITER_USE_STREAM_SIZE
  return word_stream.size() >= BEATS;
#else
  return !word_stream.empty();
#endif
}

template <unsigned int N>
inline void select_lowest_ready(const ap_uint<N> ready, ap_uint<32> &sel,
                                ap_uint<1> &have) {
#pragma HLS INLINE
  const ap_uint<N> one_hot = ready & (~ready + (ap_uint<N>)1);
  ap_uint<32> encoded = 0;
select_lowest_ready_loop:
  for (unsigned int i = 0; i < N; i++) {
#pragma HLS UNROLL
    encoded |= one_hot[i] ? (ap_uint<32>)i : (ap_uint<32>)0;
  }
  sel = encoded;
  have = (ready != 0) ? 1 : 0;
}
