#pragma once

#include "../dictionary_layout.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fpga_zstd {

enum class DictionaryHufRepeatMode : std::uint8_t {
  none = DICT_HUF_REPEAT_NONE,
  check = DICT_HUF_REPEAT_CHECK,
  valid = DICT_HUF_REPEAT_VALID,
};

enum class DictionaryFseRepeatMode : std::uint8_t {
  none = DICT_FSE_REPEAT_NONE,
  check = DICT_FSE_REPEAT_CHECK,
  valid = DICT_FSE_REPEAT_VALID,
};

template <std::size_t SymbolCount, std::size_t StateCount>
struct ParsedFseTable {
  std::size_t header_size = 0;
  std::uint8_t table_log = 0;
  std::uint8_t max_symbol = 0;
  DictionaryFseRepeatMode repeat_mode = DictionaryFseRepeatMode::none;
  std::array<std::int16_t, SymbolCount> normalized_counts{};

  std::array<std::uint32_t, SymbolCount> symbol_transforms{};
  std::array<std::uint16_t, StateCount> state_table{};
};

using ParsedOffFseTable =
    ParsedFseTable<DICT_OF_SYMBOL_ENTRIES, DICT_OF_STATE_ENTRIES>;
using ParsedMatchLengthFseTable =
    ParsedFseTable<DICT_ML_SYMBOL_ENTRIES, DICT_ML_STATE_ENTRIES>;
using ParsedLiteralLengthFseTable =
    ParsedFseTable<DICT_LL_SYMBOL_ENTRIES, DICT_LL_STATE_ENTRIES>;

struct ParsedDictionary {
  std::vector<std::uint8_t> bytes;
  std::uint32_t dict_id = 0;
  std::array<std::uint32_t, 3> rep{{0, 0, 0}};
  std::size_t header_size = 0;
  std::size_t content_offset = 0;
  std::size_t content_size = 0;
  std::size_t huf_header_size = 0;
  std::uint8_t huf_table_log = 0;
  std::uint8_t huf_max_symbol = 0;
  DictionaryHufRepeatMode huf_repeat_mode = DictionaryHufRepeatMode::none;
  std::array<std::uint16_t, DICT_HUF_TABLE_ENTRIES> huf_table{};
  ParsedOffFseTable of_fse;
  ParsedMatchLengthFseTable ml_fse;
  ParsedLiteralLengthFseTable ll_fse;

  const std::uint8_t *content_data() const;
};

ParsedDictionary parse_dictionary(std::vector<std::uint8_t> dictionary_bytes);
ParsedDictionary load_dictionary(const std::string &path);

}
