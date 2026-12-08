#pragma once
#include "frame_assembly.hpp"
#include "zstd_config.hpp"

#define LitHufLog 11

const unsigned int DSIZE = 4;
constexpr unsigned int DICT_DSIZE = 2 * DSIZE;

constexpr unsigned int ZSTD_BLOCK_SIZE = 1U << BLOCK_LOG;
constexpr unsigned int OUTPUT_AXI_BITS = 64;
constexpr unsigned int OUTPUT_AXI_BYTES = OUTPUT_AXI_BITS / 8;
constexpr unsigned int SEQ_OUTPUT_AXI_BITS = 128;
constexpr unsigned int SEQ_OUTPUT_AXI_BYTES = SEQ_OUTPUT_AXI_BITS / 8;

constexpr unsigned int OUTPUT_WORDS_PER_BLOCK =
    ZSTD_BLOCK_SIZE / OUTPUT_AXI_BYTES;
constexpr unsigned int SEQ_PAYLOAD_STRIDE_BYTES = ZSTD_BLOCK_SIZE;
constexpr unsigned int SEQ_OUTPUT_WORDS_PER_BLOCK =
    SEQ_PAYLOAD_STRIDE_BYTES / SEQ_OUTPUT_AXI_BYTES;

constexpr unsigned int LIT_HEADER_STRIDE_BYTES =
    ((512 + frame_assembly::TABLE_FSE_OFFSET +
      ZSTD_CFG_LIT_HEADER_BURST_BEATS * OUTPUT_AXI_BYTES - 1) /
     (ZSTD_CFG_LIT_HEADER_BURST_BEATS * OUTPUT_AXI_BYTES)) *
    (ZSTD_CFG_LIT_HEADER_BURST_BEATS * OUTPUT_AXI_BYTES);
constexpr unsigned int HUF_LANE_MULTI_STREAM_MAX_LITERALS =
    (ZSTD_BLOCK_SIZE + 3) / 4;
constexpr unsigned int HUF_LANE_MAX_LITERALS =
    ZSTD_BLOCK_SIZE < 256 ? ZSTD_BLOCK_SIZE
                          : (HUF_LANE_MULTI_STREAM_MAX_LITERALS > 255
                                 ? HUF_LANE_MULTI_STREAM_MAX_LITERALS
                                 : 255);
constexpr unsigned int HUF_LANE_BITS_PER_LITERAL =
    LitHufLog > 8 ? LitHufLog : 8;
constexpr unsigned int HUF_LANE_MAX_BYTES =
    (HUF_LANE_MAX_LITERALS * HUF_LANE_BITS_PER_LITERAL + 1 + 7) / 8;
constexpr unsigned int LIT_ENCODED_STRIDE_ALIGNMENT_BYTES =
    frame_assembly::literal_lane_alignment(
        HUF_LANE_MAX_BYTES, ZSTD_CFG_LIT_ENC_BURST_BEATS * OUTPUT_AXI_BYTES);
constexpr unsigned int LIT_ENCODED_STRIDE_BYTES =
    ((HUF_LANE_MAX_BYTES + LIT_ENCODED_STRIDE_ALIGNMENT_BYTES - 1) /
     LIT_ENCODED_STRIDE_ALIGNMENT_BYTES) *
    LIT_ENCODED_STRIDE_ALIGNMENT_BYTES;
constexpr unsigned int SEQ_HEADER_STRIDE_BYTES = 256;
constexpr unsigned int LIT_TABLE_OUTPUT_STRIDE =
    LIT_HEADER_STRIDE_BYTES + frame_assembly::TABLE_PREFIX;
constexpr unsigned int LIT_ENC1_OUTPUT_STRIDE =
    LIT_ENCODED_STRIDE_BYTES + frame_assembly::ENCODED_PREFIX;
constexpr unsigned int RAW_LITERAL_OUTPUT_STRIDE =
    ZSTD_BLOCK_SIZE + frame_assembly::RAW_PREFIX;
constexpr unsigned int SEQ_TABLE_OUTPUT_STRIDE =
    SEQ_HEADER_STRIDE_BYTES + frame_assembly::SEQUENCE_PREFIX;
