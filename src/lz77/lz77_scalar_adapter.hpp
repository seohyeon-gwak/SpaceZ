#pragma once
#include "lz77_2x.hpp"

// Format conversion only: never waits for a second literal. Preserve one EOS
// per block, including all-match blocks with no literals. This worker is a
// separate II=1 process in the generated top-level DATAFLOW region.
template <int PID>
void scalar_literals_to_packed(ap_uint<32> blocks,
    hls::stream<LiteralPack> &in, hls::stream<LiteralPack2> &out) {
#pragma HLS INLINE off
scalar_adapter_blocks:
  for (ap_uint<32> block = 0; block < blocks; ++block) {
  scalar_adapter_literals:
    while (true) {
#pragma HLS PIPELINE II = 1
      const LiteralPack literal = in.read();
      LiteralPack2 packet;
      packet.bytes = literal.end ? ap_uint<16>(0) : ap_uint<16>(literal.literal);
      packet.count = literal.end ? ap_uint<2>(0) : ap_uint<2>(1);
      packet.end = literal.end;
      out.write(packet);
      if (literal.end) break;
    }
  }
}
