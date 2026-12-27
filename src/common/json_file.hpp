#pragma once

#include "json.hpp"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <unistd.h>

namespace wetype {
inline wire::Json readJsonFile(const std::filesystem::path &path, size_t limit = 1024 * 1024) {
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  if (error || size > limit)
    return {};
  std::ifstream input(path, std::ios::binary);
  std::string bytes(size, '\0');
  if (!input.read(bytes.data(), size) || input.peek() != EOF)
    return {};
  return wire::parse(bytes);
}

// 在目标目录以 0600 创建临时文件，仅在完整写入并关闭之后发布。
inline bool replacePrivateFile(const std::filesystem::path &target, std::string_view bytes) {
  auto temporary = target.string() + ".XXXXXX";
  const int fd = mkostemp(temporary.data(), O_CLOEXEC);
  if (fd < 0)
    return false;
  size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count =
        ::write(fd, bytes.data() + offset, bytes.size() - offset);
    if (count > 0)
      offset += size_t(count);
    else if (count < 0 && errno == EINTR)
      continue;
    else
      break;
  }
  const bool closed = close(fd) == 0;
  if (offset == bytes.size() && closed &&
      !::rename(temporary.c_str(), target.c_str()))
    return true;
  unlink(temporary.c_str());
  return false;
}
} // namespace wetype
