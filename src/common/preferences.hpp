#pragma once

#include "json.hpp"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace wetype::preferences {
inline constexpr size_t maxBytes = 16 * 1024;

inline std::filesystem::path path() {
  const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  return (xdg && *xdg == '/'
              ? std::filesystem::path(xdg)
              : std::filesystem::path(home ? home : "") / ".config") /
         "fcitx5/wetypex.json";
}

// 缺失时才允许使用包内默认值。损坏、断链或无权读取的用户文件不能覆盖。
inline wire::Json read() {
  auto source = path();
  struct stat info{};
  if (lstat(source.c_str(), &info) < 0) {
    if (errno != ENOENT)
      return {};
    source = WETYPE_DEFAULT_SETTINGS;
    if (source.empty())
      return wire::object();
  }
  if (stat(source.c_str(), &info) || !S_ISREG(info.st_mode))
    return {};
  std::ifstream input(source);
  std::string bytes(maxBytes + 1, '\0');
  input.read(bytes.data(), bytes.size());
  bytes.resize(input.gcount());
  if (input.bad() || bytes.size() > maxBytes)
    return {};
  auto json = wire::parse(bytes);
  if (!json || !json_object_is_type(json.get(), json_type_object))
    return {};
  json_object *offline = nullptr;
  if (json_object_object_get_ex(json.get(), "standalone", &offline) &&
      !json_object_is_type(offline, json_type_boolean) &&
      !(json_object_is_type(offline, json_type_int) &&
        (json_object_get_int64(offline) == 0 ||
         json_object_get_int64(offline) == 1)))
    return {};
  return json;
}

enum class Result { Saved, Unchanged, Invalid, TooLarge, WriteError };

inline Result store(std::filesystem::path target, json_object *settings) {
  const auto bytes = wire::dump(settings);
  if (bytes.size() > maxBytes)
    return Result::TooLarge;
  std::error_code error;
  if (std::filesystem::is_symlink(target, error)) {
    target = std::filesystem::canonical(target, error);
    if (error)
      return Result::WriteError;
  }
  auto temporary = target.string() + ".XXXXXX";
  const int fd = mkostemp(temporary.data(), O_CLOEXEC);
  if (fd < 0)
    return Result::WriteError;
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
    return Result::Saved;
  unlink(temporary.c_str());
  return Result::WriteError;
}

// 插件和设置页可能同时保存。短暂锁定稳定的父目录，在锁内仅合并本次改动。
inline Result update(json_object *changes) {
  if (!changes || !json_object_is_type(changes, json_type_object))
    return Result::Invalid;
  const auto target = path();
  std::error_code error;
  if (std::filesystem::create_directories(target.parent_path(), error))
    chmod(target.parent_path().c_str(), 0700);
  if (error)
    return Result::WriteError;
  struct Lock {
    int fd;
    ~Lock() {
      if (fd >= 0)
        close(fd);
    }
  } lock{
      open(target.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (lock.fd < 0 || flock(lock.fd, LOCK_EX | LOCK_NB))
    return Result::WriteError;
  auto settings = read();
  if (!settings)
    return Result::Invalid;
  bool changed = false;
  json_object_object_foreach(changes, key, value) {
    if (!json_object_equal(wire::get(settings.get(), key), value)) {
      json_object_object_add(settings.get(), key, json_object_get(value));
      changed = true;
    }
  }
  return changed ? store(target, settings.get()) : Result::Unchanged;
}
} // namespace wetype::preferences
