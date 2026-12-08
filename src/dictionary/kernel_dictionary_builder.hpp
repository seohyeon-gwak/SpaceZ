#pragma once

#include "kernel_dictionary.hpp"

#include <string>

namespace fpga_zstd {

KernelDictionaryImage build_kernel_dictionary(
    const std::string &zstd_dictionary_path);

}
