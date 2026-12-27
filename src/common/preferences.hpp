#pragma once

#include "json_file.hpp"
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
  auto json = readJsonFile(source, maxBytes);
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

inline Result store(std::filesystem::path target, const std::string &bytes) {
  if (bytes.empty())
    return Result::Unchanged;
  std::error_code error;
  if (std::filesystem::is_symlink(target, error)) {
    target = std::filesystem::canonical(target, error);
    if (error)
      return Result::WriteError;
  }
  return replacePrivateFile(target, bytes) ? Result::Saved : Result::WriteError;
}

// 插件和设置页可能同时保存。短暂锁定稳定的父目录，在锁内仅合并本次改动。
template <typename Commit = decltype(&store)>
inline Result update(json_object *changes, Commit commit = store) {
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
  const auto bytes = changed ? wire::dump(settings.get()) : std::string{};
  if (bytes.size() > maxBytes)
    return Result::TooLarge;
  return commit(target, bytes);
}
} // namespace wetype::preferences
