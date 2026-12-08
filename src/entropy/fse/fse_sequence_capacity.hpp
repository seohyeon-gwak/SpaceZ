#pragma once
#include "fse_tables.hpp"

namespace fse_capacity {
constexpr unsigned highbit(unsigned value) {
  unsigned bit = 0;
  while (value > 1) {
    value >>= 1;
    ++bit;
  }
  return bit;
}
constexpr unsigned min(unsigned a, unsigned b) { return a < b ? a : b; }
constexpr unsigned max(unsigned a, unsigned b) { return a > b ? a : b; }

template <unsigned MAX, unsigned MAX_LOG, unsigned FULL_CAPACITY,
          unsigned MAX_SEQUENCES = MAX_SEQ_NUM,
          unsigned OFFSET_BITS = off_type::width>
struct SequenceTable {
  using Defaults = FSEDefaultTableTraits<MAX>;
  static constexpr unsigned max_symbol =
      MAX == MaxOff ? min(MaxOff, OFFSET_BITS - 1) : MAX;
  static constexpr unsigned default_log = Defaults::default_norm_log;
  static constexpr unsigned dynamic_min =
      ((1U << default_log) * (10 - ZSTD_HLS_SEQUENCE_STRATEGY)) >> 3;

  static constexpr unsigned capacity() {
    if ((MAX != MaxLL && MAX != MaxML && MAX != MaxOff) ||
        FULL_CAPACITY != (1U << MAX_LOG) ||
        ZSTD_HLS_SEQUENCE_STRATEGY != 2 ||
        max_symbol > Defaults::default_max || dynamic_min < 5)
      return FULL_CAPACITY;

    unsigned log = default_log;
    if (MAX_SEQUENCES >= dynamic_min) {
      const unsigned source_log = highbit(MAX_SEQUENCES - 1) - 2;
      const unsigned minimum_log =
          min(highbit(MAX_SEQUENCES) + 1, highbit(max_symbol) + 2);
      unsigned dynamic_log = max(min(MAX_LOG, source_log), minimum_log);
      dynamic_log = min(FSE_MAX_TABLELOG, max(FSE_MIN_TABLELOG, dynamic_log));
      log = max(log, dynamic_log);
    }
    return 1U << log;
  }

  static constexpr unsigned value = capacity();
  static_assert(value <= FULL_CAPACITY,
                "FSE bound exceeds full capacity");
};
}
