#pragma once
#include "lz77.hpp"


struct Lz77BytePack2 {
  ap_uint<16> bytes;
};

struct MatchCandidatePack2 {
  MatchCandidate lane0;
  MatchCandidate lane1;
};

struct LiteralPack2 {
  ap_uint<16> bytes;
  ap_uint<2> count;
  ap_uint<1> end;
};

constexpr unsigned ME2_HISTORY_BYTES = 32;
constexpr unsigned ME2_HISTORY_BITS = 5;
constexpr unsigned ME2_BANK_WORDS = WINDOW_PACK_WORDS / 2;
using me2_position_t = ap_uint<POSITION_BITS + 1>;
using me2_row_t = ap_uint<WINDOW_LOG - 4>;
static_assert(MIN_MATCH_BYTE == 4, "2B matching requires MIN_MATCH_BYTE = 4");
static_assert(WINDOW_LOG >= 5 && BLOCK_LOG >= 3,
              "requires WINDOW_LOG >= 5 and BLOCK_LOG >= 3");

struct Me2CandidateHistory {
  ap_uint<ME2_HISTORY_BITS> distance0 = 0, distance1 = 0;
  ap_uint<1> history0 = 0, history1 = 0;
  ap_uint<1> one0 = 0, one1 = 0;
};

struct Me2PreparedReadAddress {
  ap_uint<WINDOW_LOG> source = 0;
  me2_row_t even_row = 0;
};

struct PreparedMatchCandidatePack2 {
  MatchCandidate lane0;
  MatchCandidate lane1;
  Me2CandidateHistory history;
  Me2PreparedReadAddress address0, address1;
};

static Me2CandidateHistory me2_candidate_history(me2_position_t current,
                                                const MatchCandidatePack2 &pack) {
#pragma HLS INLINE
  const me2_position_t off0 = current - pack.lane0.pos;
  const me2_position_t off1 = current + 1 - pack.lane1.pos;
  return Me2CandidateHistory{(ap_uint<ME2_HISTORY_BITS>)off0, (ap_uint<ME2_HISTORY_BITS>)off1,
      off0 <= ME2_HISTORY_BYTES, off1 <= ME2_HISTORY_BYTES, off0 == 1, off1 == 1};
}

static Me2CandidateHistory me2_candidate_history(me2_position_t,
                                                const PreparedMatchCandidatePack2 &pack) {
#pragma HLS INLINE
  return pack.history;
}

struct Me2ReadAddress {
  ap_uint<WINDOW_LOG> source;
  me2_row_t even_row, odd_row;
  ap_uint<3> phase;
  ap_uint<1> first_odd;
};

template <unsigned ADVANCE>
static Me2ReadAddress me2_read_address(ap_uint<WINDOW_LOG> base) {
#pragma HLS INLINE
  const ap_uint<WINDOW_LOG> source = base + ADVANCE;
  const ap_uint<WINDOW_LOG> even_source = base + (ADVANCE + 8);
  return Me2ReadAddress{source, (me2_row_t)(even_source >> 4),
      (me2_row_t)(source >> 4), source.range(2, 0), source[3]};
}

static Me2PreparedReadAddress me2_compact_read_address(const Me2ReadAddress &address) {
#pragma HLS INLINE
  return Me2PreparedReadAddress{address.source, address.even_row};
}

static Me2ReadAddress me2_expand_read_address(const Me2PreparedReadAddress &address) {
#pragma HLS INLINE
  return Me2ReadAddress{address.source, address.even_row, (me2_row_t)(address.source >> 4),
                       address.source.range(2, 0), address.source[3]};
}

static PreparedMatchCandidatePack2 me2_prepare_candidates(me2_position_t current,
                                                         const MatchCandidatePack2 &pack) {
#pragma HLS INLINE
  return PreparedMatchCandidatePack2{pack.lane0, pack.lane1, me2_candidate_history(current, pack),
      me2_compact_read_address(me2_read_address<4>(pack.lane0.pos)),
      me2_compact_read_address(me2_read_address<3>(pack.lane1.pos))};
}

template <unsigned LANE>
static Me2ReadAddress me2_candidate_address(const MatchCandidatePack2 &pack) {
#pragma HLS INLINE
  static_assert(LANE < 2, "Only two candidate lanes");
  return me2_read_address<LANE == 0 ? 4 : 3>(LANE == 0 ? pack.lane0.pos : pack.lane1.pos);
}

template <unsigned LANE>
static Me2ReadAddress me2_candidate_address(const PreparedMatchCandidatePack2 &pack) {
#pragma HLS INLINE
  static_assert(LANE < 2, "Only two candidate lanes");
  return me2_expand_read_address(LANE == 0 ? pack.address0 : pack.address1);
}

template <int W>
static ap_uint<W> me2_choose_transition(
    ap_uint<1> alive0, ap_uint<1> equal1,
    ap_uint<1> eligible0, ap_uint<1> eligible1,
    ap_uint<W> v0, ap_uint<W> v1,
    ap_uint<W> unmatched, ap_uint<W> matched) {
#pragma HLS INLINE
  const ap_uint<W> fail1 = eligible1 ? v1 : unmatched;
  const ap_uint<W> fail0 = eligible0 ? v0 : fail1;
  const ap_uint<W> after_lane1 = equal1 ? matched : fail1;
  return alive0 ? after_lane1 : fail0;
}

template <int W>
static ap_uint<W> me2_choose_after_compare(
    ap_uint<1> alive0, ap_uint<1> equal1,
    ap_uint<1> eligible0, ap_uint<1> eligible1,
    ap_uint<W> v0, ap_uint<W> v1, ap_uint<W> unchanged) {
#pragma HLS INLINE
  return me2_choose_transition<W>(alive0, equal1, eligible0, eligible1,
                                 v0, v1, unchanged, unchanged);
}

static ap_uint<16> me2_history_pair(const ap_uint<8> history[ME2_HISTORY_BYTES],
                                   ap_uint<ME2_HISTORY_BITS> distance) {
#pragma HLS INLINE
  ap_uint<16> by_distance[ME2_HISTORY_BYTES];
#pragma HLS ARRAY_PARTITION variable = by_distance complete dim = 1
me2_history_distance_view:
  for (unsigned d = 0; d < ME2_HISTORY_BYTES; ++d) {
#pragma HLS UNROLL
    by_distance[d].range(7, 0) = history[(d + ME2_HISTORY_BYTES - 1) % ME2_HISTORY_BYTES];
    by_distance[d].range(15, 8) = history[(d + ME2_HISTORY_BYTES - 2) % ME2_HISTORY_BYTES];
  }
  return by_distance[distance];
}

static ap_uint<8> me2_select_byte(window_word_t word, ap_uint<3> phase) {
#pragma HLS INLINE
  switch (phase.to_uint()) {
  case 0: return word.range(7, 0);
  case 1: return word.range(15, 8);
  case 2: return word.range(23, 16);
  case 3: return word.range(31, 24);
  case 4: return word.range(39, 32);
  case 5: return word.range(47, 40);
  case 6: return word.range(55, 48);
  default: return word.range(63, 56);
  }
}

static ap_uint<16> me2_align_pair(window_word_t even, window_word_t odd,
                                 ap_uint<3> phase, ap_uint<1> first_is_odd) {
#pragma HLS INLINE
  const ap_uint<3> phase1 = phase + 1;
  const ap_uint<1> second_is_odd = first_is_odd ^ (phase == 7);
  const ap_uint<8> e0 = me2_select_byte(even, phase);
  const ap_uint<8> o0 = me2_select_byte(odd, phase);
  const ap_uint<8> e1 = me2_select_byte(even, phase1);
  const ap_uint<8> o1 = me2_select_byte(odd, phase1);
  ap_uint<16> result = 0;
  result.range(7, 0) = first_is_odd ? o0 : e0;
  result.range(15, 8) = second_is_odd ? o1 : e1;
  return result;
}

#ifndef __SYNTHESIS__
struct MatchExtension2xProfile {
  unsigned long long iterations = 0;
  unsigned long long consumed_bytes = 0;
  unsigned long long reference_waits = 0;
  unsigned long long far_starts = 0;
  unsigned long long window_writes_queued = 0;
  unsigned long long window_writes_committed = 0;
  unsigned long long window_writes_drained = 0;
};
template <int INST = 0>
static MatchExtension2xProfile &match_extension_2x_last_profile() {
  static MatchExtension2xProfile result;
  return result;
}
#endif

template <int INST = 0, typename CandidatePack = MatchCandidatePack2>
void match_extension_2x(
    const ap_uint<32> num_files, hls::stream<FileInfo> &info_in,
    hls::stream<Lz77BytePack2> &byte_stream_in,
    hls::stream<CandidatePack> &match_candidate_stream,
    hls::stream<SeqDataPack> &sequence_stream_out,
    hls::stream<LiteralPack2> &literal_stream_out) {
#pragma HLS INLINE off
  static window_word_t window_even[ME2_BANK_WORDS] = {};
  static window_word_t window_odd[ME2_BANK_WORDS] = {};
#pragma HLS bind_storage variable = window_even type = RAM_S2P impl = URAM latency = 3
#pragma HLS bind_storage variable = window_odd type = RAM_S2P impl = URAM latency = 3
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
      history[j] = 0;
    }
    window_word_t write_pack = 0;

  me2_block_loop:
    for (ap_uint<32> block_i = 0; block_i < fi.block_num; ++block_i) {
      const ap_uint<32> block_size = block_i + 1 == fi.block_num
          ? fi.last_block_size : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      const me2_position_t block_base =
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
      CandidatePack held_candidates{{0, 0}, {0, 0}};
      if (block_size != 0) {
        held_bytes = byte_stream_in.read();
        held_candidates = match_candidate_stream.read();
      }
      const ap_uint<BLOCK_LOG + 1> last_pair_pos = block_size == 0 ? (ap_uint<BLOCK_LOG + 1>)0 :
          (ap_uint<BLOCK_LOG + 1>)((block_size - 1) & ~1u);

      window_word_t pf_even_w0 = 0, pf_odd_w0 = 0;
      ap_uint<16> pf_pair1 = 0, pf_pair2 = 0;
      ap_uint<3> pf_phase0 = 0;
      ap_uint<1> pf_odd0 = 0;
      me2_position_t pf_target0 = 0, pf_target1 = 0, pf_target2 = 0;
      ap_uint<1> pf_valid0 = 0, pf_valid1 = 0, pf_valid2 = 0;

      me2_row_t read_even_row = 0, read_odd_row = 0;
      ap_uint<3> read_phase = 0;
      ap_uint<1> read_first_odd = 0;
      me2_position_t request_target = 0;
      ap_uint<WINDOW_LOG> request_source = 0;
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

        if (pending_write_even) window_even[pending_write_row] = write_pack;
        if (pending_write_odd) window_odd[pending_write_row] = write_pack;
#ifndef __SYNTHESIS__
        if (pending_write_even || pending_write_odd) ++profile.window_writes_committed;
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
        const ap_uint<1> needs_reference = in_match && !use_history &&
            (!guaranteed0 || (has_second && !guaranteed1));
        const ap_uint<1> consume = !needs_reference || ref_ready;
        const ap_uint<1> refill = consume && pos != last_pair_pos;

        const ap_uint<16> hist_pair = me2_history_pair(history, hist_distance);
        const ap_uint<8> hist0 = hist_pair.range(7, 0);
        const ap_uint<8> hist1 = offset_one ? byte0 : (ap_uint<8>)hist_pair.range(15, 8);
        const ap_uint<1> equal0 = guaranteed0 ||
            (use_history ? byte0 == hist0 : byte0 == pf_pair2.range(7, 0));
        const ap_uint<1> equal1 = !has_second || guaranteed1 ||
            (use_history ? byte1 == hist1 : byte1 == pf_pair2.range(15, 8));

        const ap_uint<1> ended0 = in_match && !equal0;
        const ap_uint<1> ended1 = in_match && equal0 && !equal1;
        const ap_uint<1> alive0 = in_match && equal0;
        const ap_uint<1> search0 = !in_match || !equal0;
        const ap_uint<1> search_lane1 =
            alive0 ? (ap_uint<1>)!equal1 : (ap_uint<1>)!c0;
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
        const Me2CandidateHistory candidate_history = me2_candidate_history(current, held_candidates);
        const ap_uint<1> new_hist0 = candidate_history.history0;
        const ap_uint<1> new_hist1 = candidate_history.history1;
        const ap_uint<ME2_HISTORY_BITS> new_distance0 = candidate_history.distance0;
        const ap_uint<ME2_HISTORY_BITS> new_distance1 = candidate_history.distance1;
        const ap_uint<1> new_one0 = candidate_history.one0, new_one1 = candidate_history.one1;
        const ap_uint<BLOCK_LOG + 1> length_plus_one = match_len + 1;
        const ap_uint<BLOCK_LOG + 1> length_plus_two = match_len + 2;
        const ap_uint<BLOCK_LOG + 1> length_extended =
            has_second ? length_plus_two : length_plus_one;
        const ap_uint<BLOCK_LOG + 1> length_continued = consume ? length_extended : match_len;
        const ap_uint<BLOCK_LOG + 1> length_start0 = has_second ? 2 : 1;
        const ap_uint<1> inactive_or_held = consume ? (ap_uint<1>)0 : in_match;
        const Me2ReadAddress addr0 = me2_candidate_address<0>(held_candidates);
        const Me2ReadAddress addr1 = me2_candidate_address<1>(held_candidates);
        const Me2ReadAddress addr_step = me2_read_address<2>(request_source);
        const me2_position_t restart_target = current + 4;
        const me2_position_t step_target = request_target + 2;
        const ap_uint<1> step_running = request_running && (!consume || continuing);

        const ap_uint<1> complete_word = current.range(2, 0) == 6 && has_second;
        pending_write_row = (me2_row_t)(current >> 4);
        pending_write_even = consume && complete_word && !current[3];
        pending_write_odd = consume && complete_word && current[3];
#ifndef __SYNTHESIS__
        if (pending_write_even || pending_write_odd) ++profile.window_writes_queued;
#endif

        if (consume) {
#ifndef __SYNTHESIS__
          profile.consumed_bytes += has_second ? 2 : 1;
#endif
          if (ended0 || ended1) {
            const ap_uint<BLOCK_LOG + 1> completed_len = ended1 ? length_plus_one : match_len;
            sequence_stream_out.write(SeqDataPack{
                match_start, match_ref, anchor, completed_len});
            anchor = (ap_uint<POSITION_BITS>)(ended1 ? current1 : current);
          }
          if (literal0 || literal1) {
            LiteralPack2 out{0, (ap_uint<2>)(literal0 + (ap_uint<2>)literal1), 0};
            out.bytes.range(7, 0) = literal0 ? byte0 : byte1;
            if (literal0 && literal1) out.bytes.range(15, 8) = byte1;
            literal_stream_out.write(out);
          }
          const window_word_t next_pack = (write_pack >> 16) |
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
        else { ++profile.reference_waits; }
#endif

        match_len = me2_choose_transition<BLOCK_LOG + 1>(
            alive0, equal1, eligible0, eligible1,
            length_start0, (ap_uint<BLOCK_LOG + 1>)1, match_len, length_continued);
        in_match = me2_choose_transition<1>(alive0, equal1, eligible0, eligible1,
            (ap_uint<1>)1, (ap_uint<1>)1, inactive_or_held, (ap_uint<1>)1);
        hist_distance = me2_choose_after_compare<ME2_HISTORY_BITS>(
            alive0, equal1, eligible0, eligible1,
            new_distance0, new_distance1, hist_distance);
        match_start = me2_choose_after_compare<POSITION_BITS>(
            alive0, equal1, eligible0, eligible1, current, current1, match_start);
        match_ref = me2_choose_after_compare<POSITION_BITS>(
            alive0, equal1, eligible0, eligible1,
            held_candidates.lane0.pos, held_candidates.lane1.pos, match_ref);
        use_history = me2_choose_after_compare<1>(
            alive0, equal1, eligible0, eligible1, new_hist0, new_hist1, use_history);
        offset_one = me2_choose_after_compare<1>(
            alive0, equal1, eligible0, eligible1, new_one0, new_one1, offset_one);

        pf_pair2 = pf_pair1;
        pf_pair1 = me2_align_pair(pf_even_w0, pf_odd_w0, pf_phase0, pf_odd0);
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

        request_source = me2_choose_after_compare<WINDOW_LOG>(
            alive0, equal1, eligible0, eligible1, addr0.source, addr1.source, addr_step.source);
        read_even_row = me2_choose_after_compare<WINDOW_LOG - 4>(
            alive0, equal1, eligible0, eligible1, addr0.even_row, addr1.even_row, addr_step.even_row);
        read_odd_row = me2_choose_after_compare<WINDOW_LOG - 4>(
            alive0, equal1, eligible0, eligible1, addr0.odd_row, addr1.odd_row, addr_step.odd_row);
        read_phase = me2_choose_after_compare<3>(
            alive0, equal1, eligible0, eligible1, addr0.phase, addr1.phase, addr_step.phase);
        read_first_odd = me2_choose_after_compare<1>(
            alive0, equal1, eligible0, eligible1, addr0.first_odd, addr1.first_odd, addr_step.first_odd);
        request_target = me2_choose_after_compare<POSITION_BITS + 1>(
            alive0, equal1, eligible0, eligible1, restart_target, restart_target, step_target);
        request_running = (take0 && !new_hist0) || (take1 && !new_hist1) ||
            (!restarted && step_running);
#ifndef __SYNTHESIS__
        if ((take0 && !new_hist0) || (take1 && !new_hist1)) ++profile.far_starts;
#endif
        if (refill) {
          held_bytes = byte_stream_in.read();
          held_candidates = match_candidate_stream.read();
        }
      }
      if (pending_write_even) window_even[pending_write_row] = write_pack;
      if (pending_write_odd) window_odd[pending_write_row] = write_pack;
#ifndef __SYNTHESIS__
      if (pending_write_even || pending_write_odd) {
        ++profile.window_writes_committed;
        ++profile.window_writes_drained;
      }
#endif
      if (in_match && match_len >= MIN_MATCH_BYTE)
        sequence_stream_out.write(SeqDataPack{match_start, match_ref, anchor, match_len});
      literal_stream_out.write(LiteralPack2{0, 0, 1});
      sequence_stream_out.write(SeqDataPack{0, 0, 0, 0});
    }
  }
#ifndef __SYNTHESIS__
  match_extension_2x_last_profile<INST>() = profile;
#endif
}
