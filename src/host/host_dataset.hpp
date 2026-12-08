#pragma once

#include "../dictionary_layout.hpp"
#include "../io_layout.hpp"
#if ZSTD_ENABLE_DICTIONARY
#include "../dictionary/kernel_dictionary.hpp"
#endif
#include "xcl2.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <vector>

typedef char DTYPE;

#if ZSTD_ENABLE_DICTIONARY
static_assert(DICT_LAYOUT_ALIGNMENT == DICT_DSIZE,
              "host dictionary word width mismatch");
static_assert((fpga_zstd::KERNEL_DICTIONARY_HASH_IMAGE_BYTES %
               DICT_HASH_TABLE_AXI_BYTES) == 0,
              "Dictionary hash prefix must be 512-bit aligned");
#endif
static_assert((ZSTD_BLOCK_SIZE % DICT_HASH_TABLE_AXI_BYTES) == 0,
              "source blocks require 64-byte alignment");

struct InputFile {
  std::string path;
  uint64_t size;
};

static void collect_regular_files_recursive(const std::string &root,
                                            const std::string &relative_dir,
                                            std::vector<InputFile> &paths) {
  const std::string directory_path =
      root + (relative_dir.empty() ? "" : relative_dir + "/");

  DIR *directory = opendir(directory_path.c_str());
  if (directory == nullptr) {
    throw std::runtime_error(
        "Failed to open corpus directory: " + directory_path + " (" +
        std::strerror(errno) + ")");
  }

  std::unique_ptr<DIR, int (*)(DIR *)> handle(directory, closedir);
  while (true) {
    errno = 0;
    dirent *entry = readdir(directory);
    if (entry == nullptr) {
      const int read_error = errno;
      if (read_error != 0) {
        throw std::runtime_error(
            "Failed while reading corpus directory: " + directory_path + " (" +
            std::strerror(read_error) + ")");
      }
      break;
    }

    const std::string name = entry->d_name;
    if (name == "." || name == "..")
      continue;

    const std::string relative_path =
        relative_dir.empty() ? name : relative_dir + "/" + name;
    std::string full_path = root + relative_path;

    struct stat file_status;
    if (stat(full_path.c_str(), &file_status) != 0) {
      const int error_number = errno;
      throw std::runtime_error("Failed to inspect corpus entry: " + full_path +
                               " (" + std::strerror(error_number) + ")");
    }

    if (S_ISDIR(file_status.st_mode)) {
      collect_regular_files_recursive(root, relative_path, paths);
    } else if (S_ISREG(file_status.st_mode)) {
      paths.push_back({std::move(full_path), static_cast<uint64_t>(file_status.st_size)});
    }
  }
}

static std::vector<InputFile> resolve_input_files(const std::string &root) {
  std::vector<InputFile> paths;
  collect_regular_files_recursive(root, "", paths);

  std::sort(paths.begin(), paths.end(), [](const InputFile &a, const InputFile &b) {
    return a.path < b.path;
  });
  if (paths.empty())
    throw std::runtime_error("No regular files found in corpus directory: " +
                             root);
  return paths;
}

struct FileLayout {
  std::string in_path;
  uint32_t real_size;
  uint32_t block_num;
  uint32_t set_id;
  uint32_t first_block;
  size_t input_offset;
};

#if ZSTD_ENABLE_DICTIONARY
static void read_dictionary(const std::string &path, uint64_t limit,
                            std::vector<uint8_t> &buffer) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input)
    throw std::runtime_error("Cannot open or seek input: " + path);
  const std::streamoff size = input.tellg();
  if (size < 0)
    throw std::runtime_error("Cannot determine input size: " + path);
  if (static_cast<uint64_t>(size) > limit ||
      static_cast<uint64_t>(size) > buffer.max_size() ||
      size > std::numeric_limits<std::streamsize>::max())
    throw std::runtime_error("Input exceeds the configured size limit: " + path);
  buffer.resize(static_cast<size_t>(size));
  if (size && !input.seekg(0).read(reinterpret_cast<char *>(buffer.data()), size))
    throw std::runtime_error("Failed to read the full input: " + path);
}
#endif

struct JobSpec {
  std::string name, input_directory, dictionary_path, image_path;
};

static JobSpec input_job(int argc) {
  const char *input = std::getenv("ZSTD_INPUT_DIR");
  if (argc != 2 || !input || !input[0])
    throw std::runtime_error("Set ZSTD_INPUT_DIR and pass the xclbin path");
  JobSpec job;
  job.input_directory = input;
  if (job.input_directory.back() != '/')
    job.input_directory += '/';
#if ZSTD_ENABLE_DICTIONARY
  const char *dictionary = std::getenv("ZSTD_DICT_PATH");
  if (!dictionary || !dictionary[0])
    throw std::runtime_error("Set ZSTD_DICT_PATH to the source dictionary");
  job.dictionary_path = dictionary;
  const char *image = std::getenv("ZSTD_KDICT_PATH");
  job.image_path = image && image[0] ? image : job.dictionary_path + ".kdict";
#endif
  return job;
}

struct SetBuffers {
  AssemblyPlan *assembly;
  uint8_t *literal_header;
  uint8_t *literal_stream[4];
  uint8_t *raw_literal;
  uint8_t *sequence_header;
  uint8_t *sequence_bitstream;
};

template<typename T>
using HostBuffer = std::vector<T, aligned_allocator<T>>;

struct Dataset {
  JobSpec spec;
  std::vector<uint8_t> dictionary_bytes;
  uint32_t dictionary_size = 0, dictionary_id = 0;
#if ZSTD_ENABLE_DICTIONARY
  uint32_t dictionary_rep1 = 1, dictionary_rep2 = 4, dictionary_rep3 = 8;
  HostBuffer<DTYPE> dictionary_content_buffer;
#endif
  HostBuffer<DTYPE> packed_input_buffer;
  HostBuffer<uint32_t> src_sizes;
  std::vector<FileLayout> file_layouts;
  uint32_t total_block_num = 0;
  uint64_t total_src_size = 0, total_compressed_size = 0;
  uint32_t block_count[LZ_TOTAL_ENGINES] = {};
  uint32_t set_block_num[LZ_NSETS] = {};
  uint32_t set_base_block[LZ_NSETS] = {};
  HostBuffer<AssemblyPlan> assembly_all;
  HostBuffer<uint8_t> literal_header_all, literal_stream_all[4], raw_literal_all;
  HostBuffer<uint8_t> sequence_header_all, sequence_bitstream_all;
  std::vector<SetBuffers> set_buffers;
  cl::Kernel compression_kernel;
  std::vector<cl::Memory> input_objects, output_objects;

  explicit Dataset(const JobSpec &job_spec) : spec(job_spec) {}
  int prepare(std::vector<InputFile> files);
  void bind(const cl::Context &cl_context, const cl::Program &program);
};

inline int Dataset::prepare(std::vector<InputFile> files) {
#if ZSTD_ENABLE_DICTIONARY
  dictionary_content_buffer.assign(fpga_zstd::KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES, 0);
  std::vector<uint64_t> dictionary_hashes;
  try {
    fpga_zstd::KernelDictionaryImage dictionary =
        fpga_zstd::load_kernel_dictionary(spec.image_path);
    read_dictionary(spec.dictionary_path, dictionary.source_dictionary_size,
                    dictionary_bytes);
    if (dictionary_bytes.size() != dictionary.source_dictionary_size ||
        fpga_zstd::kernel_dictionary_hash_bytes(dictionary_bytes.data(), dictionary_bytes.size()) !=
            dictionary.source_dictionary_hash)
      throw std::runtime_error("Source dictionary does not match " + spec.image_path);
    std::memcpy(dictionary_content_buffer.data(),
                dictionary.content_image.data(),
                dictionary.content_image.size());
    dictionary_hashes = std::move(dictionary.hash_tables);

    dictionary_size = dictionary.dict_size;
    dictionary_id = dictionary.dict_id;
    dictionary_rep1 = dictionary.rep[0];
    dictionary_rep2 = dictionary.rep[1];
    dictionary_rep3 = dictionary.rep[2];
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Kernel dictionary load failed: %s\n", error.what());
    return EXIT_FAILURE;
  }
#endif

  const uint64_t position_capacity = uint64_t{1} << MAX_FILE_LOG;
  const uint64_t max_input_bytes = position_capacity - dictionary_size;
  size_t packed_size = 0;
#if ZSTD_ENABLE_DICTIONARY
  packed_size = fpga_zstd::KERNEL_DICTIONARY_HASH_IMAGE_BYTES;
#endif
  file_layouts.reserve(files.size());
  src_sizes.reserve(files.size());
  for (auto &file : files) {
    if (!file.size)
      continue;
    if (file.size > max_input_bytes || file.size > UINT32_MAX - total_src_size ||
        file.size > std::numeric_limits<std::streamsize>::max())
      throw std::runtime_error("Input exceeds the configured size limit: " + file.path);
    const uint32_t real_size = static_cast<uint32_t>(file.size);
    const uint32_t file_block_num = 1 + (real_size - 1) / ZSTD_BLOCK_SIZE;
    const uint64_t packed_bytes =
        (file.size + DICT_HASH_TABLE_AXI_BYTES - 1) /
        DICT_HASH_TABLE_AXI_BYTES * DICT_HASH_TABLE_AXI_BYTES;
    if (packed_bytes > packed_input_buffer.max_size() - packed_size)
      throw std::runtime_error("Packed input is too large: " + file.path);
    const uint32_t engine = src_sizes.size() % LZ_TOTAL_ENGINES;
    const uint32_t set_id = engine / LZ_SET_SIZES[0];
    file_layouts.push_back({std::move(file.path), real_size, file_block_num,
                            set_id, set_block_num[set_id], packed_size});
    packed_size += packed_bytes;
    set_block_num[set_id] += file_block_num;
    block_count[engine] += file_block_num;
    src_sizes.push_back(real_size);
    total_block_num += file_block_num;
    total_src_size += real_size;
  }

  if (file_layouts.empty())
    return EXIT_FAILURE;

  packed_input_buffer.resize(packed_size, 0);
#if ZSTD_ENABLE_DICTIONARY
  std::memcpy(packed_input_buffer.data(), dictionary_hashes.data(),
              fpga_zstd::KERNEL_DICTIONARY_HASH_IMAGE_BYTES);
#endif
  for (const auto &file : file_layouts) {
    std::ifstream input(file.in_path, std::ios::binary);
    if (!input.read(packed_input_buffer.data() + file.input_offset, file.real_size) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
      throw std::runtime_error("Input size changed or read failed: " + file.in_path);
  }

  for (unsigned int s = 1; s < (unsigned int)LZ_NSETS; ++s)
    set_base_block[s] = set_base_block[s - 1] + set_block_num[s - 1];
  const size_t all_blocks = total_block_num;

  assembly_all.assign(all_blocks, AssemblyPlan{});
  literal_header_all.assign(LIT_TABLE_OUTPUT_STRIDE * all_blocks, 0);
  for (int k = 0; k < 4; ++k)
    literal_stream_all[k].assign(
        (k == 0 ? LIT_ENC1_OUTPUT_STRIDE : LIT_ENCODED_STRIDE_BYTES) *
            all_blocks,
        0);
  raw_literal_all.assign(RAW_LITERAL_OUTPUT_STRIDE * all_blocks, 0);
  sequence_header_all.assign(SEQ_TABLE_OUTPUT_STRIDE * all_blocks, 0);
  sequence_bitstream_all.assign(SEQ_PAYLOAD_STRIDE_BYTES * all_blocks, 0);

  set_buffers.resize(LZ_NSETS);
  for (unsigned int s = 0; s < (unsigned int)LZ_NSETS; ++s) {
    const size_t b = set_base_block[s];
    SetBuffers &sb = set_buffers[s];
    sb.assembly = assembly_all.data() + b;
    sb.literal_header = literal_header_all.data() + b * LIT_TABLE_OUTPUT_STRIDE;
    for (int k = 0; k < 4; ++k)
      sb.literal_stream[k] =
          literal_stream_all[k].data() +
          b * (k == 0 ? LIT_ENC1_OUTPUT_STRIDE : LIT_ENCODED_STRIDE_BYTES);
    sb.raw_literal = raw_literal_all.data() + b * RAW_LITERAL_OUTPUT_STRIDE;
    sb.sequence_header =
        sequence_header_all.data() + b * SEQ_TABLE_OUTPUT_STRIDE;
    sb.sequence_bitstream =
        sequence_bitstream_all.data() + b * SEQ_PAYLOAD_STRIDE_BYTES;
  }

  return EXIT_SUCCESS;
}
