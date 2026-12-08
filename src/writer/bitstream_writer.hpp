#pragma once
#include "../entropy/fse/fse_bitstream.hpp"
#include "../entropy/huffman/huf_bitstream.hpp"
#include "../zstd_types.hpp"
#include "compact_prefix_patch.hpp"
#include "writer_common.hpp"
#include "prefix_writer.hpp"
#include <ap_int.h>
#include <cassert>
#include <hls_stream.h>

struct SeqHeaderInfo {
  ap_uint<32> hsize;
  ap_uint<8> mode;
};

struct MetaSlot {
  ap_uint<32> index;
  AssemblyPlan meta;
};

inline void meta_store(AssemblyPlan *out, const ap_uint<32> index, const AssemblyPlan &meta) {
#pragma HLS INLINE
  out[index] = meta;
}

inline void meta_store(hls::stream<MetaSlot> &out, const ap_uint<32> index,
                       const AssemblyPlan &meta) {
#pragma HLS INLINE
  MetaSlot slot;
  slot.index = index;
  slot.meta = meta;
  out.write(slot);
}

template <unsigned int W, unsigned int BEATS,
          unsigned int STRIDE_BYTES = ZSTD_BLOCK_SIZE>
void axi_word_writer(const ap_uint<32> block_num,
                     hls::stream<OutWordPack<W>> &word_stream, ap_uint<W> *out,
                     const ap_uint<32> base_block = 0) {
  static_assert(STRIDE_BYTES % (W / 8) == 0,
                "output stride must be AXI-word aligned");
  constexpr unsigned int WORDS_PER_BLOCK_W = STRIDE_BYTES / (W / 8);
  static_assert(WORDS_PER_BLOCK_W % BEATS == 0,
                "output stride must be burst-aligned");

axi_word_writer_block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    const ap_uint<32> base = (base_block + block_i) * WORDS_PER_BLOCK_W;
    ap_uint<32> word_off = 0;
    ap_uint<1> block_done = 0;

  axi_word_writer_burst_chunk_loop:
    while (!block_done) {
      const ap_uint<32> burst_base = base + word_off;

    axi_word_writer_burst_loop:
      for (unsigned int k = 0; k < BEATS; k++) {
#pragma HLS PIPELINE II = 1
        OutWordPack<W> pack = word_stream.read();
        out[burst_base + k] = pack.word;
        if (pack.last)
          block_done = 1;
      }
      word_off += BEATS;
    }
  }
}

template <unsigned int W, unsigned int BEATS, unsigned int STRIDE_BYTES,
          unsigned int NSTREAMS>
void axi_word_writer_multi(const ap_uint<32> block_num[NSTREAMS],
                           const ap_uint<32> base_block[NSTREAMS],
                           hls::stream<OutWordPack<W>> word_stream[NSTREAMS],
                           ap_uint<W> *out) {
  static_assert(STRIDE_BYTES % (W / 8) == 0,
                "output stride must be AXI-word aligned");
  constexpr unsigned int WORDS_PER_BLOCK_W = STRIDE_BYTES / (W / 8);
  static_assert(WORDS_PER_BLOCK_W % BEATS == 0,
                "output stride must be burst-aligned");

  constexpr unsigned int CHUNKS_PER_BLOCK = WORDS_PER_BLOCK_W / BEATS;

  ap_uint<32> block_i[NSTREAMS];
  ap_uint<32> chunk_off[NSTREAMS];
  ap_uint<1> done[NSTREAMS];
#pragma HLS ARRAY_PARTITION variable = block_i complete dim = 1
#pragma HLS ARRAY_PARTITION variable = chunk_off complete dim = 1
#pragma HLS ARRAY_PARTITION variable = done complete dim = 1

  ap_uint<32> live = 0;
axi_multi_init_loop:
  for (unsigned int i = 0; i < NSTREAMS; i++) {
#pragma HLS UNROLL
    block_i[i] = 0;
    chunk_off[i] = 0;
    done[i] = (block_num[i] == 0) ? 1 : 0;
    if (!done[i])
      live++;
  }

axi_multi_arb_loop:
  while (live != 0) {
    ap_uint<32> sel = 0;
    ap_uint<1> have = 0;
  axi_multi_wait_loop:
    while (!have) {
#pragma HLS PIPELINE II = 1
      ap_uint<NSTREAMS> ready = 0;
    axi_multi_sel_loop:
      for (unsigned int i = 0; i < NSTREAMS; i++) {
#pragma HLS UNROLL
        ready[i] = (!done[i] && chunk_ready<BEATS>(word_stream[i])) ? 1 : 0;
      }
      select_lowest_ready<NSTREAMS>(ready, sel, have);
    }

    const ap_uint<32> chunk_index =
        (base_block[sel] + block_i[sel]) * CHUNKS_PER_BLOCK + chunk_off[sel];
    const ap_uint<32> burst_base = chunk_index * BEATS;
    ap_uint<1> block_done = 0;

  axi_multi_burst_loop:
    for (unsigned int k = 0; k < BEATS; k++) {
#pragma HLS PIPELINE II = 1
      OutWordPack<W> pack = word_stream[sel].read();
      out[burst_base + k] = pack.word;
      if (pack.last)
        block_done = 1;
    }

    if (block_done) {
      chunk_off[sel] = 0;
      block_i[sel]++;
      if (block_i[sel] == block_num[sel]) {
        done[sel] = 1;
        live--;
      }
    } else {
      chunk_off[sel]++;
    }
  }
}

template <unsigned int W>
inline void emit_out_word(hls::stream<OutWordPack<W>> &word_stream,
                          const ap_uint<W> word, ap_uint<W> &pending_word,
                          ap_uint<1> &has_pending, ap_uint<32> &word_count) {
#pragma HLS INLINE
  if (has_pending) {
    OutWordPack<W> pack;
    pack.word = pending_word;
    pack.last = 0;
    word_stream.write(pack);
    word_count++;
  }
  pending_word = word;
  has_pending = 1;
}

template <unsigned int W, unsigned int BEATS>
inline void emit_last_out_word(hls::stream<OutWordPack<W>> &word_stream,
                               ap_uint<W> &pending_word,
                               ap_uint<1> &has_pending,
                               ap_uint<32> &word_count) {
#pragma HLS INLINE
  static_assert(BEATS && (BEATS & (BEATS - 1)) == 0,
                "burst length must be a power of two");
  OutWordPack<W> pack;
  pack.word = has_pending ? pending_word : (ap_uint<W>)0;
  // Readers consume the full burst even after last.
  pack.last = 1;
  word_stream.write(pack);
  word_count++;

  OutWordPack<W> pad;
  pad.word = 0;
  pad.last = 0;
emit_chunk_pad_loop:
  while (word_count & (BEATS - 1)) {
#pragma HLS PIPELINE II = 1
#pragma HLS LOOP_TRIPCOUNT min = 0 max = BEATS - 1
    word_stream.write(pad);
    word_count++;
  }

  pending_word = 0;
  has_pending = 0;
  word_count = 0;
}

template <int BUFFER_BITS, int PACK_BITS>
inline void append_sequence_header_bits(ap_uint<BUFFER_BITS> &buffer,
                                        BitBufferLen offset,
                                        ap_uint<PACK_BITS> packet,
                                        ap_uint<8> count) {
#pragma HLS INLINE
#ifndef __SYNTHESIS__
  assert(count > 0 && count <= PACK_BITS);
  assert(offset < OUTPUT_AXI_BITS);
#endif
  const ap_uint<clog2(PACK_BITS + 1)> n = count;
  ap_uint<PACK_BITS> payload = 0;
  for (unsigned bit = 0; bit < PACK_BITS; ++bit) {
#pragma HLS UNROLL
    payload[bit] = (bit < n) && packet[bit];
  }
  buffer |= ap_uint<BUFFER_BITS>(payload) << ap_uint<6>(offset);
}

template <unsigned char LL_LOG = FSE_MAX_TABLELOG,
          unsigned char OFF_LOG = FSE_MAX_TABLELOG,
          unsigned char ML_LOG = FSE_MAX_TABLELOG>
void sequence_header_writer_pack(
    const ap_uint<32> block_num,
    hls::stream<NCountsPack<LL_LOG>> &ll_header_bitstream,
    hls::stream<NCountsPack<OFF_LOG>> &off_header_bitstream,
    hls::stream<NCountsPack<ML_LOG>> &ml_header_bitstream,
    hls::stream<SeqHeaderInfo> &ll_size_stream_out,
    hls::stream<SeqHeaderInfo> &off_size_stream_out,
    hls::stream<SeqHeaderInfo> &ml_size_stream_out,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &word_stream) {
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    constexpr unsigned MAX_LOG = LL_LOG > OFF_LOG
        ? (LL_LOG > ML_LOG ? LL_LOG : ML_LOG)
        : (OFF_LOG > ML_LOG ? OFF_LOG : ML_LOG);
    constexpr unsigned PACK_BITS = MAX_LOG + 5;
    static_assert(PACK_BITS <= OUTPUT_AXI_BITS, "header exceeds AXI word width");
    ap_uint<OUTPUT_AXI_BITS - 1 + PACK_BITS> bits_buffer = 0;
    BitBufferLen bits_len = 0;
    OutputAxiWord pending_word = 0;
    ap_uint<1> has_pending = 0;
    ap_uint<32> word_count = 0;

    {
      ap_uint<32> total_bits = 0;
      ap_uint<32> mode = set_compressed;
      NCountsPack<LL_LOG> first_pack = ll_header_bitstream.read();
      if (first_pack.bit_count == FSE_MODE_METADATA_BITS) {
        mode = first_pack.bitstream;
      } else if (first_pack.bit_count != 0) {
        append_sequence_header_bits(bits_buffer, bits_len,
                                    first_pack.bitstream, first_pack.bit_count);
        bits_len += first_pack.bit_count;
        total_bits += first_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }

    ll_header_bitstream_loop:
      while (1) {
#pragma HLS PIPELINE II = 1
        NCountsPack<LL_LOG> ncount_pack = ll_header_bitstream.read();
        if (ncount_pack.bit_count == 0)
          break;

        append_sequence_header_bits(bits_buffer, bits_len,
                                    ncount_pack.bitstream, ncount_pack.bit_count);
        bits_len += ncount_pack.bit_count;
        total_bits += ncount_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }
      ap_uint<4> pad_bits = (8 - (bits_len & 7)) & 7;
      bits_len += pad_bits;
      total_bits += pad_bits;
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }

      SeqHeaderInfo info;
      info.hsize = (total_bits + 7) >> 3;
      info.mode = mode;
      ll_size_stream_out.write(info);
    }

    {
      ap_uint<32> total_bits = 0;
      ap_uint<32> mode = set_compressed;
      NCountsPack<OFF_LOG> first_pack = off_header_bitstream.read();
      if (first_pack.bit_count == FSE_MODE_METADATA_BITS) {
        mode = first_pack.bitstream;
      } else if (first_pack.bit_count != 0) {
        append_sequence_header_bits(bits_buffer, bits_len,
                                    first_pack.bitstream, first_pack.bit_count);
        bits_len += first_pack.bit_count;
        total_bits += first_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }

    off_header_bitstream_loop:
      while (1) {
#pragma HLS PIPELINE II = 1
        NCountsPack<OFF_LOG> ncount_pack = off_header_bitstream.read();
        if (ncount_pack.bit_count == 0)
          break;

        append_sequence_header_bits(bits_buffer, bits_len,
                                    ncount_pack.bitstream, ncount_pack.bit_count);
        bits_len += ncount_pack.bit_count;
        total_bits += ncount_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }
      ap_uint<4> pad_bits = (8 - (bits_len & 7)) & 7;
      bits_len += pad_bits;
      total_bits += pad_bits;
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }

      SeqHeaderInfo info;
      info.hsize = (total_bits + 7) >> 3;
      info.mode = mode;
      off_size_stream_out.write(info);
    }

    {
      ap_uint<32> total_bits = 0;
      ap_uint<32> mode = set_compressed;
      NCountsPack<ML_LOG> first_pack = ml_header_bitstream.read();
      if (first_pack.bit_count == FSE_MODE_METADATA_BITS) {
        mode = first_pack.bitstream;
      } else if (first_pack.bit_count != 0) {
        append_sequence_header_bits(bits_buffer, bits_len,
                                    first_pack.bitstream, first_pack.bit_count);
        bits_len += first_pack.bit_count;
        total_bits += first_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }

    ml_header_bitstream_loop:
      while (1) {
#pragma HLS PIPELINE II = 1
        NCountsPack<ML_LOG> ncount_pack = ml_header_bitstream.read();
        if (ncount_pack.bit_count == 0)
          break;

        append_sequence_header_bits(bits_buffer, bits_len,
                                    ncount_pack.bitstream, ncount_pack.bit_count);
        bits_len += ncount_pack.bit_count;
        total_bits += ncount_pack.bit_count;
        if (bits_len >= OUTPUT_AXI_BITS) {
          emit_out_word<OUTPUT_AXI_BITS>(
              word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
              pending_word, has_pending, word_count);
          bits_buffer >>= OUTPUT_AXI_BITS;
          bits_len -= OUTPUT_AXI_BITS;
        }
      }
      ap_uint<4> pad_bits = (8 - (bits_len & 7)) & 7;
      bits_len += pad_bits;
      total_bits += pad_bits;
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }

      SeqHeaderInfo info;
      info.hsize = (total_bits + 7) >> 3;
      info.mode = mode;
      ml_size_stream_out.write(info);
    }

    if (bits_len != 0)
      emit_out_word<OUTPUT_AXI_BITS>(word_stream,
                                     bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
                                     pending_word, has_pending, word_count);
    emit_last_out_word<OUTPUT_AXI_BITS, SEQ_HEADER_BURST_BEATS>(
        word_stream, pending_word, has_pending, word_count);
  }
}

inline void hold_sequence_word(hls::stream<OutWordPack<SEQ_OUTPUT_AXI_BITS>> &out,
                               SeqOutputAxiWord word, SeqOutputAxiWord &pending,
                               ap_uint<1> &has_pending) {
#pragma HLS INLINE
  if (has_pending) {
    OutWordPack<SEQ_OUTPUT_AXI_BITS> p;
    p.word = pending;
    p.last = 0;
    out.write(p);
  }
  pending = word;
  has_pending = 1;
}

void sequence_bitstream_pack(
    const ap_uint<32> block_num, hls::stream<SequenceEncodePack> &ll_bitstream,
    hls::stream<SequenceEncodePack> &off_bitstream,
    hls::stream<SequenceEncodePack> &ml_bitstream,
    hls::stream<ap_uint<32>> &size_stream_out,
    hls::stream<OutWordPack<SEQ_OUTPUT_AXI_BITS>> &word_stream) {
#pragma HLS INLINE off
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    SeqBitBufferWord bits_buffer = 0;
    SeqBitBufferLen bits_len = 0;
    ap_uint<32> total_bits = 0;
    SeqOutputAxiWord pending_word = 0;
    ap_uint<1> has_pending = 0;

    ap_uint<1> is_init = true;
  sequence_bitstream_loop:
    while (1) {
#pragma HLS PIPELINE II = 1

      SequenceEncodePack ll_pack = ll_bitstream.read();
      SequenceEncodePack off_pack = off_bitstream.read();
      SequenceEncodePack ml_pack = ml_bitstream.read();

      const ap_uint<1> is_eos = (ll_pack.extra_val == (ap_uint<32>)(-1));
      const ap_uint<1> has_extras = !is_eos && !is_init;
      using Value = ap_uint<SEQUENCE_VALUE_WIDTH>;
      using Length = ap_uint<SEQUENCE_LENGTH_WIDTH>;
      using ValuePair = ap_uint<2 * SEQUENCE_VALUE_WIDTH>;
      using ValueGroup = ap_uint<3 * SEQUENCE_VALUE_WIDTH>;
      using ValueLen = ap_uint<clog2(3 * SEQUENCE_VALUE_WIDTH + 1)>;
      constexpr unsigned EXTRA_PAIR_BITS = 2 * SEQUENCE_LL_ML_MAX_EXTRA_BITS;
      constexpr unsigned EXTRA_GROUP_BITS = EXTRA_PAIR_BITS + SEQUENCE_OFF_MAX_EXTRA_BITS;
      using ExtraPair = ap_uint<EXTRA_PAIR_BITS>;
      using ExtraGroup = ap_uint<EXTRA_GROUP_BITS>;
      using ExtraLen = ap_uint<clog2(EXTRA_GROUP_BITS + 1)>;

      const Length len0 = is_eos ? ml_pack.length
                                : is_init ? ll_pack.length : off_pack.length;
      const Length len1 = is_eos ? off_pack.length : ml_pack.length;
      const Length len2 = !is_eos && is_init ? off_pack.length : ll_pack.length;
      Value value0 = is_eos ? ml_pack.value : is_init ? ll_pack.value : off_pack.value;
      Value value1 = is_eos ? off_pack.value : ml_pack.value;
      Value value2 = !is_eos && is_init ? off_pack.value : ll_pack.value;
      if (len0 == 0) value0 = 0;
      if (len1 == 0) value1 = 0;
      if (len2 == 0) value2 = 0;
      const ValueLen len01 = ValueLen(len0) + ValueLen(len1);
      const ValueLen value_len = len01 + ValueLen(len2);
      const ValuePair value01 = ValuePair(value0) | (ValuePair(value1) << len0);
      const ValueGroup values = ValueGroup(value01) | (ValueGroup(value2) << len01);

      const Length ll_extra_len = has_extras ? ll_pack.extra_len : Length(0);
      const Length ml_extra_len = has_extras ? ml_pack.extra_len : Length(0);
      const Length off_extra_len = has_extras ? off_pack.extra_len : Length(0);
      const ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS> ll_extra =
          ll_extra_len != 0 ? ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS>(ll_pack.extra_val)
                            : ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS>(0);
      const ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS> ml_extra =
          ml_extra_len != 0 ? ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS>(ml_pack.extra_val)
                            : ap_uint<SEQUENCE_LL_ML_MAX_EXTRA_BITS>(0);
      const ap_uint<SEQUENCE_OFF_MAX_EXTRA_BITS> off_extra =
          off_extra_len != 0 ? ap_uint<SEQUENCE_OFF_MAX_EXTRA_BITS>(off_pack.extra_val)
                             : ap_uint<SEQUENCE_OFF_MAX_EXTRA_BITS>(0);
      const ExtraLen extra_pair_len = ExtraLen(ll_extra_len) + ExtraLen(ml_extra_len);
      const ExtraLen extra_len = extra_pair_len + ExtraLen(off_extra_len);
      const ExtraPair extra_pair = ExtraPair(ll_extra) | (ExtraPair(ml_extra) << ll_extra_len);
      const ExtraGroup extras = ExtraGroup(extra_pair) | (ExtraGroup(off_extra) << extra_pair_len);

      SeqLocalBits local_bits = SeqLocalBits(values) | (SeqLocalBits(extras) << value_len);
      SeqLocalLen local_len = SeqLocalLen(value_len) + SeqLocalLen(extra_len);
      if (is_eos && !is_init) {
        local_bits |= SeqLocalBits(1) << value_len;
        ++local_len;
      }
      if (!is_eos) is_init = false;
#ifndef __SYNTHESIS__
      assert(ll_extra_len <= SEQUENCE_LL_ML_MAX_EXTRA_BITS);
      assert(ml_extra_len <= SEQUENCE_LL_ML_MAX_EXTRA_BITS);
      assert(off_extra_len <= SEQUENCE_OFF_MAX_EXTRA_BITS);
      assert(local_len <= SEQ_MAX_BITS_PER_CYCLE);
      assert(bits_len < SEQ_OUTPUT_AXI_BITS);
#endif

      bits_buffer |= ((SeqBitBufferWord)local_bits) << bits_len;
      bits_len += local_len;
      total_bits += local_len;

      if (bits_len >= SEQ_OUTPUT_AXI_BITS) {
        hold_sequence_word(
            word_stream, bits_buffer.range(SEQ_OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending);
        bits_buffer >>= SEQ_OUTPUT_AXI_BITS;
        bits_len -= SEQ_OUTPUT_AXI_BITS;
      }

      if (is_eos)
        break;
    }

    if (bits_len != 0)
      hold_sequence_word(
          word_stream, bits_buffer.range(SEQ_OUTPUT_AXI_BITS - 1, 0),
          pending_word, has_pending);
    OutWordPack<SEQ_OUTPUT_AXI_BITS> last;
    last.word = has_pending ? pending_word : (SeqOutputAxiWord)0;
    last.last = 1;
    word_stream.write(last);

    ap_uint<32> total_bytes = (total_bits + 7) >> 3;
    size_stream_out.write(total_bytes);
  }
}

template <unsigned W, unsigned BEATS, unsigned CAP_WORDS>
void limit_sequence_output(const ap_uint<32> block_num,
                           hls::stream<OutWordPack<W>> &in,
                           hls::stream<OutWordPack<W>> &out) {
#pragma HLS INLINE off
  static_assert(BEATS > 0 && CAP_WORDS > 0 && CAP_WORDS % BEATS == 0,
                "sequence slot must hold whole bursts");
  constexpr unsigned CAP_BURSTS = CAP_WORDS / BEATS;
  constexpr unsigned COUNT_BITS = CAP_BURSTS > 1 ? clog2(CAP_BURSTS) : 1;
sequence_limit_blocks:
  for (ap_uint<32> b = 0; b < block_num; ++b) {
    ap_uint<COUNT_BITS> stored = 0;
    ap_uint<1> slot_full = 0, done = 0;
  sequence_limit_bursts:
    while (!done && !slot_full) {
      const bool final_slot_burst = stored == CAP_BURSTS - 1;
    sequence_limit_forward:
      for (unsigned k = 0; k < BEATS; ++k) {
#pragma HLS PIPELINE II = 1
        OutWordPack<W> p;
        p.word = 0;
        p.last = 0;
        if (!done) {
          p = in.read();
          done |= p.last;
        }
        p.last |= final_slot_burst && k == BEATS - 1 && !done;
        out.write(p);
      }
      slot_full = final_slot_burst;
      if (!final_slot_burst) ++stored;
    }
  sequence_limit_discard:
    while (!done) {
#pragma HLS PIPELINE II = 1
      done = in.read().last;
    }
  }
}

void sequence_bitstream_writer_pack(
    const ap_uint<32> block_num, hls::stream<SequenceEncodePack> &ll_bitstream,
    hls::stream<SequenceEncodePack> &off_bitstream,
    hls::stream<SequenceEncodePack> &ml_bitstream,
    hls::stream<ap_uint<32>> &size_stream_out,
    hls::stream<OutWordPack<SEQ_OUTPUT_AXI_BITS>> &word_stream) {
#pragma HLS INLINE
  hls::stream<OutWordPack<SEQ_OUTPUT_AXI_BITS>> uncapped("sequence_uncapped");
#pragma HLS STREAM variable = uncapped depth = 2
  sequence_bitstream_pack(block_num, ll_bitstream, off_bitstream, ml_bitstream,
                          size_stream_out, uncapped);
  limit_sequence_output<SEQ_OUTPUT_AXI_BITS, SEQ_PAYLOAD_BURST_BEATS,
                        SEQ_OUTPUT_WORDS_PER_BLOCK>(block_num, uncapped, word_stream);
}

template <unsigned W>
inline ap_uint<W> header_low_bits(ap_uint<W> value,
                                  ap_uint<clog2(W + 1)> count) {
#pragma HLS INLINE
  const ap_uint<clog2(W + 1)> unused = ap_uint<clog2(W + 1)>(W) - count;
  return value & (ap_uint<W>(-1) >> unused);
}

void literal_header_bitstream_writer_pack(
    const ap_uint<32> block_num,
    hls::stream<NCountsPack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER>>
        &fse_header_bitstream,
    hls::stream<EncodePack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER>>
        &fse_encoded_bitstream,
    hls::stream<ap_uint<9>> &raw_weight_stream,
    hls::stream<ap_uint<32>> &size_stream_out,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &word_stream) {
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {

    constexpr unsigned HEADER_PIECE_BITS = MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 5;
    constexpr unsigned HEADER_BUFFER_BITS = OUTPUT_AXI_BITS + HEADER_PIECE_BITS;
    using HeaderBuffer = ap_uint<HEADER_BUFFER_BITS>;
    using HeaderLen = ap_uint<clog2(HEADER_BUFFER_BITS + 1)>;
    HeaderBuffer bits_buffer = 0;
    HeaderLen bits_len = 0;
    OutputAxiWord pending_word = 0;
    ap_uint<1> has_pending = 0;
    ap_uint<32> word_count = 0;

    ap_uint<8> raw_weight_n = (ap_uint<8>)raw_weight_stream.read();
    ap_uint<4> nibble_hold = 0;
  raw_weight_table_loop:
    for (ap_uint<9> i = 0; i < raw_weight_n; i++) {
#pragma HLS PIPELINE II = 1
      ap_uint<4> w = raw_weight_stream.read();
      ap_uint<1> emit_byte = 0;
      ap_uint<8> byte_val = 0;
      if ((i & 1) == 0) {
        nibble_hold = w;
        if (i == (ap_uint<9>)(raw_weight_n - 1)) {
          byte_val = (ap_uint<8>)w << 4;
          emit_byte = 1;
        }
      } else {
        byte_val = ((ap_uint<8>)nibble_hold << 4) | w;
        emit_byte = 1;
      }
      if (emit_byte) {
        bits_buffer |= HeaderBuffer(byte_val) << bits_len;
        bits_len += 8;
      }
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }
    }

    if (bits_len != 0)
      emit_out_word<OUTPUT_AXI_BITS>(word_stream,
          bits_buffer.range(OUTPUT_AXI_BITS - 1, 0), pending_word, has_pending, word_count);
    bits_buffer = 0;
    bits_len = 0;
  pad_to_fse_payload:
    while (word_count + (ap_uint<32>)has_pending < frame_assembly::TABLE_FSE_OFFSET / OUTPUT_AXI_BYTES) {
#pragma HLS PIPELINE II = 1
      emit_out_word<OUTPUT_AXI_BITS>(word_stream, (OutputAxiWord)0,
          pending_word, has_pending, word_count);
    }

    ap_uint<32> total_bits = 0;
  header_bitstream_loop:
    while (1) {
#pragma HLS PIPELINE II = 1
      NCountsPack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER> ncount_pack =
          fse_header_bitstream.read();
      if (ncount_pack.bit_count == 0) {
        ap_uint<9> pad_bits = (8 - (bits_len & 7)) & 7;
        bits_len += pad_bits;
        total_bits += pad_bits;
        break;
      }

#ifndef __SYNTHESIS__
      assert(ncount_pack.bit_count <= HEADER_PIECE_BITS);
#endif
      const ap_uint<clog2(HEADER_PIECE_BITS + 1)> count = ncount_pack.bit_count;
      const ap_uint<HEADER_PIECE_BITS> payload =
          header_low_bits<HEADER_PIECE_BITS>(ncount_pack.bitstream, count);
      bits_buffer |= HeaderBuffer(payload) << bits_len;
      bits_len += count;
      total_bits += count;
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }
    }

  fse_encoded_bitstream_loop:
    while (1) {
#pragma HLS PIPELINE II = 1
      EncodePack<MAX_FSE_TABLELOG_FOR_HUFF_HEADER> pack =
          fse_encoded_bitstream.read();
      if (pack.value == (ap_uint<MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 1>)(-1)) {
        break;
      }
      if (pack.length != 0) {
#ifndef __SYNTHESIS__
        assert(pack.length <= MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 1);
#endif
        constexpr unsigned VALUE_BITS = MAX_FSE_TABLELOG_FOR_HUFF_HEADER + 1;
        const ap_uint<clog2(VALUE_BITS + 1)> count = pack.length;
        bits_buffer |= HeaderBuffer(header_low_bits<VALUE_BITS>(pack.value, count)) << bits_len;
        bits_len += count;
        total_bits += count;
      }

      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }
    }

    if (total_bits) {
      bits_buffer |= HeaderBuffer(1) << bits_len;
      ++bits_len;
      total_bits++;
      if (bits_len >= OUTPUT_AXI_BITS) {
        emit_out_word<OUTPUT_AXI_BITS>(
            word_stream, bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
            pending_word, has_pending, word_count);
        bits_buffer >>= OUTPUT_AXI_BITS;
        bits_len -= OUTPUT_AXI_BITS;
      }
    }

    if (bits_len != 0)
      emit_out_word<OUTPUT_AXI_BITS>(word_stream,
                                     bits_buffer.range(OUTPUT_AXI_BITS - 1, 0),
                                     pending_word, has_pending, word_count);
    emit_last_out_word<OUTPUT_AXI_BITS, LIT_HEADER_BURST_BEATS>(
        word_stream, pending_word, has_pending, word_count);
    ap_uint<32> total_bytes = (total_bits + 7) >> 3;

    ap_uint<1> fse_degenerate = raw_weight_stream.read()[0];

    size_stream_out.write(((ap_uint<32>)raw_weight_n << 24) |
                          ((ap_uint<32>)fse_degenerate << 23) |
                          (total_bytes & 0x7FFFFF));
  }
}

void raw_literal_writer_pack(
    const ap_uint<32> block_num, hls::stream<LiteralPack> &raw_literal_stream,
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &word_stream) {
raw_literal_block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    ap_uint<8> lane = 0;
    OutputAxiWord word = 0;
    OutputAxiWord pending_word = 0;
    ap_uint<1> has_pending = 0;
    ap_uint<32> word_count = 0;

  raw_literal_writer_loop:
    while (1) {
#pragma HLS PIPELINE II = 1
      LiteralPack lit = raw_literal_stream.read();
      if (lit.end)
        break;

      OutputAxiWord next_word =
          word | ((OutputAxiWord)lit.literal << (((ap_uint<9>)lane) << 3));
      if (lane == OUTPUT_AXI_BYTES - 1) {
        emit_out_word<OUTPUT_AXI_BITS>(word_stream, next_word, pending_word,
                                       has_pending, word_count);
        lane = 0;
        word = 0;
      } else {
        lane++;
        word = next_word;
      }
    }

    if (lane != 0)
      emit_out_word<OUTPUT_AXI_BITS>(word_stream, word, pending_word,
                                     has_pending, word_count);
    emit_last_out_word<OUTPUT_AXI_BITS, RAW_LITERAL_BURST_BEATS>(
        word_stream, pending_word, has_pending, word_count);
  }
}

#if ZSTD_MULTI_ENGINE
template <unsigned int NENG>
void raw_prefix_stream_mux(
    const ap_uint<32> block_count[NENG], const ap_uint<32> base_block[NENG],
    hls::stream<BlockTask> task_in[NENG],
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> word_stream[NENG],
    hls::stream<RawPrefixPatch> &patches, hls::stream<OutWordPack<OUTPUT_AXI_BITS>> &out) {
#pragma HLS INLINE off
  constexpr unsigned WB = OUTPUT_AXI_BYTES;
  constexpr unsigned BEATS = RAW_LITERAL_BURST_BEATS;
  constexpr unsigned PREFIX = frame_assembly::RAW_PREFIX;
  constexpr unsigned STRIDE = RAW_LITERAL_OUTPUT_STRIDE;
  static_assert(PREFIX % WB == 0, "raw prefix word alignment");
  ap_uint<32> block_i[NENG], chunk[NENG], gid[NENG], completed_gid[NENG];
  ap_uint<1> have_task[NENG], completed_any[NENG];
#pragma HLS ARRAY_PARTITION variable = block_i complete
#pragma HLS ARRAY_PARTITION variable = chunk complete
#pragma HLS ARRAY_PARTITION variable = gid complete
#pragma HLS ARRAY_PARTITION variable = completed_gid complete
#pragma HLS ARRAY_PARTITION variable = have_task complete
#pragma HLS ARRAY_PARTITION variable = completed_any complete
  ap_uint<32> remaining = 0;
  for (unsigned e = 0; e < NENG; ++e) {
#pragma HLS UNROLL
    block_i[e] = chunk[e] = gid[e] = completed_gid[e] = 0;
    have_task[e] = completed_any[e] = 0;
    remaining += block_count[e];
  }
  RawPrefixPatch pending;
  bool have_pending = false;
  while (remaining) {
    ap_uint<32> choice = 0;
    ap_uint<1> have = 0;
  raw_prefix_wait_ready:
    while (!have) {
#pragma HLS PIPELINE II = 1
      ap_uint<NENG + 1> ready = 0;
      ready[0] = have_pending && completed_any[pending.producer()] &&
                 completed_gid[pending.producer()] >= pending.index();
      for (unsigned e = 0; e < NENG; ++e) {
#pragma HLS UNROLL
        ready[e + 1] = block_i[e] < block_count[e] && have_task[e] &&
                       chunk_ready<BEATS>(word_stream[e]);
      }
      select_lowest_ready<NENG + 1>(ready, choice, have);

      if (!have_pending && !patches.empty()) {
        pending = patches.read();
        have_pending = true;
      }
      for (unsigned e = 0; e < NENG; ++e) {
#pragma HLS UNROLL
        if (block_i[e] < block_count[e] && !have_task[e] && !task_in[e].empty()) {
          gid[e] = task_in[e].read().global_block_id;
          have_task[e] = 1;
        }
      }
    }
    if (choice == 0) {
      stream_prefix_line<OUTPUT_AXI_BITS>(base_block[pending.producer()], STRIDE, pending, out);
      have_pending = false;
      --remaining;
      continue;
    }
    const ap_uint<32> sel = choice - 1;
    const ap_uint<64> address =
        ((ap_uint<64>)base_block[sel] + gid[sel]) * (STRIDE / WB) +
        PREFIX / WB + chunk[sel] * BEATS;
    OutWordPack<OUTPUT_AXI_BITS> command;
    command.word = address; command.last = 0;
    out.write(command);
    ap_uint<1> last = 0;
    for (unsigned k = 0; k < BEATS; ++k) {
#pragma HLS PIPELINE II = 1
      const OutWordPack<OUTPUT_AXI_BITS> p = word_stream[sel].read();
      out.write(p);
      last |= p.last;
    }
    if (last) {
      completed_any[sel] = 1;
      completed_gid[sel] = gid[sel];
      ++block_i[sel];
      chunk[sel] = 0;
      have_task[sel] = 0;
    } else ++chunk[sel];
  }
  OutWordPack<OUTPUT_AXI_BITS> end;
  end.word = (ap_uint<64>)-1; end.last = 1;
  out.write(end);
}
template <unsigned int NENG>
void raw_axi_word_writer_multi(
    const ap_uint<32> block_count[NENG], const ap_uint<32> base_block[NENG],
    hls::stream<BlockTask> task_in[NENG],
    hls::stream<OutWordPack<OUTPUT_AXI_BITS>> words[NENG],
    hls::stream<RawPrefixPatch> &patches, OutputAxiWord *out) {
#pragma HLS INLINE
  hls::stream<OutWordPack<OUTPUT_AXI_BITS>> packets("raw_prefix_packets");
#pragma HLS STREAM variable = packets depth = 2
  raw_prefix_stream_mux<NENG>(block_count, base_block, task_in, words, patches, packets);
  packet_axi_writer<OUTPUT_AXI_BITS, RAW_LITERAL_BURST_BEATS>(packets, out);
}

#endif

template <typename MetaOut>
void meta_writer(const ap_uint<32> src_size, const ap_uint<32> block_num,
                 hls::stream<ap_uint<SEQ_COUNT_WIDTH>> &sequence_count_stream,
                 hls::stream<ap_uint<32>> &literal_size_stream,
                 hls::stream<ap_uint<8>> &literal_mode_stream,
                 hls::stream<ap_uint<2>> &literal_repeat_flag_stream,
                 hls::stream<ap_uint<1>> &first_block_stream,
                 hls::stream<ap_uint<32>> &literal_header_size_stream,
                 hls::stream<ap_uint<32>> &literal_encoded_size_stream1,
                 hls::stream<ap_uint<32>> &literal_encoded_size_stream2,
                 hls::stream<ap_uint<32>> &literal_encoded_size_stream3,
                 hls::stream<ap_uint<32>> &literal_encoded_size_stream4,
                 hls::stream<SeqHeaderInfo> &ll_hsize_stream,
                 hls::stream<SeqHeaderInfo> &off_hsize_stream,
                 hls::stream<SeqHeaderInfo> &ml_hsize_stream,
                 hls::stream<ap_uint<32>> &seq_size_stream,
                 hls::stream<BlockTask> &task_stream,
                 hls::stream<TablePrefixPatch> &table_patch,
                 hls::stream<EncodedPrefixPatch> &encoded_patch,
                 hls::stream<RawPrefixPatch> &raw_patch,
                 hls::stream<SequencePrefixPatch> &sequence_patch,
                 MetaOut &out_meta) {
  uint8_t whole_table_stale[HUF_REPEAT_CONTEXTS];
#pragma HLS ARRAY_PARTITION variable = whole_table_stale complete dim = 1
  ap_uint<1> table_stale[HUF_REPEAT_CONTEXTS];
#pragma HLS ARRAY_PARTITION variable = table_stale complete dim = 1
init_table_stale:
  for (unsigned int c = 0; c < HUF_REPEAT_CONTEXTS; c++) {
#pragma HLS UNROLL
    table_stale[c] = 0;
    whole_table_stale[c] = 0;
  }
block_loop:
  for (ap_uint<32> block_i = 0; block_i < block_num; block_i++) {
    const BlockTask task = task_stream.read();
    const HufRepeatCtx ctx = (HufRepeatCtx)task.prod_id;
    BlockEncodingStats meta = {};
    if (first_block_stream.read())
      table_stale[ctx] = 0;
    meta.seq_count = sequence_count_stream.read();
    meta.lit_size = literal_size_stream.read();
    ap_uint<8> lit_mode = literal_mode_stream.read();
    ap_uint<2> lit_table_sel = literal_repeat_flag_stream.read();
    if (lit_mode == set_compressed) {
      if (lit_table_sel == HUF_TABLE_SEL_REPEAT) {
        lit_mode = set_repeat;
      } else if (lit_table_sel == HUF_TABLE_SEL_RAW) {
        lit_mode = set_basic;
      }
    }
    const ap_uint<8> encoded_literal_mode = lit_mode;
    ap_uint<32> lit_header_packed = literal_header_size_stream.read();
    ap_uint<9> raw_weight_n = lit_header_packed >> 24;
    ap_uint<1> fse_degenerate = lit_header_packed[23];
    ap_uint<23> fse_header_size = lit_header_packed & 0x7FFFFF;
    ap_uint<9> raw_header_size = (raw_weight_n + 1) >> 1;
    ap_uint<1> raw_valid = (raw_weight_n != 0) && (raw_weight_n <= 128);
    ap_uint<1> fse_valid =
        (!fse_degenerate) && (fse_header_size > 1) && (fse_header_size < 128);
    ap_uint<1> use_raw_table =
        raw_valid &&
        (!fse_valid || (ap_uint<23>)raw_header_size <= fse_header_size);
    ap_uint<32> lit_header_content_size = use_raw_table
                                              ? (ap_uint<32>)raw_header_size
                                              : (ap_uint<32>)fse_header_size;
    meta.lit_header_size = ((ap_uint<32>)use_raw_table << 25) |
                           ((ap_uint<32>)raw_weight_n << 16) |
                           (ap_uint<32>)(fse_header_size & 0xFFFF);
    meta.lit_encoded1_size = literal_encoded_size_stream1.read();
    meta.lit_encoded2_size = literal_encoded_size_stream2.read();
    meta.lit_encoded3_size = literal_encoded_size_stream3.read();
    meta.lit_encoded4_size = literal_encoded_size_stream4.read();

    const ap_uint<32> encoded_literal_size =
        (ap_uint<32>)meta.lit_encoded1_size +
        (ap_uint<32>)meta.lit_encoded2_size +
        (ap_uint<32>)meta.lit_encoded3_size +
        (ap_uint<32>)meta.lit_encoded4_size;
    const ap_uint<32> jump_table_size =
        meta.lit_encoded2_size != 0 ? (ap_uint<32>)6 : (ap_uint<32>)0;
    const ap_uint<32> huf_table_size =
        lit_mode == set_compressed ? (ap_uint<32>)(lit_header_content_size + 1)
                                   : (ap_uint<32>)0;
    const ap_uint<32> compressed_literal_size =
        encoded_literal_size + jump_table_size + huf_table_size;

    const ap_uint<32> literal_min_gain = (meta.lit_size >> 6) + 2;
    const ap_uint<32> max_compressed_literal_size =
        meta.lit_size > literal_min_gain
            ? (ap_uint<32>)(meta.lit_size - literal_min_gain)
            : (ap_uint<32>)0;
    const ap_uint<1> misses_literal_min_gain =
        compressed_literal_size >= max_compressed_literal_size;

    ap_uint<1> header_untransmittable = (!use_raw_table) && (!fse_valid);
    if (lit_mode == set_compressed) {
      if (header_untransmittable || misses_literal_min_gain) {
        lit_mode = set_basic;
        table_stale[ctx] = 1;
      } else {
        table_stale[ctx] = 0;
      }
    } else if (lit_mode == set_repeat) {
      if (table_stale[ctx] || misses_literal_min_gain) {
        lit_mode = set_basic;
      }
    }
    meta.lit_mode = lit_mode;

    SeqHeaderInfo ll_info = ll_hsize_stream.read();
    SeqHeaderInfo off_info = off_hsize_stream.read();
    SeqHeaderInfo ml_info = ml_hsize_stream.read();
    meta.ll_hsize = ll_info.hsize;
    meta.off_hsize = off_info.hsize;
    meta.ml_hsize = ml_info.hsize;
    ap_uint<8> seq_modes = 0;
    seq_modes.range(1, 0) = ll_info.mode.range(1, 0);
    seq_modes.range(3, 2) = off_info.mode.range(1, 0);
    seq_modes.range(5, 4) = ml_info.mode.range(1, 0);
    meta.seq_modes = seq_modes;
    meta.seq_size = seq_size_stream.read();

    const frame_assembly::PreparedBlock prepared = frame_assembly::prepare(
        meta, encoded_literal_mode, block_i, task.global_block_id, task.prod_id,
        task.block_size, task.local_block_id == 0, task.is_last_block != 0,
        task.file_size, task.dict_id, WINDOW_LOG, ZSTD_BLOCK_SIZE,
        whole_table_stale[ctx]);
#pragma HLS ARRAY_PARTITION variable = prepared.output.literal_size complete dim = 1
    table_patch.write(TablePrefixPatch::pack(prepared.table));
    encoded_patch.write(EncodedPrefixPatch::pack(prepared.encoded));
    raw_patch.write(RawPrefixPatch::pack(prepared.raw));
    sequence_patch.write(SequencePrefixPatch::pack(prepared.sequence));
    meta_store(out_meta, task.global_block_id, prepared.output);
  }
}

#if ZSTD_MULTI_ENGINE
template <unsigned int NSETS>
void meta_axi_writer_multi(const ap_uint<32> block_num[NSETS],
                           const ap_uint<32> base_block[NSETS],
                           hls::stream<MetaSlot> slot_in[NSETS],
                           AssemblyPlan *out_meta) {
#pragma HLS INLINE off
  static_assert(NSETS > 0, "meta writer needs at least one set");
  constexpr unsigned int SET_BITS = NSETS > 1 ? clog2(NSETS) : 1;
  ap_uint<32> remaining[NSETS];
#pragma HLS ARRAY_PARTITION variable = remaining complete dim = 1

  ap_uint<NSETS> active = 0;
meta_multi_init_loop:
  for (unsigned int s = 0; s < NSETS; s++) {
#pragma HLS UNROLL
    remaining[s] = block_num[s];
    active[s] = (block_num[s] != 0);
  }

  ap_uint<SET_BITS> next_set = 0;
meta_multi_arb_loop:
  while (active != 0) {
#pragma HLS PIPELINE off
    const unsigned int s = next_set.to_uint();
    if (active[s] && !slot_in[s].empty()) {
      const MetaSlot slot = slot_in[s].read();
      out_meta[base_block[s] + slot.index] = slot.meta;
      const ap_uint<32> left = remaining[s] - 1;
      remaining[s] = left;
      if (left == 0)
        active[s] = 0;
    }
    next_set = (s == NSETS - 1) ? ap_uint<SET_BITS>(0)
                               : ap_uint<SET_BITS>(next_set + 1);
  }
}
#endif
