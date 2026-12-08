#include "kernel_dictionary.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace fpga_zstd {
namespace {

constexpr std::uint8_t kKernelDictionaryMagic[8] = {
    'F', 'P', 'G', 'A', 'K', 'D', 'I', 'C'};

constexpr std::size_t kVersionOffset = 8;
constexpr std::size_t kHeaderSizeOffset = 10;
constexpr std::size_t kDictCapacityLogOffset = 12;
constexpr std::size_t kChainLogOffset = 13;
constexpr std::size_t kHashTableLogOffset = 14;
constexpr std::size_t kDictIdOffset = 16;
constexpr std::size_t kDictSizeOffset = 20;
constexpr std::size_t kRep1Offset = 24;
constexpr std::size_t kRep2Offset = 28;
constexpr std::size_t kRep3Offset = 32;
constexpr std::size_t kSourceSizeOffset = 40;
constexpr std::size_t kContentOffsetOffset = 48;
constexpr std::size_t kContentSizeOffset = 56;
constexpr std::size_t kHashOffsetOffset = 64;
constexpr std::size_t kHashSizeOffset = 72;
constexpr std::size_t kSourceHashOffset = 80;
constexpr std::size_t kPayloadHashOffset = 88;

constexpr std::uint64_t kContentOffset = KERNEL_DICTIONARY_HEADER_BYTES;
constexpr std::uint64_t kHashOffset =
    kContentOffset + KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES;
constexpr std::uint64_t kFileBytes =
    kHashOffset + KERNEL_DICTIONARY_HASH_IMAGE_BYTES;

static_assert((KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES % DICT_AXI_WORD_BYTES) ==
                  0,
              "dictionary content image must be AXI-aligned");
static_assert((KERNEL_DICTIONARY_HASH_IMAGE_BYTES % DICT_AXI_WORD_BYTES) == 0,
              "dictionary hash image must be AXI-aligned");
static_assert(KERNEL_DICTIONARY_HEADER_BYTES >= kPayloadHashOffset + 8,
              "kernel dictionary header is too small");
static_assert(DICT_CAPACITY_LOG <= 32,
              "DICT_CAPACITY_LOG exceeds 32");

void store_u16_le(std::uint8_t *destination, std::uint16_t value) {
  destination[0] = static_cast<std::uint8_t>(value);
  destination[1] = static_cast<std::uint8_t>(value >> 8);
}

void store_u32_le(std::uint8_t *destination, std::uint32_t value) {
  for (unsigned int byte = 0; byte < 4; ++byte)
    destination[byte] = static_cast<std::uint8_t>(value >> (byte * 8));
}

void store_u64_le(std::uint8_t *destination, std::uint64_t value) {
  for (unsigned int byte = 0; byte < 8; ++byte)
    destination[byte] = static_cast<std::uint8_t>(value >> (byte * 8));
}

std::uint16_t load_u16_le(const std::uint8_t *source) {
  return static_cast<std::uint16_t>(source[0]) |
         (static_cast<std::uint16_t>(source[1]) << 8);
}

std::uint32_t load_u32_le(const std::uint8_t *source) {
  std::uint32_t value = 0;
  for (unsigned int byte = 0; byte < 4; ++byte)
    value |= static_cast<std::uint32_t>(source[byte]) << (byte * 8);
  return value;
}

std::uint64_t load_u64_le(const std::uint8_t *source) {
  std::uint64_t value = 0;
  for (unsigned int byte = 0; byte < 8; ++byte)
    value |= static_cast<std::uint64_t>(source[byte]) << (byte * 8);
  return value;
}

std::string mismatch_message(const char *parameter, unsigned int file_value,
                             unsigned int kernel_value) {
  std::ostringstream message;
  message << "kernel dictionary " << parameter << " mismatch: file="
          << file_value << ", kernel=" << kernel_value;
  return message.str();
}

void read_exact(std::ifstream &input, std::uint8_t *destination,
                std::size_t size, const std::string &path) {
  input.read(reinterpret_cast<char *>(destination),
             static_cast<std::streamsize>(size));
  if (!input)
    throw std::runtime_error("failed to read kernel dictionary: " + path);
}

std::vector<std::uint8_t>
serialize_hash_tables(const std::vector<std::uint64_t> &hash_tables) {
  std::vector<std::uint8_t> bytes(hash_tables.size() * sizeof(std::uint64_t));
  for (std::size_t entry = 0; entry < hash_tables.size(); ++entry)
    store_u64_le(bytes.data() + entry * sizeof(std::uint64_t),
                 hash_tables[entry]);
  return bytes;
}

}

std::uint64_t kernel_dictionary_hash_bytes(const std::uint8_t *bytes,
                                           std::size_t size,
                                           std::uint64_t hash) {
  constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
  for (std::size_t index = 0; index < size; ++index) {
    hash ^= bytes[index];
    hash *= kFnvPrime;
  }
  return hash;
}

void validate_kernel_dictionary_image(const KernelDictionaryImage &image) {
  if (image.dict_size == 0 ||
      static_cast<std::uint64_t>(image.dict_size) >
          (std::uint64_t{1} << DICT_CAPACITY_LOG))
    throw std::runtime_error("kernel dictionary content size is out of range");
  if (image.content_image.size() !=
      KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES)
    throw std::runtime_error("kernel dictionary content image size mismatch");
  if (image.hash_tables.size() != KERNEL_DICTIONARY_HASH_ENTRIES)
    throw std::runtime_error("kernel dictionary hash image size mismatch");
  if (image.source_dictionary_size == 0)
    throw std::runtime_error("kernel dictionary source size is zero");
}

void save_kernel_dictionary(const std::string &path,
                            const KernelDictionaryImage &image) {
  validate_kernel_dictionary_image(image);
  const std::vector<std::uint8_t> hash_bytes =
      serialize_hash_tables(image.hash_tables);

  std::array<std::uint8_t, KERNEL_DICTIONARY_HEADER_BYTES> header{};
  std::copy(std::begin(kKernelDictionaryMagic),
            std::end(kKernelDictionaryMagic), header.begin());
  store_u16_le(header.data() + kVersionOffset,
               KERNEL_DICTIONARY_FORMAT_VERSION);
  store_u16_le(header.data() + kHeaderSizeOffset,
               static_cast<std::uint16_t>(KERNEL_DICTIONARY_HEADER_BYTES));
  header[kDictCapacityLogOffset] = DICT_CAPACITY_LOG;
  header[kChainLogOffset] = CHAIN_LOG;
  header[kHashTableLogOffset] = HASH_TABLE_LOG;
  store_u32_le(header.data() + kDictIdOffset, image.dict_id);
  store_u32_le(header.data() + kDictSizeOffset, image.dict_size);
  store_u32_le(header.data() + kRep1Offset, image.rep[0]);
  store_u32_le(header.data() + kRep2Offset, image.rep[1]);
  store_u32_le(header.data() + kRep3Offset, image.rep[2]);
  store_u64_le(header.data() + kSourceSizeOffset,
               image.source_dictionary_size);
  store_u64_le(header.data() + kContentOffsetOffset, kContentOffset);
  store_u64_le(header.data() + kContentSizeOffset,
               KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES);
  store_u64_le(header.data() + kHashOffsetOffset, kHashOffset);
  store_u64_le(header.data() + kHashSizeOffset,
               KERNEL_DICTIONARY_HASH_IMAGE_BYTES);
  store_u64_le(header.data() + kSourceHashOffset,
               image.source_dictionary_hash);

  std::uint64_t file_hash =
      kernel_dictionary_hash_bytes(header.data(), header.size());
  file_hash = kernel_dictionary_hash_bytes(
      image.content_image.data(), image.content_image.size(), file_hash);
  file_hash = kernel_dictionary_hash_bytes(hash_bytes.data(), hash_bytes.size(),
                                           file_hash);
  store_u64_le(header.data() + kPayloadHashOffset, file_hash);

  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output)
    throw std::runtime_error("failed to create kernel dictionary: " + path);
  output.write(reinterpret_cast<const char *>(header.data()), header.size());
  output.write(reinterpret_cast<const char *>(image.content_image.data()),
               static_cast<std::streamsize>(image.content_image.size()));
  output.write(reinterpret_cast<const char *>(hash_bytes.data()),
               static_cast<std::streamsize>(hash_bytes.size()));
  if (!output)
    throw std::runtime_error("failed to write kernel dictionary: " + path);
}

KernelDictionaryImage load_kernel_dictionary(const std::string &path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input)
    throw std::runtime_error("failed to open kernel dictionary: " + path);
  const std::streamoff end = input.tellg();
  if (end < 0 || static_cast<std::uint64_t>(end) <
                     KERNEL_DICTIONARY_HEADER_BYTES)
    throw std::runtime_error("kernel dictionary file is truncated: " + path);
  const std::uint64_t file_size = static_cast<std::uint64_t>(end);
  input.seekg(0);

  std::array<std::uint8_t, KERNEL_DICTIONARY_HEADER_BYTES> header{};
  read_exact(input, header.data(), header.size(), path);
  if (!std::equal(std::begin(kKernelDictionaryMagic),
                  std::end(kKernelDictionaryMagic), header.begin()))
    throw std::runtime_error("invalid kernel dictionary magic: " + path);

  const std::uint16_t format_version =
      load_u16_le(header.data() + kVersionOffset);
  if (format_version != KERNEL_DICTIONARY_FORMAT_VERSION)
    throw std::runtime_error(mismatch_message(
        "format version", format_version, KERNEL_DICTIONARY_FORMAT_VERSION));
  if (load_u16_le(header.data() + kHeaderSizeOffset) !=
      KERNEL_DICTIONARY_HEADER_BYTES)
    throw std::runtime_error("kernel dictionary header size mismatch");
  if (header[kDictCapacityLogOffset] != DICT_CAPACITY_LOG)
    throw std::runtime_error(mismatch_message(
        "DICT_CAPACITY_LOG", header[kDictCapacityLogOffset],
        DICT_CAPACITY_LOG));
  if (header[kChainLogOffset] != CHAIN_LOG)
    throw std::runtime_error(mismatch_message(
        "CHAIN_LOG", header[kChainLogOffset], CHAIN_LOG));
  if (header[kHashTableLogOffset] != HASH_TABLE_LOG)
    throw std::runtime_error(mismatch_message(
        "HASH_TABLE_LOG", header[kHashTableLogOffset], HASH_TABLE_LOG));

  if (file_size != kFileBytes)
    throw std::runtime_error("kernel dictionary file size mismatch: " + path);

  if (load_u64_le(header.data() + kContentOffsetOffset) != kContentOffset ||
      load_u64_le(header.data() + kContentSizeOffset) !=
          KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES ||
      load_u64_le(header.data() + kHashOffsetOffset) != kHashOffset ||
      load_u64_le(header.data() + kHashSizeOffset) !=
          KERNEL_DICTIONARY_HASH_IMAGE_BYTES)
    throw std::runtime_error("kernel dictionary section layout mismatch");

  KernelDictionaryImage image;
  image.dict_id = load_u32_le(header.data() + kDictIdOffset);
  image.dict_size = load_u32_le(header.data() + kDictSizeOffset);
  image.rep[0] = load_u32_le(header.data() + kRep1Offset);
  image.rep[1] = load_u32_le(header.data() + kRep2Offset);
  image.rep[2] = load_u32_le(header.data() + kRep3Offset);
  image.source_dictionary_size =
      load_u64_le(header.data() + kSourceSizeOffset);
  image.source_dictionary_hash =
      load_u64_le(header.data() + kSourceHashOffset);

  image.content_image.resize(KERNEL_DICTIONARY_CONTENT_IMAGE_BYTES);
  read_exact(input, image.content_image.data(), image.content_image.size(),
             path);
  std::vector<std::uint8_t> hash_bytes(KERNEL_DICTIONARY_HASH_IMAGE_BYTES);
  read_exact(input, hash_bytes.data(), hash_bytes.size(), path);

  const std::uint64_t stored_file_hash =
      load_u64_le(header.data() + kPayloadHashOffset);
  std::fill(header.begin() + kPayloadHashOffset,
            header.begin() + kPayloadHashOffset + 8, 0);
  std::uint64_t file_hash =
      kernel_dictionary_hash_bytes(header.data(), header.size());
  file_hash = kernel_dictionary_hash_bytes(
      image.content_image.data(), image.content_image.size(), file_hash);
  file_hash = kernel_dictionary_hash_bytes(hash_bytes.data(), hash_bytes.size(),
                                           file_hash);
  if (file_hash != stored_file_hash)
    throw std::runtime_error("kernel dictionary file checksum mismatch");

  image.hash_tables.resize(KERNEL_DICTIONARY_HASH_ENTRIES);
  for (std::size_t entry = 0; entry < image.hash_tables.size(); ++entry)
    image.hash_tables[entry] =
        load_u64_le(hash_bytes.data() + entry * sizeof(std::uint64_t));

  validate_kernel_dictionary_image(image);
  return image;
}

}
