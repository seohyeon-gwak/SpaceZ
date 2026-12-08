#pragma once

#include "host_dataset.hpp"
#include "host_verifier.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

static bool valid_assembly_plan(const AssemblyPlan &plan, uint32_t set_blocks,
                                size_t source_size) {
  const auto fits = [](uint32_t offset, uint32_t size, uint32_t stride) {
    return offset <= stride && size <= stride - offset;
  };
  if (plan.dispatch_index >= set_blocks || plan.source_size != source_size ||
      plan.raw_block > 1 || plan.literal_encoded > 1)
    return false;
  if (plan.raw_block)
    return plan.raw_block_header_size <= frame_assembly::RAW_PREFIX;
  if (plan.literal_encoded) {
    if (!fits(plan.table_offset, plan.table_size, LIT_TABLE_OUTPUT_STRIDE) ||
        !fits(plan.encoded_offset, plan.literal_size[0], LIT_ENC1_OUTPUT_STRIDE))
      return false;
    for (unsigned lane = 1; lane < 4; ++lane)
      if (plan.literal_size[lane] > LIT_ENCODED_STRIDE_BYTES)
        return false;
  } else if (!fits(plan.raw_literal_offset, plan.raw_literal_size,
                   RAW_LITERAL_OUTPUT_STRIDE)) {
    return false;
  }
  return fits(plan.sequence_table_offset, plan.sequence_table_size,
              SEQ_TABLE_OUTPUT_STRIDE) &&
         plan.sequence_size <= SEQ_PAYLOAD_STRIDE_BYTES;
}

template <typename OnBlock>
static void assemble_frame(const Dataset &job, const FileLayout &fl,
                           std::vector<char> &compressed_buffer, OnBlock on_block) {
  compressed_buffer.clear();
  compressed_buffer.reserve(fl.real_size);

  const SetBuffers &sb = job.set_buffers[fl.set_id];

  const auto append = [&](const void *data, size_t size) {
    if (size) {
      const char *bytes = static_cast<const char *>(data);
      compressed_buffer.insert(compressed_buffer.end(), bytes, bytes + size);
    }
  };
  for (size_t lb = 0; lb < fl.block_num; ++lb) {
    const size_t g = fl.first_block + lb;
    const AssemblyPlan &plan = sb.assembly[g];
    const size_t block_size = std::min<size_t>(
        ZSTD_BLOCK_SIZE, fl.real_size - lb * ZSTD_BLOCK_SIZE);
    if (!valid_assembly_plan(plan, job.set_block_num[fl.set_id], block_size))
      throw std::runtime_error("Invalid FPGA assembly plan for " + fl.in_path +
                               " at block " + std::to_string(lb));
    on_block(plan, sb.raw_literal + g * RAW_LITERAL_OUTPUT_STRIDE);
    const size_t slot = plan.dispatch_index;
    if (plan.raw_block) {
      append(sb.raw_literal + g * RAW_LITERAL_OUTPUT_STRIDE,
             plan.raw_block_header_size);
      append(job.packed_input_buffer.data() + fl.input_offset +
                 lb * ZSTD_BLOCK_SIZE,
             plan.source_size);
      continue;
    }
    if (plan.literal_encoded) {
      append(sb.literal_header + slot * LIT_TABLE_OUTPUT_STRIDE +
                 plan.table_offset,
             plan.table_size);
      append(sb.literal_stream[0] + slot * LIT_ENC1_OUTPUT_STRIDE +
                 plan.encoded_offset,
             plan.literal_size[0]);
      for (unsigned lane = 1; lane < 4; ++lane)
        append(sb.literal_stream[lane] + slot * LIT_ENCODED_STRIDE_BYTES,
               plan.literal_size[lane]);
    } else {
      append(sb.raw_literal + g * RAW_LITERAL_OUTPUT_STRIDE +
                 plan.raw_literal_offset,
             plan.raw_literal_size);
    }
    append(sb.sequence_header + slot * SEQ_TABLE_OUTPUT_STRIDE +
               plan.sequence_table_offset,
           plan.sequence_table_size);
    append(sb.sequence_bitstream + slot * SEQ_PAYLOAD_STRIDE_BYTES,
           plan.sequence_size);
  }

  if (compressed_buffer.empty())
    throw std::runtime_error("Empty compressed output: " + fl.in_path);
}

static bool verify_frame(Dataset &job, const FileLayout &fl, HostVerifier &verifier,
                         const std::vector<char> &frame) {
  job.total_compressed_size += frame.size();
  std::string error;
  if (verifier.verify(frame.data(), frame.size(),
                      job.packed_input_buffer.data() + fl.input_offset,
                      fl.real_size, error))
    return true;
  std::fprintf(stderr, "%s : verification failed: %s\n", fl.in_path.c_str(), error.c_str());
  return false;
}
