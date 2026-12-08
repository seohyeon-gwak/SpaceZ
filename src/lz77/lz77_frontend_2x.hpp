#pragma once
#include "lz77_2x.hpp"

struct HashForwardEntry2 {
  ap_uint<POSITION_BITS> pos;
  ap_uint<TAG_BITS> bytes;
};
struct HashCandidate2 {
  ap_uint<POSITION_BITS> pos;
  ap_uint<1> valid;
};
struct HashHitPack2 { HashCandidate2 lane0; HashCandidate2 lane1; };
template <unsigned HASH_BITS> struct HashQuery2 {
  ap_uint<HASH_BITS> hash = 0;
  ap_uint<1> update = 0;
  ap_uint<1> emit = 0;
};
template <unsigned HASH_BITS> struct HashJob2 {
  me2_position_t pos = 0;
  HashQuery2<HASH_BITS> lane0, lane1;
  static_assert(TAG_BITS == 32, "source tags require 32 bits");
  ap_uint<40> tag_window = 0;
  ap_uint<1> same = 0, conflict = 0, last = 0;
};

static me2_position_t me2_file_size(FileInfo fi) {
#pragma HLS INLINE
  return fi.block_num == 0 ? (me2_position_t)0 :
      (me2_position_t)((me2_position_t)(fi.block_num - 1) * ZSTD_BLOCK_SIZE + fi.last_block_size);
}

template <bool RESERVED, unsigned BURST_LEN>
void unpack_src_2x(const ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<DictHashTableWord> &words, hls::stream<SrcBurstToken> &tokens,
#if ZSTD_HASH8_ENABLED
    hls::stream<Lz77BytePack2> &bytes8,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<Lz77BytePack2> &bytes4,
#endif
    hls::stream<Lz77BytePack2> &match_bytes) {
#pragma HLS INLINE off
  static_assert(BURST_LEN > 0, "Positive burst length required");
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = info.read();
    const me2_position_t size = me2_file_size(fi);
    ap_uint<32> burst_words = 0;
    DictHashTableWord word = 0;
  unpack_src_2x_loop:
    for (me2_position_t p = 0; p < size; p += 2) {
#pragma HLS PIPELINE II = 1
      if (p % DICT_HASH_TABLE_AXI_BYTES == 0) {
        word = words.read();
        if (RESERVED) {
          if (burst_words == BURST_LEN - 1 || p + DICT_HASH_TABLE_AXI_BYTES >= size) {
            (void)tokens.read();
            burst_words = 0;
          } else ++burst_words;
        }
      }
      Lz77BytePack2 out{word.range(15, 0)};
      if (p + 1 == size) out.bytes.range(15, 8) = 0;
      word >>= 16;
#if ZSTD_HASH8_ENABLED
      bytes8.write(out);
#endif
#if ZSTD_HASH4_ENABLED
      bytes4.write(out);
#endif
      match_bytes.write(out);
    }
  }
}

template <unsigned K, unsigned HASH_BITS>
void make_hash_jobs_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<Lz77BytePack2> &bytes, hls::stream<HashJob2<HASH_BITS>> &jobs) {
#pragma HLS INLINE off
  static_assert(K == 4 || K == 8, "Supported source hashes: 4/8 bytes");
  static_assert(HASH_BITS >= 1 && HASH_BITS <= 8 * K, "Invalid source hash width");
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = info.read();
    const me2_position_t size = me2_file_size(fi);
    me2_position_t loaded = 0;
    ap_uint<8 * (K + 2)> lookahead = 0;
  hash_2x_preload:
    for (unsigned j = 0; j < K / 2 + 1; ++j) {
#pragma HLS PIPELINE II = 1
      if (loaded < size) {
        const Lz77BytePack2 pack = bytes.read();
        lookahead.range(16 * j + 15, 16 * j) = pack.bytes;
        loaded += 2;
      }
    }
  hash_jobs_2x_loop:
    for (me2_position_t p = 0; p < size; p += 2) {
#pragma HLS PIPELINE II = 1
      const ap_uint<8 * K> tag0 = lookahead.range(8 * K - 1, 0);
      const ap_uint<8 * K> tag1 = lookahead.range(8 * (K + 1) - 1, 8);
      const ap_uint<8 * K> prime = K == 4 ? 2654435761ULL : 0xCF1BBCDCB7A56463ULL;
      const ap_uint<8 * K> product0 = tag0 * prime;
      const ap_uint<8 * K> product1 = tag1 * prime;
      const ap_uint<BLOCK_LOG> block_pos = p;
      HashJob2<HASH_BITS> job;
      job.pos = p;
      job.lane0.hash = product0 >> (8 * K - HASH_BITS);
      job.lane1.hash = product1 >> (8 * K - HASH_BITS);
      job.tag_window = lookahead.range(39, 0);
      job.lane0.update = p + K <= size;
      job.lane1.update = p + K + 1 <= size;
      job.lane0.emit = job.lane0.update && (ap_uint<BLOCK_LOG + 1>)block_pos + K <= ZSTD_BLOCK_SIZE;
      job.lane1.emit = job.lane1.update && (ap_uint<BLOCK_LOG + 1>)block_pos + K + 1 <= ZSTD_BLOCK_SIZE;
      job.same = job.lane0.hash == job.lane1.hash;
      job.conflict = job.lane0.update && job.lane1.update &&
          (job.lane0.hash & (ZSTD_LZ77_HASH_BANKS - 1)) ==
          (job.lane1.hash & (ZSTD_LZ77_HASH_BANKS - 1)) && !job.same;
      job.last = p + 2 >= size;
      jobs.write(job);
      lookahead >>= 16;
      if (loaded < size) {
        const Lz77BytePack2 pack = bytes.read();
        lookahead.range(8 * (K + 2) - 1, 8 * K) = pack.bytes;
        loaded += 2;
      }
    }
  }
}

static HashCandidate2 me2_hash_hit(HashEntry entry, ap_uint<TAG_BITS> tag,
                           me2_position_t pos, ap_uint<1> emit,
                           ap_uint<EPOCH_BITS> epoch) {
#pragma HLS INLINE
  const ap_uint<1> valid = emit && entry.pos != (ap_uint<POSITION_BITS>)-1 &&
      pos > entry.pos && pos - entry.pos <= WINDOW_SIZE &&
      entry.epoch == epoch && entry.bytes == tag;
  return HashCandidate2{entry.pos, valid};
}

template <unsigned HASH_BITS> struct HashAccess2 {
  HashJob2<HASH_BITS> job;
  ap_uint<1> first = 0, pair_end = 0;
};
struct HashResponse2 {
  HashHitPack2 hits;
  ap_uint<1> first = 0, pair_end = 0, file_end = 0;
};

struct HashFileControl2 {
  ap_uint<1> nonempty;
  ap_uint<1> last;
};
struct HashMemoryControl2 {
  ap_uint<POSITION_BITS> pairs;
  ap_uint<1> last;
};
static void fanout_hash_control_2x(ap_uint<32> files,
    hls::stream<FileInfo> &in, hls::stream<HashFileControl2> &schedule,
    hls::stream<HashMemoryControl2> &memory, hls::stream<HashFileControl2> &assemble) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
#pragma HLS PIPELINE II = 1
    const me2_position_t size = me2_file_size(in.read());
    const ap_uint<1> last = f + 1 == files;
    const HashFileControl2 control{size != 0, last};
    const ap_uint<POSITION_BITS> pairs = ((ap_uint<32>)size + 1) >> 1;
    schedule.write(control);
    memory.write(HashMemoryControl2{pairs, last});
    assemble.write(control);
  }
}

template <unsigned HASH_BITS, int INST, unsigned EPOCH_LIMIT, unsigned KIND>
void schedule_hash_accesses_2x(ap_uint<1> has_files, hls::stream<HashFileControl2> &info,
    hls::stream<HashJob2<HASH_BITS>> &jobs,
    hls::stream<HashAccess2<HASH_BITS>> &accesses) {
#pragma HLS INLINE off
  ap_uint<1> more = has_files;
  while (more) {
    const HashFileControl2 control = info.read();
    more = !control.last;
    ap_uint<1> running = control.nonempty;
    HashJob2<HASH_BITS> queue[2];
#pragma HLS ARRAY_PARTITION variable = queue complete
    ap_uint<1> head = 0, tail = 0, second = 0, input_done = 0;
    ap_uint<2> count = 0;
  schedule_hash_accesses_2x_loop:
    while (running) {
#pragma HLS PIPELINE II = 1
      ap_uint<1> pop = 0, push = 0;
      if (count != 0) {
        const HashJob2<HASH_BITS> held = queue[head];
        const ap_uint<1> pair_end = second || !held.conflict;
        const HashAccess2<HASH_BITS> access{held, !second, pair_end};
        if (accesses.write_nb(access)) {
          if (pair_end) {
            pop = 1;
            head = !head;
            second = 0;
            running = !held.last;
          } else {
            second = 1;
          }
        }
      }
      if (!input_done && count != 2) {
        HashJob2<HASH_BITS> incoming;
        if (jobs.read_nb(incoming)) {
          queue[tail] = incoming;
          tail = !tail;
          input_done = incoming.last;
          push = 1;
        }
      }
      count = count + push - pop;
    }
  }
}

template <unsigned HASH_BITS, int INST, unsigned EPOCH_LIMIT, unsigned KIND>
void hash_access_memory_2x(ap_uint<1> has_files, hls::stream<HashMemoryControl2> &info,
    hls::stream<HashAccess2<HASH_BITS>> &accesses, hls::stream<HashResponse2> &responses) {
#pragma HLS INLINE off
  static_assert(EPOCH_LIMIT > 0 && EPOCH_LIMIT <= EPOCH_MAX, "Invalid epoch limit");
  constexpr unsigned BANKS = ZSTD_LZ77_HASH_BANKS;
  constexpr unsigned BANK_BITS = BANKS == 2 ? 1 : BANKS == 4 ? 2 : 3;
  static_assert(HASH_BITS >= BANK_BITS, "HASH_BITS below BANK_BITS");
  constexpr unsigned ROWS = 1u << (HASH_BITS - BANK_BITS);
  constexpr unsigned FORWARD = 4;
  using Row = ap_uint<(HASH_BITS > BANK_BITS ? HASH_BITS - BANK_BITS : 1)>;
  static HashEntry table[BANKS][ROWS] = {};
#pragma HLS ARRAY_PARTITION variable = table complete dim = 1
#pragma HLS bind_storage variable = table type = RAM_S2P impl = URAM latency = 3
#pragma HLS aggregate variable = table
  static ap_uint<EPOCH_BITS> epoch = 0;
  ap_uint<1> more = has_files;
  while (more) {
    const HashMemoryControl2 control = info.read();
    more = !control.last;
    if (epoch == EPOCH_LIMIT) {
    hash_2x_epoch_clear:
      for (unsigned r = 0; r < ROWS; ++r) {
#pragma HLS PIPELINE II = 1
        for (unsigned b = 0; b < BANKS; ++b) {
#pragma HLS UNROLL
          table[b][r] = HashEntry{0, 0, 0};
        }
      }
      epoch = 1;
    } else ++epoch;
    HashForwardEntry2 forward_entry[BANKS][FORWARD];
    Row forward_row[BANKS][FORWARD];
    ap_uint<1> forward_valid[BANKS][FORWARD];
#pragma HLS ARRAY_PARTITION variable = forward_entry complete dim = 0
#pragma HLS ARRAY_PARTITION variable = forward_row complete dim = 0
#pragma HLS ARRAY_PARTITION variable = forward_valid complete dim = 0
    for (unsigned b = 0; b < BANKS; ++b) {
#pragma HLS UNROLL
      for (unsigned i = 0; i < FORWARD; ++i) {
#pragma HLS UNROLL
        forward_entry[b][i] = HashForwardEntry2{0, 0};
        forward_row[b][i] = 0;
        forward_valid[b][i] = 0;
      }
    }
    ap_uint<POSITION_BITS> remaining = control.pairs;
    if (remaining == 0) continue;
  hash_access_memory_2x_loop:
    while (remaining != 0) {
#pragma HLS PIPELINE II = 1
#pragma HLS DEPENDENCE variable = table inter false
      HashAccess2<HASH_BITS> access;
      if (accesses.read_nb(access)) {
        const HashJob2<HASH_BITS> job = access.job;
        const ap_uint<TAG_BITS> tag0 = job.tag_window.range(31, 0);
        const ap_uint<TAG_BITS> tag1 = job.tag_window.range(39, 8);
        const ap_uint<1> same = job.same;
        const ap_uint<1> serve0 = access.first && job.lane0.update;
        const ap_uint<1> serve1 = access.pair_end && job.lane1.update;
        const HashEntry entry0{(ap_uint<POSITION_BITS>)job.pos, tag0, epoch};
        const HashEntry entry1{(ap_uint<POSITION_BITS>)(job.pos + 1), tag1, epoch};
        HashEntry candidate0{0, 0, 0}, candidate1{0, 0, 0};
      hash_2x_banks:
        for (unsigned b = 0; b < BANKS; ++b) {
  #pragma HLS UNROLL
          const ap_uint<1> r0 = serve0 && (job.lane0.hash & (BANKS - 1)) == b;
          const ap_uint<1> r1 = serve1 && (job.lane1.hash & (BANKS - 1)) == b;
          const Row row = r0 ? (Row)(job.lane0.hash >> BANK_BITS) : (Row)(job.lane1.hash >> BANK_BITS);
          HashEntry candidate = table[b][row];
          for (int i = FORWARD - 1; i >= 0; --i) {
  #pragma HLS UNROLL
            if (forward_valid[b][i] && forward_row[b][i] == row)
              candidate = HashEntry{forward_entry[b][i].pos, forward_entry[b][i].bytes, epoch};
          }
          if (r0) candidate0 = candidate;
          if (r1) candidate1 = candidate;
          if (r0 || r1) {
            const HashEntry update = r1 ? entry1 : entry0;
            table[b][row] = update;
            for (int i = FORWARD - 1; i > 0; --i) {
  #pragma HLS UNROLL
              forward_entry[b][i] = forward_entry[b][i - 1];
              forward_row[b][i] = forward_row[b][i - 1];
              forward_valid[b][i] = forward_valid[b][i - 1];
            }
            forward_entry[b][0] = HashForwardEntry2{update.pos, update.bytes};
            forward_row[b][0] = row;
            forward_valid[b][0] = 1;
          }
        }
        if (serve0 && serve1 && same) candidate1 = entry0;
        const HashCandidate2 h0 = me2_hash_hit(candidate0, tag0, job.pos, serve0 && job.lane0.emit, epoch);
        const HashCandidate2 h1 = me2_hash_hit(candidate1, tag1, job.pos + 1, serve1 && job.lane1.emit, epoch);
        responses.write(HashResponse2{HashHitPack2{h0, h1}, access.first, access.pair_end,
            (ap_uint<1>)(access.pair_end && job.last)});
        if (access.pair_end) --remaining;
      }
    }
  }
}

static void assemble_hash_responses_2x(ap_uint<1> has_files,
    hls::stream<HashFileControl2> &info, hls::stream<HashResponse2> &responses,
    hls::stream<HashHitPack2> &hits) {
#pragma HLS INLINE off
  ap_uint<1> more = has_files;
  while (more) {
    const HashFileControl2 control = info.read();
    more = !control.last;
    ap_uint<1> running = control.nonempty;
    HashHitPack2 queue[2];
    ap_uint<1> last[2] = {0, 0};
#pragma HLS ARRAY_PARTITION variable = queue complete
#pragma HLS ARRAY_PARTITION variable = last complete
    ap_uint<1> head = 0, tail = 0, input_done = 0;
    ap_uint<2> count = 0;
    HashCandidate2 first{0,0};
  assemble_hash_responses_2x_loop:
    while (running) {
#pragma HLS PIPELINE II = 1
      ap_uint<1> pop = 0, push = 0;
      if (count != 0 && hits.write_nb(queue[head])) {
        running = !last[head];
        head = !head;
        pop = 1;
      }
      if (!input_done && count != 2) {
        HashResponse2 response;
        if (responses.read_nb(response)) {
          if (response.first) first = response.hits.lane0;
          if (response.pair_end) {
            queue[tail] = HashHitPack2{first, response.hits.lane1};
            last[tail] = response.file_end;
            tail = !tail;
            input_done = response.file_end;
            push = 1;
          }
        }
      }
      count = count + push - pop;
    }
  }
}

template <unsigned HASH_BITS, int INST, unsigned EPOCH_LIMIT, unsigned KIND>
void hash_table_lookup_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<HashJob2<HASH_BITS>> &jobs, hls::stream<HashHitPack2> &hits) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
  const ap_uint<1> has_files = files != 0;
  hls::stream<HashFileControl2> schedule_info, assemble_info;
  hls::stream<HashMemoryControl2> memory_info;
  hls::stream<HashAccess2<HASH_BITS>> accesses;
  hls::stream<HashResponse2> responses;
#pragma HLS STREAM variable = schedule_info depth = 4
#pragma HLS STREAM variable = memory_info depth = 4
#pragma HLS STREAM variable = assemble_info depth = 4
#pragma HLS STREAM variable = accesses depth = 16
#pragma HLS STREAM variable = responses depth = 16
  fanout_hash_control_2x(files, info, schedule_info, memory_info, assemble_info);
  schedule_hash_accesses_2x<HASH_BITS, INST, EPOCH_LIMIT, KIND>(has_files, schedule_info, jobs, accesses);
  hash_access_memory_2x<HASH_BITS, INST, EPOCH_LIMIT, KIND>(has_files, memory_info, accesses, responses);
  assemble_hash_responses_2x(has_files, assemble_info, responses, hits);
}

static void me2_fanout_hash_info(ap_uint<32> files, hls::stream<FileInfo> &in,
    hls::stream<FileInfo> &a, hls::stream<FileInfo> &b) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
#pragma HLS PIPELINE II = 1
    const FileInfo fi = in.read();
    a.write(fi); b.write(fi);
  }
}

template <unsigned K, unsigned HASH_BITS, int INST, unsigned EPOCH_LIMIT, unsigned KIND>
void source_hash_lookup_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
    hls::stream<Lz77BytePack2> &bytes, hls::stream<HashHitPack2> &hits) {
#pragma HLS INLINE
  hls::stream<FileInfo> query_info, table_info;
  hls::stream<HashJob2<HASH_BITS>> jobs;
#pragma HLS STREAM variable = query_info depth = 4
#pragma HLS STREAM variable = table_info depth = 4
#pragma HLS STREAM variable = jobs depth = 16
  me2_fanout_hash_info(files, info, query_info, table_info);
  make_hash_jobs_2x<K, HASH_BITS>(files, query_info, bytes, jobs);
  hash_table_lookup_2x<HASH_BITS, INST, EPOCH_LIMIT, KIND>(files, table_info, jobs, hits);
}

template <int INST = 0, unsigned EPOCH_LIMIT = EPOCH_MAX>
void select_match_candidate_2x(ap_uint<32> files, hls::stream<FileInfo> &info,
#if ZSTD_HASH8_ENABLED
    hls::stream<HashHitPack2> &hits8,
#endif
#if ZSTD_HASH4_ENABLED
    hls::stream<HashHitPack2> &hits4,
#endif
    hls::stream<PreparedMatchCandidatePack2> &out) {
#pragma HLS INLINE off
  for (ap_uint<32> f = 0; f < files; ++f) {
    const FileInfo fi = info.read();
    for (ap_uint<32> block = 0; block < fi.block_num; ++block) {
      const ap_uint<32> size = block + 1 == fi.block_num ? fi.last_block_size
          : (ap_uint<32>)ZSTD_BLOCK_SIZE;
      const me2_position_t base = (me2_position_t)block * ZSTD_BLOCK_SIZE;
      const ap_uint<32> pairs = (size + 1) >> 1;
      if (pairs == 0) continue;
#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
      constexpr unsigned DELAY = 2;
#else
      constexpr unsigned DELAY = 0;
#endif
      MatchCandidate longs[4] = {{0,0},{0,0},{0,0},{0,0}};
      MatchCandidate shorts[4] = {{0,0},{0,0},{0,0},{0,0}};
      ap_uint<POSITION_BITS + 1> plus1[4] = {0,0,0,0}, plus2[4] = {0,0,0,0};
#pragma HLS ARRAY_PARTITION variable = longs complete
#pragma HLS ARRAY_PARTITION variable = shorts complete
#pragma HLS ARRAY_PARTITION variable = plus1 complete
#pragma HLS ARRAY_PARTITION variable = plus2 complete
    select_match_candidate_2x_loop:
      for (ap_uint<32> beat = 0; beat < pairs + DELAY; ++beat) {
#pragma HLS PIPELINE II = 1
        MatchCandidate incoming_short[2] = {{0,0},{0,0}};
        MatchCandidate incoming_long[2] = {{0,0},{0,0}};
#pragma HLS ARRAY_PARTITION variable = incoming_short complete
#pragma HLS ARRAY_PARTITION variable = incoming_long complete
        if (beat < pairs) {
#if ZSTD_HASH8_ENABLED
          const HashHitPack2 h8 = hits8.read();
#endif
#if ZSTD_HASH4_ENABLED
          const HashHitPack2 h4 = hits4.read();
#endif
          for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
#if ZSTD_HASH4_ENABLED
            const HashCandidate2 h = lane == 0 ? h4.lane0 : h4.lane1;
            if (2 * beat + lane < size && h.valid)
              incoming_short[lane] = MatchCandidate{h.pos, 1};
#endif
#if ZSTD_HASH8_ENABLED
            const HashCandidate2 l = lane == 0 ? h8.lane0 : h8.lane1;
            if (2 * beat + lane < size && l.valid)
              incoming_long[lane] = MatchCandidate{l.pos, 1};
#endif
          }
        }
        MatchCandidate selected[2] = {{0,0},{0,0}};
#pragma HLS ARRAY_PARTITION variable = selected complete
        for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
#if ZSTD_HASH4_ENABLED && ZSTD_HASH8_ENABLED
          const bool suppress = longs[lane + 1].valid
              ? (ap_uint<POSITION_BITS + 1>)longs[lane + 1].pos != plus1[lane]
              : longs[lane + 2].valid &&
                (ap_uint<POSITION_BITS + 1>)longs[lane + 2].pos != plus2[lane];
          selected[lane] = longs[lane].valid ? longs[lane] : shorts[lane];
          if (!longs[lane].valid && suppress) selected[lane].valid = 0;
#else
          selected[lane] = incoming_long[lane].valid ? incoming_long[lane] : incoming_short[lane];
#endif
        }
        if (beat >= DELAY) {
          const me2_position_t p = base + 2 * (beat - DELAY);
          out.write(me2_prepare_candidates(p, MatchCandidatePack2{selected[0], selected[1]}));
        }
        for (unsigned lane = 0; lane < 2; ++lane) {
#pragma HLS UNROLL
          longs[lane] = longs[lane + 2]; shorts[lane] = shorts[lane + 2];
          plus1[lane] = plus1[lane + 2]; plus2[lane] = plus2[lane + 2];
          longs[lane + 2] = incoming_long[lane]; shorts[lane + 2] = incoming_short[lane];
          plus1[lane + 2] = (ap_uint<POSITION_BITS + 1>)incoming_short[lane].pos + 1;
          plus2[lane + 2] = (ap_uint<POSITION_BITS + 1>)incoming_short[lane].pos + 2;
        }
      }
    }
  }
}
