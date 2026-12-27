#pragma once

#include "json.hpp"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <cstdio>
#include <sys/stat.h>
#include <string_view>
#include <unistd.h>

namespace wetype {
inline wire::Json readJsonFile(const std::filesystem::path &path, size_t limit = 1024 * 1024) {
  // 写入方通过 rename 发布。长度和内容必须取自同一个已打开的文件。
  const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
  if (fd < 0)
    return {};
  struct stat info{};
  if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
      uintmax_t(info.st_size) > limit) {
    close(fd);
    return {};
  }
  std::string bytes(size_t(info.st_size) + 1, '\0');
  ssize_t count;
  do {
    count = pread(fd, bytes.data(), bytes.size(), 0);
  } while (count < 0 && errno == EINTR);
  close(fd);
  if (count != info.st_size)
    return {};
  bytes.pop_back();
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
