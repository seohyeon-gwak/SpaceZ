#pragma once

#include "host_dataset.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

static void program_device(const std::string &xclbin_file_path, cl::Context &cl_context,
                           cl::CommandQueue &command_queue, cl::Program &program,
                           bool verbose) {
  cl_int error_code;
  auto available_devices = xcl::get_xil_devices();
  auto xclbin_binary = xcl::read_binary_file(xclbin_file_path);
  cl::Program::Binaries program_binaries{
      {xclbin_binary.data(), xclbin_binary.size()}};

  const char *device_filter_env = std::getenv("ZSTD_DEVICE_NAME");
  const std::string device_filter = device_filter_env ? device_filter_env : "";
  for (size_t device_index = 0; device_index < available_devices.size();
       ++device_index) {
    auto device = available_devices[device_index];
    const std::string device_name = device.getInfo<CL_DEVICE_NAME>();
    if (!device_filter.empty() &&
        device_name.find(device_filter) == std::string::npos) {
      if (verbose)
        std::cout << "Skipping device[" << device_index << "]: " << device_name
                  << " (ZSTD_DEVICE_NAME=" << device_filter << ")" << std::endl;
      continue;
    }

    if (verbose)
      std::cout << "Stage: initializing device[" << device_index
                << "]: " << device_name << std::endl;
    else
      std::cout << "Device      " << device_name << std::endl;
    OCL_CHECK(error_code, cl_context = cl::Context(device, nullptr, nullptr,
                                                   nullptr, &error_code));
    OCL_CHECK(error_code,
              command_queue = cl::CommandQueue(
                  cl_context, device, CL_QUEUE_PROFILING_ENABLE, &error_code));

    cl_int program_error = CL_SUCCESS;
    program = cl::Program(cl_context, {device}, program_binaries, nullptr, &program_error);
    if (program_error != CL_SUCCESS) {
      std::cout << "Program failed on device[" << device_index << "]"
                << std::endl;
      continue;
    }

    if (verbose)
      std::cout << "Program success on device[" << device_index << "]"
                << std::endl;
    return;
  }
  throw std::runtime_error("No device could be programmed (ZSTD_DEVICE_NAME=" + device_filter + ")");
}

inline void Dataset::bind(const cl::Context &cl_context, const cl::Program &program) {
  cl_int error_code;
  OCL_CHECK(error_code, compression_kernel = cl::Kernel(program, "zstd_comp", &error_code));
  const size_t all_blocks = total_block_num;
  const uint32_t num_files = static_cast<uint32_t>(src_sizes.size());
  const uint32_t files_per_engine =
      num_files / static_cast<uint32_t>(LZ_TOTAL_ENGINES);
  const uint32_t extra_file_engines =
      num_files % static_cast<uint32_t>(LZ_TOTAL_ENGINES);
  const uint64_t file_distribution =
      static_cast<uint64_t>(files_per_engine) |
      (static_cast<uint64_t>(extra_file_engines) << 32);
  const uint32_t total_src_size_u32 = static_cast<uint32_t>(total_src_size);
  const size_t packed_input_bytes = packed_input_buffer.size();

  OCL_CHECK(error_code,
            cl::Buffer input_buffer_cl(
                cl_context, CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
                packed_input_bytes, packed_input_buffer.data(), &error_code));

  OCL_CHECK(error_code,
            cl::Buffer src_sizes_buffer_cl(
                cl_context, CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
                sizeof(uint32_t) * num_files, src_sizes.data(), &error_code));

#if ZSTD_ENABLE_DICTIONARY
  OCL_CHECK(error_code, cl::Buffer dictionary_buffer_cl(
                            cl_context, CL_MEM_USE_HOST_PTR | CL_MEM_READ_ONLY,
                            dictionary_content_buffer.size() * sizeof(DTYPE),
                            dictionary_content_buffer.data(), &error_code));
#endif

  const auto wr = CL_MEM_USE_HOST_PTR | CL_MEM_WRITE_ONLY;
  cl::Buffer literal_header_cl, raw_literal_cl, sequence_header_cl,
      sequence_bitstream_cl, assembly_cl;
  cl::Buffer literal_stream_cl[4];

  OCL_CHECK(error_code,
            literal_header_cl =
                cl::Buffer(cl_context, wr, LIT_TABLE_OUTPUT_STRIDE * all_blocks,
                           literal_header_all.data(), &error_code));
  for (int k = 0; k < 4; ++k) {
    OCL_CHECK(error_code,
              literal_stream_cl[k] = cl::Buffer(
                  cl_context, wr,
                  (k == 0 ? LIT_ENC1_OUTPUT_STRIDE : LIT_ENCODED_STRIDE_BYTES) *
                      all_blocks,
                  literal_stream_all[k].data(), &error_code));
  }
  OCL_CHECK(error_code,
            raw_literal_cl = cl::Buffer(cl_context, wr,
                                        RAW_LITERAL_OUTPUT_STRIDE * all_blocks,
                                        raw_literal_all.data(), &error_code));
  OCL_CHECK(error_code,
            sequence_header_cl =
                cl::Buffer(cl_context, wr, SEQ_TABLE_OUTPUT_STRIDE * all_blocks,
                           sequence_header_all.data(), &error_code));
  OCL_CHECK(error_code,
            sequence_bitstream_cl =
                cl::Buffer(cl_context, wr, SEQ_PAYLOAD_STRIDE_BYTES * all_blocks,
                           sequence_bitstream_all.data(), &error_code));
  OCL_CHECK(error_code, assembly_cl = cl::Buffer(
                            cl_context, wr, sizeof(AssemblyPlan) * all_blocks,
                            assembly_all.data(), &error_code));

  unsigned int kernel_arg = 0;
  const auto set_arg = [&](auto &&value) {
    OCL_CHECK(error_code,
              error_code = compression_kernel.setArg(kernel_arg, value));
    ++kernel_arg;
  };

#if ZSTD_ENABLE_DICTIONARY
  set_arg(dictionary_buffer_cl);
#endif
  for (unsigned int s = 0; s < (unsigned int)LZ_NSETS; ++s)
    set_arg(input_buffer_cl);
#if ZSTD_ENABLE_DICTIONARY
  set_arg(dictionary_size);
  set_arg(dictionary_rep1);
  set_arg(dictionary_rep2);
  set_arg(dictionary_rep3);
#endif
  set_arg(src_sizes_buffer_cl);
  set_arg(num_files);
  set_arg(dictionary_id);
  set_arg(file_distribution);
  for (unsigned int s = 0; s < (unsigned int)LZ_NSETS; ++s)
    set_arg(set_block_num[s]);
  set_arg(total_src_size_u32);
  for (unsigned int g = 0; g < (unsigned int)LZ_TOTAL_ENGINES; ++g)
    set_arg(block_count[g]);
#if LZ_NSETS > 1
  for (unsigned int s = 0; s < (unsigned int)LZ_NSETS; ++s)
    set_arg(set_base_block[s]);
#endif
  set_arg(literal_header_cl);
  for (int k = 0; k < 4; ++k)
    set_arg(literal_stream_cl[k]);
  for (unsigned int s = 0; s < (unsigned int)LZ_NSETS; ++s)
    set_arg(raw_literal_cl);
  set_arg(sequence_header_cl);
  set_arg(sequence_bitstream_cl);
  set_arg(assembly_cl);

  input_objects = {input_buffer_cl, src_sizes_buffer_cl};
#if ZSTD_ENABLE_DICTIONARY
  input_objects.push_back(dictionary_buffer_cl);
#endif
  output_objects = {
      literal_header_cl,    literal_stream_cl[0],  literal_stream_cl[1],
      literal_stream_cl[2], literal_stream_cl[3],  raw_literal_cl,
      sequence_header_cl,   sequence_bitstream_cl, assembly_cl};
}
