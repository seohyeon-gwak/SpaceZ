#pragma once
#include "io_layout.hpp"
#include <ap_int.h>
#define KB *(1 << 10)

#define MaxML 52
#define MaxLL 35
#define DefaultMaxOff 28
#define MaxOff 31
#define ZSTD_BLOCK_SIZE_MAX 131072
#define MIN_MATCH 3
#define MIN_MATCH_BYTE 4
#define ZSTD_REP_NUM 3
#define OFFSET_TO_OFFBASE(o) (o + ZSTD_REP_NUM)
#define REPCODE1_TO_OFFBASE REPCODE_TO_OFFBASE(1)
#define REPCODE2_TO_OFFBASE REPCODE_TO_OFFBASE(2)
#define REPCODE3_TO_OFFBASE REPCODE_TO_OFFBASE(3)
#define REPCODE_TO_OFFBASE(r) (r)

#define MLFSELog 9
#define LLFSELog 9
#define OffFSELog 8
#define LL_MAX_TABLELOG LLFSELog
#define ML_MAX_TABLELOG MLFSELog
#define OFF_MAX_TABLELOG OffFSELog
#define FSE_DEFAULT_TABLELOG 11
#define FSE_MIN_TABLELOG 5
#define FSE_MAX_TABLELOG 12
#define FSE_TABLESTEP(tableSize) (((tableSize) >> 1) + ((tableSize) >> 3) + 3)

constexpr unsigned int ZSTD_HLS_SEQUENCE_STRATEGY = 2;

constexpr unsigned int clog2(unsigned int x) {
  unsigned int r = 0;
  unsigned int v = x - 1;
  while (v > 0) {
    v >>= 1;
    r++;
  }
  return r;
}

typedef ap_uint<8> DTYPE;

constexpr unsigned int WINDOW_SIZE = 1 << WINDOW_LOG;
constexpr unsigned int DICT_CONTENT_CAPACITY = 1U << DICT_CAPACITY_LOG;
constexpr unsigned int ZSTD_BLOCK_LOG = BLOCK_LOG;
typedef ap_uint<OUTPUT_AXI_BITS> OutputAxiWord;
typedef ap_uint<SEQ_OUTPUT_AXI_BITS> SeqOutputAxiWord;

#define SRC_READ_BURST_BEATS 16
#define LIT_HEADER_BURST_BEATS ZSTD_CFG_LIT_HEADER_BURST_BEATS
#define LIT_ENC_BURST_BEATS ZSTD_CFG_LIT_ENC_BURST_BEATS
#define RAW_LITERAL_BURST_BEATS ZSTD_CFG_RAW_LITERAL_BURST_BEATS
#define SEQ_HEADER_BURST_BEATS ZSTD_CFG_SEQ_HEADER_BURST_BEATS
#define SEQ_PAYLOAD_BURST_BEATS ZSTD_CFG_SEQ_PAYLOAD_BURST_BEATS

constexpr bool burst_beats_valid(unsigned int beats) {
  return beats >= 1 && beats <= 256 && (beats & (beats - 1)) == 0;
}
static_assert(burst_beats_valid(LIT_HEADER_BURST_BEATS),
              "LIT_HEADER_BURST_BEATS requires 1..256 beats (power of two)");
static_assert(burst_beats_valid(LIT_ENC_BURST_BEATS),
              "LIT_ENC_BURST_BEATS requires 1..256 beats (power of two)");
static_assert(burst_beats_valid(RAW_LITERAL_BURST_BEATS),
              "RAW_LITERAL_BURST_BEATS requires 1..256 beats (power of two)");
static_assert(burst_beats_valid(SEQ_HEADER_BURST_BEATS),
              "SEQ_HEADER_BURST_BEATS requires 1..256 beats (power of two)");
static_assert(burst_beats_valid(SEQ_PAYLOAD_BURST_BEATS),
              "SEQ_PAYLOAD_BURST_BEATS requires 1..256 beats (power of two)");
static_assert(OUTPUT_WORDS_PER_BLOCK % RAW_LITERAL_BURST_BEATS == 0,
              "raw block must fit whole bursts");
static_assert((SEQ_HEADER_STRIDE_BYTES / OUTPUT_AXI_BYTES) %
                      SEQ_HEADER_BURST_BEATS ==
                  0,
              "sequence header stride must fit whole bursts");
static_assert(SEQ_OUTPUT_WORDS_PER_BLOCK % SEQ_PAYLOAD_BURST_BEATS == 0,
              "sequence payload must fit whole bursts");

constexpr unsigned int BIT_BUFFER_BITS = OUTPUT_AXI_BITS * 2;
constexpr unsigned int BIT_BUFFER_LEN_WIDTH = clog2(BIT_BUFFER_BITS + 1);
typedef ap_uint<BIT_BUFFER_BITS> BitBufferWord;
typedef ap_uint<BIT_BUFFER_LEN_WIDTH> BitBufferLen;
typedef ap_uint<WINDOW_LOG + 1> off_type;
typedef ap_uint<WINDOW_LOG + 1> lit_type;
typedef ap_uint<WINDOW_LOG + 1> ml_type;

typedef enum {
  set_basic,
  set_rle,
  set_compressed,
  set_repeat
} SymbolEncodingType_e;
typedef enum { bt_raw, bt_rle, bt_compressed, bt_reserved } blockType_e;

constexpr unsigned int POSITION_BITS = MAX_FILE_LOG;
constexpr unsigned int URAM_WORD_BITS = 72;
constexpr unsigned int TAG_BITS = 32;
constexpr unsigned int EPOCH_BITS = URAM_WORD_BITS - TAG_BITS - POSITION_BITS;
#ifdef ZSTD_CFG_EPOCH_MAX
constexpr unsigned int EPOCH_MAX = ZSTD_CFG_EPOCH_MAX;
#else
constexpr unsigned int EPOCH_MAX = (1u << EPOCH_BITS) - 1;
#endif

constexpr unsigned int MAX_SEQ_NUM =
    (ZSTD_BLOCK_SIZE + MIN_MATCH_BYTE - 1) / MIN_MATCH_BYTE;
constexpr unsigned int MAX_SEQ_NUM_LOG = clog2(MAX_SEQ_NUM);
constexpr unsigned int SEQ_COUNT_WIDTH = MAX_SEQ_NUM_LOG + 1;
constexpr unsigned int MAX_LITERALS_SIZE = ZSTD_BLOCK_SIZE;
constexpr unsigned int LITERAL_COUNT_WIDTH = ZSTD_BLOCK_LOG + 1;

constexpr unsigned int CODE_WIDTH = 6;
constexpr unsigned int TABLELOG_WIDTH = 4;

constexpr unsigned int SEQUENCE_LL_ML_MAX_EXTRA_BITS = 16;
constexpr unsigned int SEQUENCE_OFF_MAX_EXTRA_BITS = WINDOW_LOG;
constexpr unsigned int SEQUENCE_MAX_EXTRA_BITS =
    SEQUENCE_OFF_MAX_EXTRA_BITS > SEQUENCE_LL_ML_MAX_EXTRA_BITS
        ? SEQUENCE_OFF_MAX_EXTRA_BITS
        : SEQUENCE_LL_ML_MAX_EXTRA_BITS;
constexpr unsigned int SEQUENCE_VALUE_WIDTH =
    SEQUENCE_MAX_EXTRA_BITS > FSE_MAX_TABLELOG ? SEQUENCE_MAX_EXTRA_BITS
                                               : FSE_MAX_TABLELOG;
constexpr unsigned int SEQUENCE_LENGTH_WIDTH = clog2(SEQUENCE_VALUE_WIDTH + 1);

constexpr unsigned int SEQ_MAX_BITS_PER_CYCLE =
    LL_MAX_TABLELOG + ML_MAX_TABLELOG + OFF_MAX_TABLELOG +
    (SEQUENCE_LL_ML_MAX_EXTRA_BITS * 2) + SEQUENCE_OFF_MAX_EXTRA_BITS;

static_assert(
    SEQ_MAX_BITS_PER_CYCLE <= SEQ_OUTPUT_AXI_BITS,
    "sequence bits exceed AXI word width");
typedef ap_uint<SEQ_MAX_BITS_PER_CYCLE> SeqLocalBits;
typedef ap_uint<clog2(SEQ_MAX_BITS_PER_CYCLE + 1)> SeqLocalLen;

constexpr unsigned int SEQ_BIT_BUFFER_BITS =
    SEQ_OUTPUT_AXI_BITS - 1 + SEQ_MAX_BITS_PER_CYCLE;
constexpr unsigned int SEQ_BIT_BUFFER_LEN_WIDTH =
    clog2(SEQ_BIT_BUFFER_BITS + 1);
typedef ap_uint<SEQ_BIT_BUFFER_BITS> SeqBitBufferWord;
typedef ap_uint<SEQ_BIT_BUFFER_LEN_WIDTH> SeqBitBufferLen;

constexpr unsigned int HUF_COUNT_WIDTH = 9;
constexpr unsigned int HUF_HEADER_TABLELOG_WIDTH = 4;
constexpr unsigned int HUF_SYMBOL_WIDTH = TABLELOG_WIDTH;

constexpr unsigned int FSE_MAX_TABLE_SIZE = 1 << FSE_MAX_TABLELOG;
constexpr unsigned int LL_MAX_TABLE_SIZE = 1 << LL_MAX_TABLELOG;
constexpr unsigned int ML_MAX_TABLE_SIZE = 1 << ML_MAX_TABLELOG;
constexpr unsigned int OFF_MAX_TABLE_SIZE = 1 << OFF_MAX_TABLELOG;

struct BlockTask {
  ap_uint<32> global_block_id;
  ap_uint<32> file_id;
  ap_uint<32> local_block_id;
  ap_uint<32> file_size;
  ap_uint<32> dict_id;
  ap_uint<32> block_size;
  ap_uint<1> is_last_block;
  ap_uint<8> prod_id;
};

struct SeqPack {
  lit_type lit_length;
  off_type off_base;
  ml_type ml_base;
};

struct CodePack {
  ap_uint<CODE_WIDTH> off_code;
  ap_uint<CODE_WIDTH> lit_code;
  ap_uint<CODE_WIDTH> ml_code;
};
