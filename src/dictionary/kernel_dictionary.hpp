#pragma once

#include "../dictionary_layout.hpp"
#include "../zstd_config.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fpga_zstd {

constexpr std::uint16_t KERNEL_DICTIONARY_FORMAT_VERSION = 1;
constexpr std::size_t KERNEL_DICTIONARY_HEADER_BYTES = 128;

constexpr std::size_t KERNEL_DICTIONARY_LONG_HASH_ENTRIES =
    ZSTD_HASH8_ENABLED ? (std::size_t{1} << HASH_TABLE_LOG) : 0;
constexpr std::size_t KERNEL_DICTIONARY_SHORT_HASH_ENTRIES =
    ZSTD_HASH4_ENABLED ? (std::size_t{1} << CHAIN_LOG) : 0;
constexpr std::size_t KERNEL_DICTIONARY_HASH_ENTRIES =
    KERNEL_DICTIONARY_LONG_HASH_ENTRIES +
    KERNEL_DICTIONARY_SHORT_HASH_ENTRIES;
constexpr std::size_t KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES =
    (std::size_t{1} << DICT_CAPACITY_LOG) + DICT_ENTROPY_TABLE_BYTES;
constexpr std::size_t KERNEL_DICTIONARY_HASH_IMAGE_BYTES =
    KERNEL_DICTIONARY_HASH_ENTRIES * sizeof(std::uint64_t);

struct KernelDictionaryImage {
  std::uint32_t dict_id = 0;
  std::uint32_t dict_size = 0;
  std::array<std::uint32_t, 3> rep{{0, 0, 0}};
  std::uint64_t source_dictionary_size = 0;
  std::uint64_t source_dictionary_hash = 0;

  std::vector<std::uint8_t> content_image;
  std::vector<std::uint64_t> hash_tables;
};

std::uint64_t kernel_dictionary_hash_bytes(
    const std::uint8_t *bytes, std::size_t size,
    std::uint64_t hash = 14695981039346656037ULL);

void validate_kernel_dictionary_image(const KernelDictionaryImage &image);
KernelDictionaryImage load_kernel_dictionary(const std::string &path);
void save_kernel_dictionary(const std::string &path,
                            const KernelDictionaryImage &image);

}
