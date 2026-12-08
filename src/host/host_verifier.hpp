#pragma once

#include <cstddef>
#include <zstd.h>
#include <cstring>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

class HostVerifier {
  std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context_{
      ZSTD_createDCtx(), ZSTD_freeDCtx};
  std::unique_ptr<ZSTD_DDict, decltype(&ZSTD_freeDDict)> dictionary_{
      nullptr, ZSTD_freeDDict};
  std::vector<char> restored_;

public:
  explicit HostVerifier(const std::vector<uint8_t> &bytes) {
    if (!context_) throw std::runtime_error("Cannot allocate Zstd context");
    if (!bytes.empty()) {
      dictionary_.reset(ZSTD_createDDict(bytes.data(), bytes.size()));
      if (!dictionary_) throw std::runtime_error("Cannot prepare Zstd dictionary");
    }
  }

  bool verify(const void *compressed, size_t compressed_size,
              const void *original, size_t original_size, std::string &error) {
    error.clear();
    restored_.resize(original_size);
    const size_t size = ZSTD_decompress_usingDDict(
        context_.get(), restored_.data(), restored_.size(), compressed,
        compressed_size, dictionary_.get());
    if (ZSTD_isError(size)) {
      error = ZSTD_getErrorName(size);
      return false;
    }
    if (size != original_size ||
        (size && std::memcmp(restored_.data(), original, size) != 0)) {
      error = "Decompressed bytes differ from input";
      return false;
    }
    return true;
  }
};
