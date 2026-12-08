#include "kernel_dictionary_builder.hpp"

#include "dictionary_parser.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>

namespace fpga_zstd {
namespace {

void store_u16_le(std::uint8_t *destination, std::uint16_t value) {
  destination[0] = static_cast<std::uint8_t>(value);
  destination[1] = static_cast<std::uint8_t>(value >> 8);
}

void store_u64_le(std::uint8_t *destination, std::uint64_t value) {
  for (unsigned int byte = 0; byte < 8; ++byte)
    destination[byte] = static_cast<std::uint8_t>(value >> (byte * 8));
}

template <unsigned int MaxTableLog, std::size_t SymbolCount,
          std::size_t StateCount>
void pack_fse_symbol_table(
    std::uint8_t *entropy_suffix,
    const ParsedFseTable<SymbolCount, StateCount> &table,
    std::size_t metadata_offset, std::size_t symbol_offset) {
  if (table.header_size > std::numeric_limits<std::uint16_t>::max() ||
      SymbolCount > std::numeric_limits<std::uint16_t>::max())
    throw std::runtime_error("dictionary FSE metadata exceeds wire width");

  entropy_suffix[metadata_offset + DICT_FSE_META_TABLE_LOG_OFFSET] =
      table.table_log;
  entropy_suffix[metadata_offset + DICT_FSE_META_MAX_SYMBOL_OFFSET] =
      table.max_symbol;
  entropy_suffix[metadata_offset + DICT_FSE_META_REPEAT_MODE_OFFSET] =
      static_cast<std::uint8_t>(table.repeat_mode);
  entropy_suffix[metadata_offset + DICT_FSE_META_RESERVED_OFFSET] = 0;
  store_u16_le(entropy_suffix + metadata_offset +
                   DICT_FSE_META_HEADER_SIZE_OFFSET,
               static_cast<std::uint16_t>(table.header_size));
  store_u16_le(entropy_suffix + metadata_offset +
                   DICT_FSE_META_ENTRY_COUNT_OFFSET,
               static_cast<std::uint16_t>(SymbolCount));

  constexpr unsigned int entry_bits =
      dict_fse_transform_entry_bits(MaxTableLog);
  constexpr std::uint64_t entry_mask =
      (std::uint64_t{1} << entry_bits) - 1;
  for (std::size_t lane_i = 0; lane_i < (SymbolCount + 1) / 2; ++lane_i) {
    const std::size_t symbol_i = lane_i * 2;
    std::uint64_t lane = table.symbol_transforms[symbol_i] & entry_mask;
    if (symbol_i + 1 < SymbolCount) {
      lane |= (static_cast<std::uint64_t>(
                   table.symbol_transforms[symbol_i + 1]) &
               entry_mask)
              << entry_bits;
    }
    store_u64_le(entropy_suffix + symbol_offset +
                     lane_i * DICT_AXI_WORD_BYTES,
                 lane);
  }
}

void pack_fse_state_tables(std::uint8_t *entropy_suffix,
                           const ParsedOffFseTable &of_table,
                           const ParsedMatchLengthFseTable &ml_table,
                           const ParsedLiteralLengthFseTable &ll_table) {
  for (std::size_t lane_i = 0; lane_i < DICT_STATE_LANE_COUNT; ++lane_i) {
    const std::size_t state_i = lane_i * 2;
    std::uint64_t lane = 0;

    if (state_i < of_table.state_table.size()) {
      lane |= static_cast<std::uint64_t>(of_table.state_table[state_i])
              << DICT_OF_STATE_SHIFT;
      lane |= static_cast<std::uint64_t>(of_table.state_table[state_i + 1])
              << (DICT_OF_STATE_SHIFT + DICT_OF_STATE_BITS);
    }
    lane |= static_cast<std::uint64_t>(ml_table.state_table[state_i])
            << DICT_ML_STATE_SHIFT;
    lane |= static_cast<std::uint64_t>(ml_table.state_table[state_i + 1])
            << (DICT_ML_STATE_SHIFT + DICT_ML_STATE_BITS);
    lane |= static_cast<std::uint64_t>(ll_table.state_table[state_i])
            << DICT_LL_STATE_SHIFT;
    lane |= static_cast<std::uint64_t>(ll_table.state_table[state_i + 1])
            << (DICT_LL_STATE_SHIFT + DICT_LL_STATE_BITS);

    store_u64_le(entropy_suffix + DICT_FSE_STATE_OFFSET +
                     lane_i * DICT_AXI_WORD_BYTES,
                 lane);
  }
}

}

KernelDictionaryImage
build_kernel_dictionary(const std::string &zstd_dictionary_path) {
  const ParsedDictionary dictionary = load_dictionary(zstd_dictionary_path);
  if (dictionary.content_size == 0 ||
      dictionary.content_size > (std::size_t{1} << DICT_CAPACITY_LOG) ||
      dictionary.content_size >
          std::numeric_limits<std::uint32_t>::max())
    throw std::runtime_error("dictionary content size exceeds kernel capacity");

  KernelDictionaryImage image;
  image.dict_id = dictionary.dict_id;
  image.dict_size = static_cast<std::uint32_t>(dictionary.content_size);
  image.rep = dictionary.rep;
  image.source_dictionary_size = dictionary.bytes.size();
  image.source_dictionary_hash = kernel_dictionary_hash_bytes(
      dictionary.bytes.data(), dictionary.bytes.size());
  image.content_image.assign(KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES, 0);
  image.hash_tables.assign(KERNEL_DICTIONARY_HASH_ENTRIES, 0);

  std::memcpy(image.content_image.data(), dictionary.content_data(),
              dictionary.content_size);
  for (std::size_t pair_i = 0; pair_i < DICT_HUF_TABLE_WORDS; ++pair_i) {
    const std::size_t entry_i = pair_i * 2;
    const std::size_t offset = (std::size_t{1} << DICT_CAPACITY_LOG) +
                               DICT_HUF_TABLE_OFFSET +
                               pair_i * DICT_AXI_WORD_BYTES;
    store_u16_le(image.content_image.data() + offset,
                 dictionary.huf_table[entry_i]);
    store_u16_le(image.content_image.data() + offset + DICT_HUF_ENTRY_BYTES,
                 dictionary.huf_table[entry_i + 1]);
  }

  std::uint8_t *const entropy_suffix =
      image.content_image.data() + (std::size_t{1} << DICT_CAPACITY_LOG);
  entropy_suffix[DICT_HUF_METADATA_OFFSET +
                 DICT_HUF_META_REPEAT_MODE_OFFSET] =
      static_cast<std::uint8_t>(dictionary.huf_repeat_mode);
  entropy_suffix[DICT_HUF_METADATA_OFFSET +
                 DICT_HUF_META_TABLE_LOG_OFFSET] = dictionary.huf_table_log;
  entropy_suffix[DICT_HUF_METADATA_OFFSET +
                 DICT_HUF_META_MAX_SYMBOL_OFFSET] = dictionary.huf_max_symbol;

  pack_fse_symbol_table<DICT_OF_MAX_TABLE_LOG>(
      entropy_suffix, dictionary.of_fse, DICT_OF_FSE_OFFSET,
      DICT_OF_FSE_SYMBOL_TT_OFFSET);
  pack_fse_symbol_table<DICT_ML_MAX_TABLE_LOG>(
      entropy_suffix, dictionary.ml_fse, DICT_ML_FSE_OFFSET,
      DICT_ML_FSE_SYMBOL_TT_OFFSET);
  pack_fse_symbol_table<DICT_LL_MAX_TABLE_LOG>(
      entropy_suffix, dictionary.ll_fse, DICT_LL_FSE_OFFSET,
      DICT_LL_FSE_SYMBOL_TT_OFFSET);
  pack_fse_state_tables(entropy_suffix, dictionary.of_fse, dictionary.ml_fse,
                        dictionary.ll_fse);

  const std::uint8_t *const content = dictionary.content_data();
#if ZSTD_HASH8_ENABLED
  constexpr std::uint64_t prime8bytes = 0xCF1BBCDCB7A56463ULL;
#endif
#if ZSTD_HASH4_ENABLED
  constexpr std::uint32_t prime4bytes = 2654435761U;
#endif
#if ZSTD_HASH8_ENABLED
  for (std::uint64_t position = 0;
       position + 8 <= dictionary.content_size; ++position) {
    std::uint64_t bytes8 = 0;
    std::memcpy(&bytes8, content + position, sizeof(bytes8));
    const std::uint32_t hash = static_cast<std::uint32_t>(
        (bytes8 * prime8bytes) >> (64 - HASH_TABLE_LOG));
    image.hash_tables[hash] =
        ((position + 1) << DICT_HASH_ENTRY_POS_SHIFT) |
        static_cast<std::uint32_t>(bytes8);
  }
#endif
#if ZSTD_HASH4_ENABLED
  for (std::uint64_t position = 0;
       position + 4 <= dictionary.content_size; ++position) {
    std::uint32_t bytes4 = 0;
    std::memcpy(&bytes4, content + position, sizeof(bytes4));
    const std::uint32_t hash =
        static_cast<std::uint32_t>(bytes4 * prime4bytes) >> (32 - CHAIN_LOG);
    image.hash_tables[KERNEL_DICTIONARY_LONG_HASH_ENTRIES + hash] =
        ((position + 1) << DICT_HASH_ENTRY_POS_SHIFT) | bytes4;
  }
#endif

  validate_kernel_dictionary_image(image);
  return image;
}

}
