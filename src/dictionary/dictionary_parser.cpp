#include "dictionary_parser.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

extern "C" {
#include "common/fse.h"
#include "common/huf.h"
}
#include <zdict.h>

namespace fpga_zstd {
namespace {

constexpr std::uint32_t kZstdDictionaryMagic = 0xEC30A437U;
constexpr std::size_t kMagicAndIdSize = 8;
constexpr std::size_t kRepCount = 3;
constexpr std::size_t kRepBytes = kRepCount * sizeof(std::uint32_t);
constexpr std::size_t kMinimumHeaderSize = kMagicAndIdSize + kRepBytes;
constexpr std::uint32_t kZstdBlockSizeMax = 128U * 1024U;

std::uint32_t highbit32(std::uint32_t value) {
  std::uint32_t high_bit = 0;
  while (value >>= 1)
    ++high_bit;
  return high_bit;
}

template <std::size_t SymbolCount, std::size_t StateCount,
          unsigned int MaxTableLog>
void build_fse_encoder_tables(ParsedFseTable<SymbolCount, StateCount> &table,
                              const char *name) {
  static_assert(StateCount == (std::size_t{1} << MaxTableLog),
                "FSE state count must equal 2^MaxTableLog");

  const std::uint32_t table_size = std::uint32_t{1} << table.table_log;
  const std::uint32_t table_mask = table_size - 1;
  const std::uint32_t step = (table_size >> 1) + (table_size >> 3) + 3;
  std::array<std::uint16_t, SymbolCount + 1> cumul{};
  std::array<std::uint8_t, StateCount> table_symbol{};

  std::uint32_t normalized_total = 0;
  std::uint32_t high_threshold = table_size - 1;
  for (std::size_t symbol = 0; symbol < SymbolCount; ++symbol) {
    const std::int16_t norm = table.normalized_counts[symbol];
    if (norm < -1)
      throw std::runtime_error(std::string("invalid dictionary ") + name +
                               " FSE normalized count");

    if (norm == -1) {
      ++normalized_total;
      cumul[symbol + 1] = static_cast<std::uint16_t>(cumul[symbol] + 1);
      table_symbol[high_threshold--] = static_cast<std::uint8_t>(symbol);
    } else {
      normalized_total += static_cast<std::uint32_t>(norm);
      cumul[symbol + 1] = static_cast<std::uint16_t>(
          cumul[symbol] + static_cast<std::uint16_t>(norm));
    }
  }
  if (normalized_total != table_size)
    throw std::runtime_error(std::string("invalid dictionary ") + name +
                             " FSE normalized-count sum");

  std::uint32_t position = 0;
  for (std::size_t symbol = 0; symbol < SymbolCount; ++symbol) {
    const std::int16_t norm = table.normalized_counts[symbol];
    for (std::int16_t occurrence = 0; occurrence < norm; ++occurrence) {
      table_symbol[position] = static_cast<std::uint8_t>(symbol);
      do {
        position = (position + step) & table_mask;
      } while (position > high_threshold);
    }
  }
  if (position != 0)
    throw std::runtime_error(std::string("invalid dictionary ") + name +
                             " FSE symbol spread");

  for (std::uint32_t state = 0; state < table_size; ++state) {
    const std::uint8_t symbol = table_symbol[state];
    const std::uint16_t index = cumul[symbol]++;
    table.state_table[index] = static_cast<std::uint16_t>(table_size + state);
  }

  constexpr std::uint32_t kTransformFieldBits = MaxTableLog + 2;
  constexpr std::uint32_t kTransformFieldMask =
      (std::uint32_t{1} << kTransformFieldBits) - 1;
  constexpr std::uint32_t kThresholdShift = kTransformFieldBits;
  constexpr std::uint32_t kBaseBitsShift = 2 * kTransformFieldBits;

  std::uint32_t total = 0;
  for (std::size_t symbol = 0; symbol < SymbolCount; ++symbol) {
    const std::int16_t norm = table.normalized_counts[symbol];
    std::int32_t delta_find_state = 0;
    std::uint32_t threshold = 0;
    std::uint32_t base_bits = 0;

    if (norm == 0) {
      base_bits = table.table_log;
      threshold = kTransformFieldMask;
    } else if (norm == -1 || norm == 1) {
      base_bits = table.table_log - 1;
      threshold = table_size;
      delta_find_state = static_cast<std::int32_t>(total) - 1;
      ++total;
    } else {
      const std::uint32_t max_bits_out =
          table.table_log - highbit32(static_cast<std::uint32_t>(norm - 1));
      base_bits = max_bits_out - 1;
      threshold = static_cast<std::uint32_t>(norm) << max_bits_out;
      delta_find_state =
          static_cast<std::int32_t>(total) - static_cast<std::int32_t>(norm);
      total += static_cast<std::uint32_t>(norm);
    }

    table.symbol_transforms[symbol] =
        (static_cast<std::uint32_t>(delta_find_state) & kTransformFieldMask) |
        ((threshold & kTransformFieldMask) << kThresholdShift) |
        (base_bits << kBaseBitsShift);
  }
}

template <std::size_t SymbolCount, std::size_t StateCount,
          unsigned int MaxTableLog>
void parse_fse_table(ParsedFseTable<SymbolCount, StateCount> &table,
                     const std::uint8_t *src, std::size_t src_size,
                     const char *name) {
  unsigned int max_symbol = static_cast<unsigned int>(SymbolCount - 1);
  unsigned int table_log = 0;
  const std::size_t header_size = FSE_readNCount(
      table.normalized_counts.data(), &max_symbol, &table_log, src, src_size);
  if (FSE_isError(header_size)) {
    throw std::runtime_error(std::string("invalid dictionary ") + name +
                             " FSE table: " + FSE_getErrorName(header_size));
  }
  if (header_size == 0 || header_size > src_size || max_symbol >= SymbolCount ||
      table_log < FSE_MIN_TABLELOG || table_log > MaxTableLog) {
    throw std::runtime_error(std::string("invalid dictionary ") + name +
                             " FSE table dimensions");
  }

  table.header_size = header_size;
  table.table_log = static_cast<std::uint8_t>(table_log);
  table.max_symbol = static_cast<std::uint8_t>(max_symbol);
  build_fse_encoder_tables<SymbolCount, StateCount, MaxTableLog>(table, name);
}

template <std::size_t SymbolCount, std::size_t StateCount>
DictionaryFseRepeatMode
dictionary_fse_repeat_mode(const ParsedFseTable<SymbolCount, StateCount> &table,
                           unsigned int required_max_symbol) {
  if (table.max_symbol < required_max_symbol)
    return DictionaryFseRepeatMode::check;

  for (unsigned int symbol = 0; symbol <= required_max_symbol; ++symbol) {
    if (table.normalized_counts[symbol] == 0)
      return DictionaryFseRepeatMode::check;
  }
  return DictionaryFseRepeatMode::valid;
}

void parse_huffman_table(ParsedDictionary &parsed) {
  std::array<BYTE, DICT_HUF_TABLE_ENTRIES> weights{};
  std::array<U32, HUF_TABLELOG_MAX + 1> rank_stats{};
  U32 symbol_count = 0;
  U32 table_log = 0;

  const std::size_t entropy_bytes =
      parsed.header_size - kMagicAndIdSize - kRepBytes;
  const std::uint8_t *const huf_src = parsed.bytes.data() + kMagicAndIdSize;
  const std::size_t huf_size =
      HUF_readStats(weights.data(), weights.size(), rank_stats.data(),
                    &symbol_count, &table_log, huf_src, entropy_bytes);
  if (HUF_isError(huf_size)) {
    throw std::runtime_error(std::string("invalid dictionary Huffman table: ") +
                             HUF_getErrorName(huf_size));
  }
  if (huf_size == 0 || huf_size > entropy_bytes || symbol_count == 0 ||
      symbol_count > DICT_HUF_TABLE_ENTRIES) {
    throw std::runtime_error("invalid dictionary Huffman table dimensions");
  }
  if (table_log == 0 || table_log > DICT_HUF_MAX_TABLE_LOG) {
    throw std::runtime_error(
        "dictionary Huffman tableLog exceeds the kernel limit");
  }

  std::array<std::uint16_t, DICT_HUF_MAX_TABLE_LOG + 1> count_by_length{};
  std::array<std::uint16_t, DICT_HUF_MAX_TABLE_LOG + 1> value_by_length{};
  std::array<std::uint8_t, DICT_HUF_TABLE_ENTRIES> lengths{};
  bool has_zero_weight = false;

  for (U32 symbol = 0; symbol < symbol_count; ++symbol) {
    const U32 weight = weights[symbol];
    if (weight > table_log)
      throw std::runtime_error("invalid dictionary Huffman weight");

    const U32 length = weight == 0 ? 0 : table_log + 1 - weight;
    has_zero_weight |= weight == 0;
    if (length > DICT_HUF_MAX_TABLE_LOG)
      throw std::runtime_error("invalid dictionary Huffman code length");
    lengths[symbol] = static_cast<std::uint8_t>(length);
    if (length != 0)
      ++count_by_length[length];
  }

  std::uint16_t minimum = 0;
  for (U32 length = table_log; length > 0; --length) {
    value_by_length[length] = minimum;
    minimum =
        static_cast<std::uint16_t>((minimum + count_by_length[length]) >> 1);
  }

  constexpr std::uint16_t kCodeMask =
      (std::uint16_t{1} << DICT_HUF_CODE_BITS) - 1;
  for (U32 symbol = 0; symbol < symbol_count; ++symbol) {
    const std::uint8_t length = lengths[symbol];
    const std::uint16_t code = length == 0 ? 0 : value_by_length[length]++;
    if (code > kCodeMask)
      throw std::runtime_error("dictionary Huffman code exceeds kernel width");
    parsed.huf_table[symbol] = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(length) << DICT_HUF_CODE_BITS) | code);
  }

  parsed.huf_header_size = huf_size;
  parsed.huf_table_log = static_cast<std::uint8_t>(table_log);
  parsed.huf_max_symbol = static_cast<std::uint8_t>(symbol_count - 1);
  parsed.huf_repeat_mode =
      symbol_count == DICT_HUF_TABLE_ENTRIES && !has_zero_weight
          ? DictionaryHufRepeatMode::valid
          : DictionaryHufRepeatMode::check;
}

void parse_fse_tables(ParsedDictionary &parsed) {
  const std::size_t rep_offset = parsed.header_size - kRepBytes;
  std::size_t cursor = kMagicAndIdSize + parsed.huf_header_size;
  if (cursor >= rep_offset)
    throw std::runtime_error("dictionary has no sequence FSE tables");

  parse_fse_table<DICT_OF_SYMBOL_ENTRIES, DICT_OF_STATE_ENTRIES,
                  DICT_OF_MAX_TABLE_LOG>(
      parsed.of_fse, parsed.bytes.data() + cursor, rep_offset - cursor, "OF");
  cursor += parsed.of_fse.header_size;

  parse_fse_table<DICT_ML_SYMBOL_ENTRIES, DICT_ML_STATE_ENTRIES,
                  DICT_ML_MAX_TABLE_LOG>(
      parsed.ml_fse, parsed.bytes.data() + cursor, rep_offset - cursor, "ML");
  cursor += parsed.ml_fse.header_size;

  parse_fse_table<DICT_LL_SYMBOL_ENTRIES, DICT_LL_STATE_ENTRIES,
                  DICT_LL_MAX_TABLE_LOG>(
      parsed.ll_fse, parsed.bytes.data() + cursor, rep_offset - cursor, "LL");
  cursor += parsed.ll_fse.header_size;

  if (cursor != rep_offset)
    throw std::runtime_error(
        "dictionary entropy header has trailing bytes before repeat offsets");

  unsigned int required_of_max = DICT_OF_MAX_SYMBOL;
  if (parsed.content_size <=
      std::numeric_limits<std::uint32_t>::max() - kZstdBlockSizeMax) {
    const std::uint32_t max_offset =
        static_cast<std::uint32_t>(parsed.content_size) + kZstdBlockSizeMax;
    required_of_max =
        std::min<unsigned int>(highbit32(max_offset), DICT_OF_MAX_SYMBOL);
  }

  parsed.of_fse.repeat_mode =
      dictionary_fse_repeat_mode(parsed.of_fse, required_of_max);
  parsed.ml_fse.repeat_mode =
      dictionary_fse_repeat_mode(parsed.ml_fse, DICT_ML_MAX_SYMBOL);
  parsed.ll_fse.repeat_mode =
      dictionary_fse_repeat_mode(parsed.ll_fse, DICT_LL_MAX_SYMBOL);
}

std::uint32_t read_u32_le(const std::uint8_t *data) {
  return static_cast<std::uint32_t>(data[0]) |
         (static_cast<std::uint32_t>(data[1]) << 8) |
         (static_cast<std::uint32_t>(data[2]) << 16) |
         (static_cast<std::uint32_t>(data[3]) << 24);
}

std::vector<std::uint8_t> read_binary_file(const std::string &path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input)
    throw std::runtime_error("failed to open dictionary: " + path);

  const std::streampos end = input.tellg();
  if (end < 0)
    throw std::runtime_error("failed to determine dictionary size: " + path);

  const auto file_size = static_cast<unsigned long long>(end);
  if (file_size > std::numeric_limits<std::size_t>::max())
    throw std::runtime_error("dictionary is too large for this host: " + path);

  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(file_size));
  input.seekg(0, std::ios::beg);
  if (!bytes.empty()) {
    input.read(reinterpret_cast<char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!input)
      throw std::runtime_error("failed to read dictionary: " + path);
  }
  return bytes;
}

}

const std::uint8_t *ParsedDictionary::content_data() const {
  return bytes.data() + content_offset;
}

ParsedDictionary parse_dictionary(std::vector<std::uint8_t> dictionary_bytes) {
  if (dictionary_bytes.size() < kMinimumHeaderSize)
    throw std::runtime_error("dictionary is too small");

  if (read_u32_le(dictionary_bytes.data()) != kZstdDictionaryMagic)
    throw std::runtime_error("not a formatted Zstd dictionary");

  const std::size_t header_size =
      ZDICT_getDictHeaderSize(dictionary_bytes.data(), dictionary_bytes.size());
  if (ZDICT_isError(header_size)) {
    throw std::runtime_error(std::string("invalid Zstd dictionary: ") +
                             ZDICT_getErrorName(header_size));
  }

  if (header_size < kMinimumHeaderSize ||
      header_size >= dictionary_bytes.size()) {
    throw std::runtime_error("invalid dictionary header/content boundary");
  }

  const std::uint32_t dict_id =
      ZDICT_getDictID(dictionary_bytes.data(), dictionary_bytes.size());
  if (dict_id == 0)
    throw std::runtime_error("formatted dictionary has an invalid DictID");

  ParsedDictionary parsed;
  parsed.bytes = std::move(dictionary_bytes);
  parsed.dict_id = dict_id;
  parsed.header_size = header_size;
  parsed.content_offset = header_size;
  parsed.content_size = parsed.bytes.size() - header_size;

  parse_huffman_table(parsed);
  parse_fse_tables(parsed);

  const std::uint8_t *rep_data = parsed.bytes.data() + header_size - kRepBytes;
  for (std::size_t i = 0; i < kRepCount; ++i) {
    parsed.rep[i] = read_u32_le(rep_data + i * sizeof(std::uint32_t));
    if (parsed.rep[i] == 0 || parsed.rep[i] > parsed.content_size)
      throw std::runtime_error("dictionary contains an invalid repeat offset");
  }

  return parsed;
}

ParsedDictionary load_dictionary(const std::string &path) {
  return parse_dictionary(read_binary_file(path));
}

}
