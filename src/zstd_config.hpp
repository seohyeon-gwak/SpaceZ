#pragma once
#ifndef ZSTD_ENABLE_DICTIONARY
#define ZSTD_ENABLE_DICTIONARY 0
#endif

#if ZSTD_ENABLE_DICTIONARY != 0 && ZSTD_ENABLE_DICTIONARY != 1
#error "ZSTD_ENABLE_DICTIONARY must be 0 or 1"
#endif

constexpr bool ZSTD_DICTIONARY_ENABLED = ZSTD_ENABLE_DICTIONARY != 0;

#ifndef ZSTD_LZ77_BYTES
#define ZSTD_LZ77_BYTES 2
#endif
#if ZSTD_LZ77_BYTES != 1 && ZSTD_LZ77_BYTES != 2
#error "ZSTD_LZ77_BYTES must be 1 or 2"
#endif
#define ZSTD_LZ77_2X (ZSTD_LZ77_BYTES == 2)
#if (defined(ZSTD_HUF_BYTES) && ZSTD_HUF_BYTES != 2) || \
    (defined(ZSTD_HUF_TABLE_LANES) && ZSTD_HUF_TABLE_LANES != 4) || \
    (defined(ZSTD_LITERAL_SORT_RADIX) && ZSTD_LITERAL_SORT_RADIX != 1) || \
    (defined(ZSTD_LITERAL_SORT_INSERTION) && ZSTD_LITERAL_SORT_INSERTION != 0)
#error "This release uses Huffman 2B, table 4 lanes and radix sorting"
#endif
#define ZSTD_HUF_BYTES 2
#define ZSTD_HUF_TABLE_LANES 4
#ifndef ZSTD_LZ77_HASH_BANKS
#define ZSTD_LZ77_HASH_BANKS 2
#endif
#if ZSTD_LZ77_HASH_BANKS != 2 && ZSTD_LZ77_HASH_BANKS != 4 &&                  \
    ZSTD_LZ77_HASH_BANKS != 8
#error "ZSTD_LZ77_HASH_BANKS must be 2, 4 or 8"
#endif

#ifndef N_LZ
#define N_LZ 1
#endif

#if N_LZ < 1
#error "N_LZ must be >= 1"
#endif

#if ZSTD_HAVE_GEN_LAYOUT
#include "gen_layout.hpp"
#endif

#ifndef ZSTD_MULTI_ENGINE
#define ZSTD_MULTI_ENGINE 1
#endif

#ifndef LZ_MAX_SET_SIZE
#define LZ_MAX_SET_SIZE N_LZ
#endif

#ifndef LZ_TOTAL_ENGINES
#define LZ_TOTAL_ENGINES N_LZ
#endif

#ifndef LZ_NSETS
#define LZ_NSETS 1
#endif

#if LZ_MAX_SET_SIZE > 8
#error "each LZ engine set supports at most 8 engines"
#endif

#if !ZSTD_HAVE_GEN_LAYOUT
constexpr int LZ_SET_SIZES[LZ_NSETS] = {N_LZ};
#endif

#ifndef ZSTD_CFG_WINDOW_LOG
#define ZSTD_CFG_WINDOW_LOG 10
#endif
#ifndef ZSTD_CFG_BLOCK_LOG
#define ZSTD_CFG_BLOCK_LOG 10
#endif
constexpr unsigned int WINDOW_LOG = ZSTD_CFG_WINDOW_LOG;
constexpr unsigned int BLOCK_LOG = ZSTD_CFG_BLOCK_LOG;

#ifndef ZSTD_CFG_CHAIN_LOG
#define ZSTD_CFG_CHAIN_LOG 12
#endif
#ifndef ZSTD_CFG_HASH_TABLE_LOG
#define ZSTD_CFG_HASH_TABLE_LOG 13
#endif
constexpr unsigned int CHAIN_LOG = ZSTD_CFG_CHAIN_LOG;
constexpr unsigned int HASH_TABLE_LOG = ZSTD_CFG_HASH_TABLE_LOG;

#ifndef ZSTD_CFG_SRC_SHORT_HASH_LOG
#define ZSTD_CFG_SRC_SHORT_HASH_LOG 12
#endif
#ifndef ZSTD_CFG_SRC_LONG_HASH_LOG
#define ZSTD_CFG_SRC_LONG_HASH_LOG 13
#endif
constexpr unsigned int SRC_SHORT_HASH_LOG = ZSTD_CFG_SRC_SHORT_HASH_LOG;
constexpr unsigned int SRC_LONG_HASH_LOG = ZSTD_CFG_SRC_LONG_HASH_LOG;

#if (ZSTD_CFG_CHAIN_LOG == 0) != (ZSTD_CFG_SRC_SHORT_HASH_LOG == 0)
#error "CHAIN_LOG and SRC_SHORT_HASH_LOG must both be zero or both be non-zero"
#endif
#if (ZSTD_CFG_HASH_TABLE_LOG == 0) != (ZSTD_CFG_SRC_LONG_HASH_LOG == 0)
#error                                                                         \
    "HASH_TABLE_LOG and SRC_LONG_HASH_LOG must both be zero or both be non-zero"
#endif

#if ZSTD_CFG_CHAIN_LOG == 0
#define ZSTD_HASH4_ENABLED 0
#else
#define ZSTD_HASH4_ENABLED 1
#endif

#if ZSTD_CFG_HASH_TABLE_LOG == 0
#define ZSTD_HASH8_ENABLED 0
#else
#define ZSTD_HASH8_ENABLED 1
#endif

#if !ZSTD_HASH4_ENABLED && !ZSTD_HASH8_ENABLED
#error "At least one of the hash4/hash8 LZ77 lanes must be enabled"
#endif
#ifndef ZSTD_CFG_DICT_CAPACITY_LOG
#define ZSTD_CFG_DICT_CAPACITY_LOG 10
#endif
constexpr unsigned int DICT_CAPACITY_LOG = ZSTD_CFG_DICT_CAPACITY_LOG;
#ifndef ZSTD_CFG_MAX_FILE_LOG
#define ZSTD_CFG_MAX_FILE_LOG 10
#endif
constexpr unsigned int MAX_FILE_LOG = ZSTD_CFG_MAX_FILE_LOG;

#ifndef ZSTD_CFG_LIT_HEADER_BURST_BEATS
#define ZSTD_CFG_LIT_HEADER_BURST_BEATS 32
#endif
#ifndef ZSTD_CFG_LIT_ENC_BURST_BEATS
#define ZSTD_CFG_LIT_ENC_BURST_BEATS 32
#endif
#ifndef ZSTD_CFG_RAW_LITERAL_BURST_BEATS
#define ZSTD_CFG_RAW_LITERAL_BURST_BEATS 64
#endif
#ifndef ZSTD_CFG_SEQ_HEADER_BURST_BEATS
#define ZSTD_CFG_SEQ_HEADER_BURST_BEATS 8
#endif
#ifndef ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS
#define ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS 16
#endif

static_assert(BLOCK_LOG >= 6 && BLOCK_LOG <= 17, "BLOCK_LOG must be 6..17");
static_assert(WINDOW_LOG < 32, "WINDOW_LOG must be below 32");
static_assert(WINDOW_LOG >= 10 || MAX_FILE_LOG <= WINDOW_LOG,
              "Multi-segment frames require WINDOW_LOG >= 10");
static_assert(BLOCK_LOG <= WINDOW_LOG,
              "BLOCK_LOG exceeds WINDOW_LOG");
#ifndef ZSTD_CFG_EPOCH_MAX
static_assert(MAX_FILE_LOG >= 9, "Default epoch counter requires MAX_FILE_LOG >= 9");
#endif
static_assert(MAX_FILE_LOG <= 39, "MAX_FILE_LOG must leave at least one epoch bit");
static_assert(
    MAX_FILE_LOG >= WINDOW_LOG,
    "MAX_FILE_LOG below WINDOW_LOG");
static_assert(DICT_CAPACITY_LOG >= 6 && DICT_CAPACITY_LOG < 32,
              "DICT_CAPACITY_LOG must be 6..31");
static_assert(MAX_FILE_LOG >= DICT_CAPACITY_LOG,
              "MAX_FILE_LOG below DICT_CAPACITY_LOG");
static_assert(SRC_SHORT_HASH_LOG <= CHAIN_LOG,
              "SRC_SHORT_HASH_LOG exceeds CHAIN_LOG");
static_assert(SRC_LONG_HASH_LOG <= HASH_TABLE_LOG,
              "SRC_LONG_HASH_LOG exceeds HASH_TABLE_LOG");
static_assert(!ZSTD_HASH4_ENABLED || (CHAIN_LOG >= 3 && CHAIN_LOG < 32),
              "Enabled CHAIN_LOG must be 3..31");
static_assert(!ZSTD_HASH8_ENABLED || (HASH_TABLE_LOG >= 3 && HASH_TABLE_LOG < 32),
              "Enabled HASH_TABLE_LOG must be 3..31");
constexpr unsigned int HUF_REPEAT_HEADER_OVERHEAD_BYTES = 2;
