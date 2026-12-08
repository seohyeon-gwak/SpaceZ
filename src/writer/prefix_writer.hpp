#pragma once
#include "writer_common.hpp"
#include <cassert>
#include <hls_burst_maxi.h>
#include <hls_stream.h>

template <unsigned W, typename Patch>
void stream_prefix_line(const ap_uint<32> base_block, unsigned stride_bytes,
                        const Patch &patch,
                        hls::stream<OutWordPack<W>> &out) {
#pragma HLS INLINE
  static_assert(W >= 64 && 512 % W == 0, "W must be >= 64 and divide 512");
  if (!patch.valid()) return;
  OutWordPack<W> command;
  command.word = (((ap_uint<64>)base_block + patch.index()) * stride_bytes +
                  (ap_uint<64>)patch.line() * 64) / (W / 8);
  command.last = 1;
  out.write(command);
  for (unsigned w = 0; w < 512 / W; ++w) {
#pragma HLS PIPELINE II = 1
    OutWordPack<W> data;
    data.last = 0;
    for (unsigned b = 0; b < W / 8; ++b) {
#pragma HLS UNROLL
      data.word.range(b * 8 + 7, b * 8) = patch.byte_at(w * (W / 8) + b);
    }
    out.write(data);
  }
}

template <unsigned W, unsigned BEATS>
void packet_axi_writer(hls::stream<OutWordPack<W>> &in, ap_uint<W> *out) {
  while (true) {
    const OutWordPack<W> command = in.read();
    const ap_uint<64> requested_address = command.word;
    if (command.last && requested_address == (ap_uint<64>)-1) break;
    constexpr unsigned ALIGN_WORDS = BEATS < 512 / W ? BEATS : 512 / W;
#ifndef __SYNTHESIS__
    assert(requested_address % ALIGN_WORDS == 0);
#endif
    const ap_uint<64> address = (requested_address / ALIGN_WORDS) * ALIGN_WORDS;
    if (command.last) {
      for (unsigned w = 0; w < 512 / W; ++w) {
#pragma HLS PIPELINE II = 1
        out[address + w] = in.read().word;
      }
    } else {
      for (unsigned w = 0; w < BEATS; ++w) {
#pragma HLS PIPELINE II = 1
        out[address + w] = in.read().word;
      }
    }
  }
}

template <unsigned W, unsigned BEATS>
void table_packet_axi_writer_overlap(hls::stream<OutWordPack<W>> &in,
                                    hls::burst_maxi<ap_uint<512>> out) {
#pragma HLS INLINE off
  constexpr unsigned PACK = 512 / W;
  static_assert(W >= 64 && 512 % W == 0, "W must be >= 64 and divide 512");
  static_assert(BEATS % PACK == 0, "table bursts must contain whole 64-byte lines");
  ap_uint<2> pending = 0;
table_packet_loop:
  while (true) {
    const OutWordPack<W> command = in.read();
    if (command.last && command.word == (ap_uint<W>)-1) break;
#ifndef __SYNTHESIS__
    assert(command.word % PACK == 0);
#endif
    if (pending == 2) {
      out.write_response();
      --pending;
    }
    const ap_uint<64> address = command.word / PACK;
    const unsigned words = command.last ? PACK : BEATS;
    out.write_request(address, words / PACK);
    ap_uint<512> packed = 0;
  table_packet_data:
    for (unsigned k = 0; k < words; ++k) {
#pragma HLS PIPELINE II = 1
      packed >>= W;
      packed.range(511, 512 - W) = in.read().word;
      if (k % PACK == PACK - 1) out.write(packed);
    }
    ++pending;
  }
  if (pending != 0) {
  table_response_drain:
    while (pending != 0) {
#pragma HLS PIPELINE II = 1
      out.write_response();
      --pending;
    }
  }
}

template <unsigned W, unsigned BEATS, unsigned BODY_BYTES, unsigned PREFIX_BYTES,
          unsigned N, typename Patch>
void prefix_stream_mux(const ap_uint<32> block_num[N],
                         const ap_uint<32> base_block[N],
                         hls::stream<OutWordPack<W>> words[N],
                         hls::stream<Patch> patches[N], hls::stream<OutWordPack<W>> &out) {
#pragma HLS INLINE off
  constexpr unsigned WB = W / 8;
  constexpr unsigned STRIDE = BODY_BYTES + PREFIX_BYTES;
  static_assert(BODY_BYTES % (BEATS * WB) == 0, "body burst alignment");
  static_assert(PREFIX_BYTES % WB == 0, "prefix word alignment");
  ap_uint<32> block_i[N], chunk[N], patched[N];
  Patch pending[N];
  ap_uint<1> have_pending[N];
#pragma HLS ARRAY_PARTITION variable = block_i complete
#pragma HLS ARRAY_PARTITION variable = chunk complete
#pragma HLS ARRAY_PARTITION variable = patched complete
#pragma HLS ARRAY_PARTITION variable = pending complete dim = 1
#pragma HLS ARRAY_PARTITION variable = have_pending complete
  ap_uint<32> remaining = 0;
  for (unsigned s = 0; s < N; ++s) {
#pragma HLS UNROLL
    block_i[s] = chunk[s] = patched[s] = 0;
    have_pending[s] = 0;
    remaining += block_num[s];
  }
  while (remaining) {
    ap_uint<32> choice = 0;
    ap_uint<1> have = 0;
  prefix_wait_ready:
    while (!have) {
#pragma HLS PIPELINE II = 1
      ap_uint<2 * N> ready = 0;
      for (unsigned s = 0; s < N; ++s) {
#pragma HLS UNROLL
        ready[s] = have_pending[s] && pending[s].index() < block_i[s];
        ready[N + s] = block_i[s] < block_num[s] && chunk_ready<BEATS>(words[s]);
      }
      select_lowest_ready<2 * N>(ready, choice, have);
      for (unsigned s = 0; s < N; ++s) {
#pragma HLS UNROLL
        if (!have_pending[s] && patched[s] < block_num[s] && !patches[s].empty()) {
          pending[s] = patches[s].read();
          have_pending[s] = 1;
        }
      }
    }
    if (choice < N) {
      stream_prefix_line<W>(base_block[choice], STRIDE, pending[choice], out);
      have_pending[choice] = 0;
      ++patched[choice];
      --remaining;
      continue;
    }
    const ap_uint<32> sel = choice - N;
    const ap_uint<64> address =
        ((ap_uint<64>)base_block[sel] + block_i[sel]) * (STRIDE / WB) +
        PREFIX_BYTES / WB + chunk[sel] * BEATS;
    OutWordPack<W> command;
    command.word = address; command.last = 0;
    out.write(command);
    ap_uint<1> last = 0;
    for (unsigned k = 0; k < BEATS; ++k) {
#pragma HLS PIPELINE II = 1
      const OutWordPack<W> p = words[sel].read();
      out.write(p);
      last |= p.last;
    }
    if (last) {
      ++block_i[sel];
      chunk[sel] = 0;
    } else ++chunk[sel];
  }
  OutWordPack<W> end;
  end.word = (ap_uint<64>)-1; end.last = 1;
  out.write(end);
}

template <unsigned W, unsigned BEATS, unsigned BODY_BYTES, unsigned PREFIX_BYTES,
          unsigned N, typename Patch>
void prefixed_axi_writer(const ap_uint<32> block_num[N],
                         const ap_uint<32> base_block[N],
                         hls::stream<OutWordPack<W>> words[N],
                         hls::stream<Patch> patches[N], ap_uint<W> *out) {
#pragma HLS INLINE
  hls::stream<OutWordPack<W>> packets("prefix_packets");
#pragma HLS STREAM variable = packets depth = 2
  prefix_stream_mux<W, BEATS, BODY_BYTES, PREFIX_BYTES, N>(
      block_num, base_block, words, patches, packets);
  packet_axi_writer<W, BEATS>(packets, out);
}

template <unsigned W, unsigned BEATS, unsigned BODY_BYTES, unsigned PREFIX_BYTES, typename Patch>
void prefixed_axi_writer_single(const ap_uint<32> block_num,
                                hls::stream<OutWordPack<W>> &words,
                                hls::stream<Patch> &patches, ap_uint<W> *out) {
#pragma HLS INLINE
  const ap_uint<32> counts[1] = {block_num};
  const ap_uint<32> bases[1] = {0};
  prefixed_axi_writer<W, BEATS, BODY_BYTES, PREFIX_BYTES, 1>(counts, bases, &words, &patches, out);
}

template <unsigned W, unsigned BEATS, unsigned BODY_BYTES, unsigned PREFIX_BYTES,
          unsigned N, typename Patch>
void table_prefixed_axi_writer_overlap(const ap_uint<32> block_num[N],
                                      const ap_uint<32> base_block[N],
                                      hls::stream<OutWordPack<W>> words[N],
                                      hls::stream<Patch> patches[N],
                                      hls::burst_maxi<ap_uint<512>> out) {
#pragma HLS INLINE
  hls::stream<OutWordPack<W>> packets("table_prefix_packets");
#pragma HLS STREAM variable = packets depth = 2
  prefix_stream_mux<W, BEATS, BODY_BYTES, PREFIX_BYTES, N>(
      block_num, base_block, words, patches, packets);
  table_packet_axi_writer_overlap<W, BEATS>(packets, out);
}

template <unsigned W, unsigned BEATS, unsigned BODY_BYTES, unsigned PREFIX_BYTES, typename Patch>
void table_prefixed_axi_writer_overlap_single(const ap_uint<32> block_num,
                                             hls::stream<OutWordPack<W>> &words,
                                             hls::stream<Patch> &patches,
                                             hls::burst_maxi<ap_uint<512>> out) {
#pragma HLS INLINE
  const ap_uint<32> counts[1] = {block_num};
  const ap_uint<32> bases[1] = {0};
  table_prefixed_axi_writer_overlap<W, BEATS, BODY_BYTES, PREFIX_BYTES, 1>(
      counts, bases, &words, &patches, out);
}
