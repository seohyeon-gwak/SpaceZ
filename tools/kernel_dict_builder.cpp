#include "dictionary/kernel_dictionary_builder.hpp"

#include <cerrno>
#include <exception>
#include <iostream>
#include <sys/stat.h>

int main(int argc, char **argv) {
  if (argc != 3) {
    std::cerr << "Usage: " << argv[0] << " <dictionary> <output.kdict>\n";
    return 2;
  }

  struct stat source{}, output{};
  if (stat(argv[1], &source) != 0 || !S_ISREG(source.st_mode)) {
    std::cerr << "Expected a dictionary file: " << argv[1] << '\n';
    return 1;
  }
  if (lstat(argv[2], &output) == 0) {
    if (!S_ISREG(output.st_mode) ||
        (source.st_dev == output.st_dev && source.st_ino == output.st_ino)) {
      std::cerr << "Choose a regular output file distinct from the dictionary.\n";
      return 1;
    }
  } else if (errno != ENOENT) {
    std::cerr << "Cannot inspect output file: " << argv[2] << '\n';
    return 1;
  }

  try {
    const auto image = fpga_zstd::build_kernel_dictionary(argv[1]);
    fpga_zstd::save_kernel_dictionary(argv[2], image);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
