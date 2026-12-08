#pragma once

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

class HostOutput {
  std::string root_, input_, directory_;
  int dir_fd_ = -1;

  static std::string canonical(const std::string &path) {
    std::unique_ptr<char, decltype(&std::free)> resolved(
        ::realpath(path.c_str(), nullptr), std::free);
    if (!resolved)
      throw std::system_error(errno, std::generic_category(), path);
    return resolved.get();
  }

  void check_directory(const std::string &path) const {
    if (path == input_ || path.compare(0, input_.size() + 1, input_ + "/") == 0 ||
        input_ == "/")
      throw std::runtime_error("ZSTD_OUTPUT_DIR must be outside ZSTD_INPUT_DIR");
  }

  void select_directory(const std::string &relative) {
    if (dir_fd_ >= 0 && directory_ == relative)
      return;
    int fd = ::open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
      throw std::system_error(errno, std::generic_category(), root_);
    try {
      size_t start = 0;
      while (start < relative.size()) {
        const size_t end = relative.find('/', start);
        const std::string part = relative.substr(start, end - start);
        if (part.empty() || part == "." || part == "..")
          throw std::runtime_error("Invalid output path: " + relative);
        check_directory(root_ + "/" + relative.substr(0, end));
        if (::mkdirat(fd, part.c_str(), 0777) && errno != EEXIST)
          throw std::system_error(errno, std::generic_category(), root_ + "/" + relative);
        const int next = ::openat(fd, part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (next < 0)
          throw std::system_error(errno, std::generic_category(), root_ + "/" + relative);
        ::close(fd);
        fd = next;
        start = end + 1;
      }
      directory_ = relative;
    } catch (...) {
      ::close(fd);
      throw;
    }
    if (dir_fd_ >= 0)
      ::close(dir_fd_);
    dir_fd_ = fd;
  }

public:
  HostOutput(const std::string &input_root, const std::string &output_root)
      : input_(canonical(input_root)) {
    if (output_root.empty())
      throw std::runtime_error("Empty output directory");
    root_ = output_root.front() == '/' ? "/" : canonical(".");
    for (size_t start = 0; start < output_root.size();) {
      const size_t end = output_root.find('/', start);
      const std::string part = output_root.substr(start, end - start);
      if (!part.empty()) {
        const std::string path = root_ + "/" + part;
        struct stat info;
        if (::stat(path.c_str(), &info) && errno == ENOENT) {
          check_directory(root_);
          if (::mkdir(path.c_str(), 0777) && errno != EEXIST)
            throw std::system_error(errno, std::generic_category(), path);
        }
        root_ = canonical(path);
      }
      if (end == std::string::npos)
        break;
      start = end + 1;
    }
    check_directory(root_);
    select_directory("");
  }
  HostOutput(const HostOutput &) = delete;
  HostOutput &operator=(const HostOutput &) = delete;
  ~HostOutput() { ::close(dir_fd_); }

  void write(const std::string &relative_path, const char *data, size_t size) {
    const size_t base = relative_path.rfind('/') + 1;
    select_directory(relative_path.substr(0, base));
    const std::string name = relative_path.substr(base) + ".zst";
    const int fd = ::openat(dir_fd_, name.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0)
      throw std::system_error(errno, std::generic_category(), root_ + "/" + relative_path + ".zst");
    int error = 0;
    while (size) {
      const ssize_t n = ::write(fd, data, size);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0) {
        error = n < 0 ? errno : EIO;
        break;
      }
      data += n;
      size -= n;
    }
    if (::close(fd) && !error)
      error = errno;
    if (error) {
      ::unlinkat(dir_fd_, name.c_str(), 0);
      throw std::system_error(error, std::generic_category(), root_ + "/" + relative_path + ".zst");
    }
  }
};
