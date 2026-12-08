#pragma once
#include "lz77_2x.hpp"
#if ZSTD_ENABLE_DICTIONARY && ZSTD_LZ77_2X
using Md2Size = ap_uint<DICT_CAPACITY_LOG + 1>;
constexpr unsigned MD2_BANK_WORDS = (DICT_WINDOW_PACK_WORDS + 1) / 2;
using Md2Row = ap_uint<(DICT_CAPACITY_LOG > 4 ? DICT_CAPACITY_LOG - 4 : 1)>;

struct Md2ReadAddress {
  me2_position_t virtual_pos = 0;
  Me2ReadAddress src{};
  Md2Row dict_even = 0, dict_odd = 0;
  ap_uint<3> dict_phase = 0;
  ap_uint<1> dict_first_odd = 0, is_dict0 = 0, is_dict1 = 0;
};

static Md2ReadAddress md2_read_address(me2_position_t pos, Md2Size size) {
#pragma HLS INLINE
  Md2ReadAddress a;
  a.virtual_pos = pos;
  a.src = me2_read_address<0>(ap_uint<WINDOW_LOG>(pos - size));
  a.dict_even = Md2Row(((pos + 8) >> 4) & (MD2_BANK_WORDS - 1));
  a.dict_odd = Md2Row((pos >> 4) & (MD2_BANK_WORDS - 1));
  a.dict_phase = pos.range(2, 0);
  a.dict_first_odd = pos[3];
  a.is_dict0 = pos < size;
  a.is_dict1 = pos + 1 < size;
  return a;
}

struct DictPreparedMatch2 {
  MatchCandidate lane0{}, lane1{};
  Me2CandidateHistory history{};
  Md2ReadAddress address0{}, address1{};
};

static Me2CandidateHistory me2_candidate_history(me2_position_t,
                                                 const DictPreparedMatch2 &p) {
#pragma HLS INLINE
  return p.history;
}

static DictPreparedMatch2
md2_prepare_candidates(me2_position_t p, const MatchCandidatePack2 &c, Md2Size size) {
#pragma HLS INLINE
  return DictPreparedMatch2{c.lane0, c.lane1, me2_candidate_history(p, c),
                            md2_read_address(me2_position_t(c.lane0.pos) + 4, size),
                            md2_read_address(me2_position_t(c.lane1.pos) + 3, size)};
}

template <int INST = 0, typename CandidatePack = DictPreparedMatch2>
void match_extension_dict_2x(const ap_uint<32> num_files, const ap_uint<32> dict_size,
                             hls::stream<DictHashTableWord> &dict_words,
                             hls::stream<FileInfo> &info_in,
                             hls::stream<Lz77BytePack2> &byte_stream_in,
                             hls::stream<CandidatePack> &match_candidate_stream,
                             hls::stream<SeqDataPack> &sequence_stream_out,
                             hls::stream<LiteralPack2> &literal_stream_out) {
#pragma HLS INLINE off
  static window_word_t window_even[ME2_BANK_WORDS] = {};
  static window_word_t window_odd[ME2_BANK_WORDS] = {};
#pragma HLS bind_storage variable = window_even type = RAM_S2P impl = URAM latency = 3
#pragma HLS bind_storage variable = window_odd type = RAM_S2P impl = URAM latency = 3
  static window_word_t dict_even[MD2_BANK_WORDS] = {}, dict_odd[MD2_BANK_WORDS] = {};
#pragma HLS bind_storage variable = dict_even type = RAM_S2P impl = URAM latency = 3
#pragma HLS bind_storage variable = dict_odd type = RAM_S2P impl = URAM latency = 3
  static Md2Size stored_dict_size = 0;
  static ap_uint<8> dict_tail[ME2_HISTORY_BYTES] = {};
#pragma HLS ARRAY_PARTITION variable = dict_tail complete
  if (dict_size != 0) {
    stored_dict_size = dict_size;
    for (unsigned j = 0; j < ME2_HISTORY_BYTES; ++j) {
#pragma HLS UNROLL
      dict_tail[j] = 0;
    }
  md2_load_dictionary:
    for (ap_uint<32> i = 0; i < (dict_size + 63) / 64; ++i) {
      const DictHashTableWord word = dict_words.read();
    md2_load_words:
      for (unsigned j = 0; j < 8; ++j) {
#pragma HLS PIPELINE II=1
        const ap_uint<32> wi = i * 8 + j;
        const window_word_t w = word.range(64 * j + 63, 64 * j);
        if (wi < DICT_WINDOW_PACK_WORDS) {
          if (wi[0])
            dict_odd[wi >> 1] = w;
          else
            dict_even[wi >> 1] = w;
        }
      }
    }
  md2_load_tail:
    for (ap_uint<5> i = 0; i < ME2_HISTORY_BYTES / 2; ++i) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=dict_tail inter false
      const me2_position_t pos =
          me2_position_t(stored_dict_size) - 2 * (me2_position_t(i) + 1);
      const Md2ReadAddress a = md2_read_address(pos, stored_dict_size);
      const ap_uint<16> pair = me2_align_pair(
          dict_even[a.dict_even], dict_odd[a.dict_odd], a.dict_phase, a.dict_first_odd);
      dict_tail[2 * i] =
          stored_dict_size > 2 * i ? ap_uint<8>(pair.range(15, 8)) : ap_uint<8>(0);
      dict_tail[2 * i + 1] =
          stored_dict_size > 2 * i + 1 ? ap_uint<8>(pair.range(7, 0)) : ap_uint<8>(0);
    }
  }
  ap_uint<8> history[ME2_HISTORY_BYTES];
#pragma HLS ARRAY_PARTITION variable = history complete dim = 1
#ifndef __SYNTHESIS__
  MatchExtension2xProfile profile;
#endif

me2_file_loop:
  for (ap_uint<32> file_i = 0; file_i < num_files; ++file_i) {
    const FileInfo fi = info_in.read();
  me2_history_clear:
    for (unsigned j = 0; j < ME2_HISTORY_BYTES; ++j) {
#pragma HLS UNROLL
      history[j] = dict_tail[j];
    }
    window_word_t write_pack = 0;

  me2_block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; ++block_i) {
      const ap_uint<32> block_size = block_i + 1 == fi.block_num
                                         ? fi.last_block_size
                                         : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      const me2_position_t block_base =
          (me2_position_t)stored_dict_size +
          (me2_position_t)block_i * (me2_position_t)ZSTD_BLOCK_SIZE;
      const me2_position_t block_end = block_base + block_size;
      ap_uint<BLOCK_LOG + 1> pos = 0;
      ap_uint<1> in_match = 0;
      ap_uint<BLOCK_LOG + 1> match_len = 0;
      ap_uint<POSITION_BITS> match_start = 0, match_ref = 0;
      ap_uint<POSITION_BITS> anchor = (ap_uint<POSITION_BITS>)block_base;
      ap_uint<1> use_history = 0, offset_one = 0;
      ap_uint<ME2_HISTORY_BITS> hist_distance = 0;

      Lz77BytePack2 held_bytes{0};
      CandidatePack held_candidates{};
      if (block_size != 0) {
        held_bytes = byte_stream_in.read();
        held_candidates = match_candidate_stream.read();
      }
      const ap_uint<BLOCK_LOG + 1> last_pair_pos =
          block_size == 0 ? (ap_uint<BLOCK_LOG + 1>)0
                          : (ap_uint<BLOCK_LOG + 1>)((block_size - 1) & ~1u);

      window_word_t pf_even_w0 = 0, pf_odd_w0 = 0;
      window_word_t pf_dict_even0 = 0, pf_dict_odd0 = 0;
      ap_uint<3> pf_dict_phase0 = 0;
      ap_uint<1> pf_dict_odd_bank0 = 0, pf_is_dict0 = 0, pf_is_dict1 = 0;
      Md2ReadAddress read_address = md2_read_address(0, stored_dict_size);
      ap_uint<16> pf_pair1 = 0, pf_pair2 = 0;
      ap_uint<3> pf_phase0 = 0;
      ap_uint<1> pf_odd0 = 0;
      me2_position_t pf_target0 = 0, pf_target1 = 0, pf_target2 = 0;
      ap_uint<1> pf_valid0 = 0, pf_valid1 = 0, pf_valid2 = 0;

      me2_row_t read_even_row = 0, read_odd_row = 0;
      ap_uint<3> read_phase = 0;
      ap_uint<1> read_first_odd = 0;
      me2_position_t request_target = 0;
      me2_position_t request_source = 0;
      ap_uint<1> request_running = 0;

      me2_row_t pending_write_row = 0;
      ap_uint<1> pending_write_even = 0, pending_write_odd = 0;

    match_extension_2x_loop:
      while (pos < block_size) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = window_even inter false
#pragma HLS DEPENDENCE variable = window_odd inter false
#ifndef __SYNTHESIS__
        ++profile.iterations;
#endif
        const window_word_t raw_even = window_even[read_even_row];
        const window_word_t raw_odd = window_odd[read_odd_row];
        const window_word_t raw_dict_even = dict_even[read_address.dict_even];
        const window_word_t raw_dict_odd = dict_odd[read_address.dict_odd];

        if (pending_write_even)
          window_even[pending_write_row] = write_pack;
        if (pending_write_odd)
          window_odd[pending_write_row] = write_pack;
#ifndef __SYNTHESIS__
        if (pending_write_even || pending_write_odd)
          ++profile.window_writes_committed;
#endif

        const ap_uint<8> byte0 = held_bytes.bytes.range(7, 0);
        const ap_uint<8> byte1 = held_bytes.bytes.range(15, 8);
        const ap_uint<1> has_second = pos + 1 < block_size;
        const me2_position_t current = block_base + pos;
        const ap_uint<1> c0 = held_candidates.lane0.valid;
        const ap_uint<1> c1 = has_second && held_candidates.lane1.valid;

        const ap_uint<1> guaranteed0 = match_len < MIN_MATCH_BYTE;
        const ap_uint<1> guaranteed1 = match_len < MIN_MATCH_BYTE - 1;
        const ap_uint<1> ref_ready = pf_valid2 && pf_target2 == current;
        const ap_uint<1> needs_reference =
            in_match && !use_history && (!guaranteed0 || (has_second && !guaranteed1));
        const ap_uint<1> consume = !needs_reference || ref_ready;
        const ap_uint<1> refill = consume && pos != last_pair_pos;

        const ap_uint<16> hist_pair = me2_history_pair(history, hist_distance);
        const ap_uint<8> hist0 = hist_pair.range(7, 0);
        const ap_uint<8> hist1 =
            offset_one ? byte0 : (ap_uint<8>)hist_pair.range(15, 8);
        const ap_uint<1> equal0 =
            guaranteed0 ||
            (use_history ? byte0 == hist0 : byte0 == pf_pair2.range(7, 0));
        const ap_uint<1> equal1 =
            !has_second || guaranteed1 ||
            (use_history ? byte1 == hist1 : byte1 == pf_pair2.range(15, 8));

        const ap_uint<1> ended0 = in_match && !equal0;
        const ap_uint<1> ended1 = in_match && equal0 && !equal1;
        const ap_uint<1> alive0 = in_match && equal0;
        const ap_uint<1> search0 = !in_match || !equal0;
        const ap_uint<1> search_lane1 = alive0 ? (ap_uint<1>)!equal1 : (ap_uint<1>)!c0;
        const ap_uint<1> literal0 = search0 && !c0;
        const ap_uint<1> literal1 = has_second && search_lane1 && !c1;
        const ap_uint<1> eligible0 = consume && c0;
        const ap_uint<1> eligible1 = consume && c1;
        const ap_uint<1> take0 = eligible0 && !alive0;
        const ap_uint<1> take1 = alive0 ? (ap_uint<1>)(eligible1 && !equal1)
                                        : (ap_uint<1>)(eligible1 && !c0);
        const ap_uint<1> restarted = alive0 ? (ap_uint<1>)(eligible1 && !equal1)
                                            : (ap_uint<1>)(eligible0 || eligible1);
        const ap_uint<1> continuing = alive0 && equal1;

        const me2_position_t current1 = current + 1;
        const Me2CandidateHistory candidate_history =
            me2_candidate_history(current, held_candidates);
        const ap_uint<1> new_hist0 = candidate_history.history0;
        const ap_uint<1> new_hist1 = candidate_history.history1;
        const ap_uint<ME2_HISTORY_BITS> new_distance0 = candidate_history.distance0;
        const ap_uint<ME2_HISTORY_BITS> new_distance1 = candidate_history.distance1;
        const ap_uint<1> new_one0 = candidate_history.one0,
                         new_one1 = candidate_history.one1;
        const ap_uint<BLOCK_LOG + 1> length_plus_one = match_len + 1;
        const ap_uint<BLOCK_LOG + 1> length_plus_two = match_len + 2;
        const ap_uint<BLOCK_LOG + 1> length_extended =
            has_second ? length_plus_two : length_plus_one;
        const ap_uint<BLOCK_LOG + 1> length_continued =
            consume ? length_extended : match_len;
        const ap_uint<BLOCK_LOG + 1> length_start0 = has_second ? 2 : 1;
        const ap_uint<1> inactive_or_held = consume ? (ap_uint<1>)0 : in_match;
        const Md2ReadAddress addr0 = held_candidates.address0;
        const Md2ReadAddress addr1 = held_candidates.address1;
        const Md2ReadAddress addr_step =
            md2_read_address(request_source + 2, stored_dict_size);
        const me2_position_t restart_target = current + 4;
        const me2_position_t step_target = request_target + 2;
        const ap_uint<1> step_running = request_running && (!consume || continuing);

        const me2_position_t local_current =
            (me2_position_t)block_i * ZSTD_BLOCK_SIZE + pos;
        const ap_uint<1> complete_word = local_current.range(2, 0) == 6 && has_second;
        pending_write_row = (me2_row_t)(local_current >> 4);
        pending_write_even = consume && complete_word && !local_current[3];
        pending_write_odd = consume && complete_word && local_current[3];
#ifndef __SYNTHESIS__
        if (pending_write_even || pending_write_odd)
          ++profile.window_writes_queued;
#endif

        if (consume) {
#ifndef __SYNTHESIS__
          profile.consumed_bytes += has_second ? 2 : 1;
#endif
          if (ended0 || ended1) {
            const ap_uint<BLOCK_LOG + 1> completed_len =
                ended1 ? length_plus_one : match_len;
            sequence_stream_out.write(
                SeqDataPack{match_start, match_ref, anchor, completed_len});
            anchor = (ap_uint<POSITION_BITS>)(ended1 ? current1 : current);
          }
          if (literal0 || literal1) {
            LiteralPack2 out{0, (ap_uint<2>)(literal0 + (ap_uint<2>)literal1), 0};
            out.bytes.range(7, 0) = literal0 ? byte0 : byte1;
            if (literal0 && literal1)
              out.bytes.range(15, 8) = byte1;
            literal_stream_out.write(out);
          }
          const window_word_t next_pack =
              (write_pack >> 16) |
              ((window_word_t)held_bytes.bytes << (WINDOW_PACK_BITS - 16));
          write_pack = next_pack;
        me2_history_shift:
          for (unsigned j = ME2_HISTORY_BYTES - 1; j >= 2; --j) {
#pragma HLS UNROLL
            history[j] = history[j - 2];
          }
          history[1] = byte0;
          history[0] = byte1;
          pos += 2;
        }
#ifndef __SYNTHESIS__
        else {
          ++profile.reference_waits;
        }
#endif

        match_len = me2_choose_transition<BLOCK_LOG + 1>(
            alive0, equal1, eligible0, eligible1, length_start0,
            (ap_uint<BLOCK_LOG + 1>)1, match_len, length_continued);
        in_match = me2_choose_transition<1>(alive0, equal1, eligible0, eligible1,
                                            (ap_uint<1>)1, (ap_uint<1>)1,
                                            inactive_or_held, (ap_uint<1>)1);
        hist_distance = me2_choose_after_compare<ME2_HISTORY_BITS>(
            alive0, equal1, eligible0, eligible1, new_distance0, new_distance1,
            hist_distance);
        match_start = me2_choose_after_compare<POSITION_BITS>(
            alive0, equal1, eligible0, eligible1, current, current1, match_start);
        match_ref = me2_choose_after_compare<POSITION_BITS>(
            alive0, equal1, eligible0, eligible1, held_candidates.lane0.pos,
            held_candidates.lane1.pos, match_ref);
        use_history = me2_choose_after_compare<1>(alive0, equal1, eligible0, eligible1,
                                                  new_hist0, new_hist1, use_history);
        offset_one = me2_choose_after_compare<1>(alive0, equal1, eligible0, eligible1,
                                                 new_one0, new_one1, offset_one);

        pf_pair2 = pf_pair1;
        const ap_uint<16> source_pair =
            me2_align_pair(pf_even_w0, pf_odd_w0, pf_phase0, pf_odd0);
        const ap_uint<16> dictionary_pair = me2_align_pair(
            pf_dict_even0, pf_dict_odd0, pf_dict_phase0, pf_dict_odd_bank0);
        pf_pair1.range(7, 0) =
            pf_is_dict0 ? dictionary_pair.range(7, 0) : source_pair.range(7, 0);
        pf_pair1.range(15, 8) =
            pf_is_dict1 ? dictionary_pair.range(15, 8) : source_pair.range(15, 8);
        pf_dict_even0 = raw_dict_even;
        pf_dict_odd0 = raw_dict_odd;
        pf_dict_phase0 = read_address.dict_phase;
        pf_dict_odd_bank0 = read_address.dict_first_odd;
        pf_is_dict0 = read_address.is_dict0;
        pf_is_dict1 = read_address.is_dict1;
        pf_even_w0 = raw_even;
        pf_odd_w0 = raw_odd;
        pf_phase0 = read_phase;
        pf_odd0 = read_first_odd;
        pf_target2 = pf_target1;
        pf_target1 = pf_target0;
        pf_target0 = request_target;
        pf_valid2 = pf_valid1 && !restarted;
        pf_valid1 = pf_valid0 && !restarted;
        pf_valid0 = request_running && request_target < block_end && !restarted;

        read_address = alive0 ? (equal1 ? addr_step : (eligible1 ? addr1 : addr_step))
                              : (eligible0 ? addr0 : (eligible1 ? addr1 : addr_step));
        request_source = read_address.virtual_pos;
        read_even_row = read_address.src.even_row;
        read_odd_row = read_address.src.odd_row;
        read_phase = read_address.src.phase;
        read_first_odd = read_address.src.first_odd;
        request_target = me2_choose_after_compare<POSITION_BITS + 1>(
            alive0, equal1, eligible0, eligible1, restart_target, restart_target,
            step_target);
        request_running = (take0 && !new_hist0) || (take1 && !new_hist1) ||
                          (!restarted && step_running);
#ifndef __SYNTHESIS__
        if ((take0 && !new_hist0) || (take1 && !new_hist1))
          ++profile.far_starts;
#endif
        if (refill) {
          held_bytes = byte_stream_in.read();
          held_candidates = match_candidate_stream.read();
        }
      }
      if (pending_write_even)
        window_even[pending_write_row] = write_pack;
      if (pending_write_odd)
        window_odd[pending_write_row] = write_pack;
#ifndef __SYNTHESIS__
      if (pending_write_even || pending_write_odd) {
        ++profile.window_writes_committed;
        ++profile.window_writes_drained;
      }
#endif
      if (in_match && match_len >= MIN_MATCH_BYTE)
        sequence_stream_out.write(
            SeqDataPack{match_start, match_ref, anchor, match_len});
      literal_stream_out.write(LiteralPack2{0, 0, 1});
      sequence_stream_out.write(SeqDataPack{0, 0, 0, 0});
    }
  }
#ifndef __SYNTHESIS__
  match_extension_2x_last_profile<INST>() = profile;
#endif
}

#endif
