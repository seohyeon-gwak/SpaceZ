#pragma once

constexpr unsigned int DICT_LAYOUT_ALIGNMENT = 8;
constexpr unsigned int DICT_AXI_WORD_BYTES = 64;

constexpr unsigned int DICT_HUF_TABLE_ENTRIES = 256;
constexpr unsigned int DICT_HUF_CODE_BITS = 9;
constexpr unsigned int DICT_HUF_LENGTH_BITS = 4;
constexpr unsigned int DICT_HUF_ENTRY_BYTES = 2;
constexpr unsigned int DICT_HUF_STREAM_BYTES = 2 * DICT_HUF_ENTRY_BYTES;
constexpr unsigned int DICT_HUF_TABLE_BYTES =
    DICT_HUF_TABLE_ENTRIES * DICT_HUF_ENTRY_BYTES;
constexpr unsigned int DICT_HUF_MAX_TABLE_LOG = 11;
constexpr unsigned int DICT_HUF_METADATA_BYTES = 4;
constexpr unsigned int DICT_HUF_META_REPEAT_MODE_OFFSET = 0;
constexpr unsigned int DICT_HUF_META_TABLE_LOG_OFFSET = 1;
constexpr unsigned int DICT_HUF_META_MAX_SYMBOL_OFFSET = 2;
constexpr unsigned int DICT_HUF_REPEAT_NONE = 0;
constexpr unsigned int DICT_HUF_REPEAT_CHECK = 1;
constexpr unsigned int DICT_HUF_REPEAT_VALID = 2;

constexpr unsigned int DICT_FSE_METADATA_BYTES = 8;
constexpr unsigned int DICT_FSE_SYMBOL_TT_LANE_BYTES = 8;
constexpr unsigned int DICT_FSE_STATE_LANE_BYTES = 8;

constexpr unsigned int DICT_FSE_META_TABLE_LOG_OFFSET = 0;
constexpr unsigned int DICT_FSE_META_MAX_SYMBOL_OFFSET = 1;
constexpr unsigned int DICT_FSE_META_REPEAT_MODE_OFFSET = 2;
constexpr unsigned int DICT_FSE_META_RESERVED_OFFSET = 3;
constexpr unsigned int DICT_FSE_META_HEADER_SIZE_OFFSET = 4;
constexpr unsigned int DICT_FSE_META_ENTRY_COUNT_OFFSET = 6;

constexpr unsigned int
dict_fse_transform_field_bits(unsigned int max_table_log) {
  return max_table_log + 2;
}
constexpr unsigned int
dict_fse_transform_delta_shift(unsigned int  ) {
  return 0;
}
constexpr unsigned int
dict_fse_transform_threshold_shift(unsigned int max_table_log) {
  return dict_fse_transform_field_bits(max_table_log);
}
constexpr unsigned int
dict_fse_transform_base_bits_shift(unsigned int max_table_log) {
  return 2 * dict_fse_transform_field_bits(max_table_log);
}
constexpr unsigned int
dict_fse_transform_field_mask(unsigned int max_table_log) {
  return (1U << dict_fse_transform_field_bits(max_table_log)) - 1;
}
constexpr unsigned int
dict_fse_transform_entry_bits(unsigned int max_table_log) {
  return dict_fse_transform_base_bits_shift(max_table_log) + 4;
}

constexpr unsigned int DICT_FSE_REPEAT_NONE = 0;
constexpr unsigned int DICT_FSE_REPEAT_CHECK = 1;
constexpr unsigned int DICT_FSE_REPEAT_VALID = 2;

constexpr unsigned int DICT_OF_MAX_SYMBOL = 31;
constexpr unsigned int DICT_ML_MAX_SYMBOL = 52;
constexpr unsigned int DICT_LL_MAX_SYMBOL = 35;
constexpr unsigned int DICT_OF_MAX_TABLE_LOG = 8;
constexpr unsigned int DICT_ML_MAX_TABLE_LOG = 9;
constexpr unsigned int DICT_LL_MAX_TABLE_LOG = 9;

constexpr unsigned int DICT_OF_SYMBOL_ENTRIES = DICT_OF_MAX_SYMBOL + 1;
constexpr unsigned int DICT_ML_SYMBOL_ENTRIES = DICT_ML_MAX_SYMBOL + 1;
constexpr unsigned int DICT_LL_SYMBOL_ENTRIES = DICT_LL_MAX_SYMBOL + 1;
constexpr unsigned int DICT_OF_STATE_ENTRIES = 1U << DICT_OF_MAX_TABLE_LOG;
constexpr unsigned int DICT_ML_STATE_ENTRIES = 1U << DICT_ML_MAX_TABLE_LOG;
constexpr unsigned int DICT_LL_STATE_ENTRIES = 1U << DICT_LL_MAX_TABLE_LOG;
constexpr unsigned int DICT_OF_SYMBOL_TT_LANES =
    (DICT_OF_SYMBOL_ENTRIES + 1) / 2;
constexpr unsigned int DICT_ML_SYMBOL_TT_LANES =
    (DICT_ML_SYMBOL_ENTRIES + 1) / 2;
constexpr unsigned int DICT_LL_SYMBOL_TT_LANES =
    (DICT_LL_SYMBOL_ENTRIES + 1) / 2;

constexpr unsigned int DICT_OF_FSE_SYMBOL_TT_REL_OFFSET =
    DICT_FSE_METADATA_BYTES;
constexpr unsigned int DICT_OF_FSE_BLOCK_BYTES =
    DICT_OF_FSE_SYMBOL_TT_REL_OFFSET +
    DICT_OF_SYMBOL_TT_LANES * DICT_FSE_SYMBOL_TT_LANE_BYTES;

constexpr unsigned int DICT_ML_FSE_SYMBOL_TT_REL_OFFSET =
    DICT_FSE_METADATA_BYTES;
constexpr unsigned int DICT_ML_FSE_BLOCK_BYTES =
    DICT_ML_FSE_SYMBOL_TT_REL_OFFSET +
    DICT_ML_SYMBOL_TT_LANES * DICT_FSE_SYMBOL_TT_LANE_BYTES;

constexpr unsigned int DICT_LL_FSE_SYMBOL_TT_REL_OFFSET =
    DICT_FSE_METADATA_BYTES;
constexpr unsigned int DICT_LL_FSE_BLOCK_BYTES =
    DICT_LL_FSE_SYMBOL_TT_REL_OFFSET +
    DICT_LL_SYMBOL_TT_LANES * DICT_FSE_SYMBOL_TT_LANE_BYTES;

constexpr unsigned int DICT_OF_STATE_BITS = DICT_OF_MAX_TABLE_LOG + 1;
constexpr unsigned int DICT_ML_STATE_BITS = DICT_ML_MAX_TABLE_LOG + 1;
constexpr unsigned int DICT_LL_STATE_BITS = DICT_LL_MAX_TABLE_LOG + 1;
constexpr unsigned int DICT_OF_STATE_PAIR_BITS = 2 * DICT_OF_STATE_BITS;
constexpr unsigned int DICT_ML_STATE_PAIR_BITS = 2 * DICT_ML_STATE_BITS;
constexpr unsigned int DICT_LL_STATE_PAIR_BITS = 2 * DICT_LL_STATE_BITS;
constexpr unsigned int DICT_OF_STATE_SHIFT = 0;
constexpr unsigned int DICT_ML_STATE_SHIFT =
    DICT_OF_STATE_SHIFT + DICT_OF_STATE_PAIR_BITS;
constexpr unsigned int DICT_LL_STATE_SHIFT =
    DICT_ML_STATE_SHIFT + DICT_ML_STATE_PAIR_BITS;
constexpr unsigned int DICT_STATE_LANE_BITS =
    DICT_LL_STATE_SHIFT + DICT_LL_STATE_PAIR_BITS;
constexpr unsigned int DICT_STATE_LANE_COUNT = DICT_LL_STATE_ENTRIES / 2;
constexpr unsigned int DICT_FSE_STATE_TABLE_BYTES =
    DICT_STATE_LANE_COUNT * DICT_FSE_STATE_LANE_BYTES;

constexpr unsigned int DICT_HUF_TABLE_WORDS = DICT_HUF_TABLE_ENTRIES / 2;
constexpr unsigned int DICT_HUF_BLOCK_WORDS = DICT_HUF_TABLE_WORDS;
constexpr unsigned int DICT_OF_FSE_BLOCK_WORDS = DICT_OF_SYMBOL_TT_LANES;
constexpr unsigned int DICT_ML_FSE_BLOCK_WORDS = DICT_ML_SYMBOL_TT_LANES;
constexpr unsigned int DICT_LL_FSE_BLOCK_WORDS = DICT_LL_SYMBOL_TT_LANES;
constexpr unsigned int DICT_FSE_STATE_WORDS = DICT_STATE_LANE_COUNT;

constexpr unsigned int DICT_HUF_TABLE_WORD_OFFSET = 0;
constexpr unsigned int DICT_HUF_METADATA_WORD_OFFSET =
    DICT_HUF_TABLE_WORD_OFFSET;
constexpr unsigned int DICT_OF_FSE_WORD_OFFSET =
    DICT_HUF_TABLE_WORD_OFFSET + DICT_HUF_BLOCK_WORDS;
constexpr unsigned int DICT_ML_FSE_WORD_OFFSET =
    DICT_OF_FSE_WORD_OFFSET + DICT_OF_FSE_BLOCK_WORDS;
constexpr unsigned int DICT_LL_FSE_WORD_OFFSET =
    DICT_ML_FSE_WORD_OFFSET + DICT_ML_FSE_BLOCK_WORDS;
constexpr unsigned int DICT_FSE_STATE_WORD_OFFSET =
    DICT_LL_FSE_WORD_OFFSET + DICT_LL_FSE_BLOCK_WORDS;
constexpr unsigned int DICT_ENTROPY_TABLE_WORDS =
    DICT_FSE_STATE_WORD_OFFSET + DICT_FSE_STATE_WORDS;

constexpr unsigned int DICT_HUF_TABLE_OFFSET =
    DICT_HUF_TABLE_WORD_OFFSET * DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_HUF_METADATA_OFFSET =
    DICT_HUF_METADATA_WORD_OFFSET * DICT_AXI_WORD_BYTES + DICT_HUF_STREAM_BYTES;
constexpr unsigned int DICT_OF_FSE_SYMBOL_TT_OFFSET =
    DICT_OF_FSE_WORD_OFFSET * DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_ML_FSE_SYMBOL_TT_OFFSET =
    DICT_ML_FSE_WORD_OFFSET * DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_LL_FSE_SYMBOL_TT_OFFSET =
    DICT_LL_FSE_WORD_OFFSET * DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_OF_FSE_OFFSET =
    DICT_OF_FSE_SYMBOL_TT_OFFSET + DICT_FSE_SYMBOL_TT_LANE_BYTES;
constexpr unsigned int DICT_ML_FSE_OFFSET =
    DICT_ML_FSE_SYMBOL_TT_OFFSET + DICT_FSE_SYMBOL_TT_LANE_BYTES;
constexpr unsigned int DICT_LL_FSE_OFFSET =
    DICT_LL_FSE_SYMBOL_TT_OFFSET + DICT_FSE_SYMBOL_TT_LANE_BYTES;
constexpr unsigned int DICT_FSE_STATE_OFFSET =
    DICT_FSE_STATE_WORD_OFFSET * DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_ENTROPY_TABLE_BYTES =
    DICT_ENTROPY_TABLE_WORDS * DICT_AXI_WORD_BYTES;

static_assert(DICT_HUF_TABLE_BYTES % DICT_LAYOUT_ALIGNMENT == 0 &&
                  DICT_HUF_STREAM_BYTES + DICT_HUF_METADATA_BYTES <=
                      DICT_AXI_WORD_BYTES,
              "invalid Huffman AXI layout");
static_assert(DICT_FSE_SYMBOL_TT_LANE_BYTES + DICT_FSE_METADATA_BYTES <=
                  DICT_AXI_WORD_BYTES,
              "FSE lane and metadata exceed AXI word");
static_assert(DICT_OF_FSE_BLOCK_BYTES % DICT_LAYOUT_ALIGNMENT == 0 &&
                  DICT_ML_FSE_BLOCK_BYTES % DICT_LAYOUT_ALIGNMENT == 0 &&
                  DICT_LL_FSE_BLOCK_BYTES % DICT_LAYOUT_ALIGNMENT == 0 &&
                  DICT_FSE_STATE_OFFSET % DICT_LAYOUT_ALIGNMENT == 0 &&
                  DICT_ENTROPY_TABLE_BYTES % DICT_LAYOUT_ALIGNMENT == 0,
              "FSE suffix sections must be dictionary-word aligned");
static_assert(DICT_STATE_LANE_BITS <= DICT_FSE_STATE_LANE_BYTES * 8,
              "FSE state exceeds transfer word");
static_assert(2 * dict_fse_transform_entry_bits(DICT_OF_MAX_TABLE_LOG) <= 64 &&
                  2 * dict_fse_transform_entry_bits(DICT_ML_MAX_TABLE_LOG) <=
                      64 &&
                  2 * dict_fse_transform_entry_bits(DICT_LL_MAX_TABLE_LOG) <=
                      64,
              "SymbolTransform pair exceeds lane width");
static_assert(DICT_OF_STATE_ENTRIES * 2 == DICT_ML_STATE_ENTRIES &&
                  DICT_ML_STATE_ENTRIES == DICT_LL_STATE_ENTRIES,
              "state counts require ML = LL = 2 * OF");

constexpr unsigned int DICT_HASH_TABLE_LANE_BYTES = 8;
constexpr unsigned int DICT_HASH_TABLE_AXI_BYTES = DICT_AXI_WORD_BYTES;
constexpr unsigned int DICT_HASH_TABLE_ENTRIES_PER_WORD =
    DICT_HASH_TABLE_AXI_BYTES / DICT_HASH_TABLE_LANE_BYTES;
constexpr unsigned int DICT_HASH_ENTRY_POS_SHIFT = 32;

