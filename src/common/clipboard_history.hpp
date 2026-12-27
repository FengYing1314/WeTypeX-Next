#pragma once

#include "preferences.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
#include <vector>

namespace wetype::clipboard_history {
inline constexpr size_t maxEntries = 20;
inline constexpr size_t maxBytes = 16384;

inline std::vector<std::string> entries(const std::filesystem::path &state) {
  std::vector<std::string> result;
  // 每个控制字符写入 JSON 后最长占六字节。允许读回本模块写出的最大记录。
  constexpr size_t maxEncoded = maxEntries * (6 * maxBytes + 3) + 2;
  auto items = readJsonFile(state / "clipboard-history.json", maxEncoded);
  if (items && json_object_is_type(items.get(), json_type_array)) {
    for (size_t i = 0; i < json_object_array_length(items.get()) && result.size() < maxEntries; ++i) {
      auto *value = json_object_array_get_idx(items.get(), i);
      if (!json_object_is_type(value, json_type_string))
        continue;
      const auto size = size_t(json_object_get_string_len(value));
      if (size && size <= maxBytes && !std::memchr(json_object_get_string(value), 0, size))
        result.emplace_back(json_object_get_string(value), size);
    }
  }
  return result;
}

// 两种 V 菜单在打开时都检查最新设置。关闭只隐藏历史，不删除用户文件。
inline std::optional<std::vector<std::string>> visible(const std::filesystem::path &state) {
  const auto settings = preferences::read();
  if (!wire::number(settings.get(), "clipboard_enabled"))
    return std::nullopt;
  return entries(state);
}

inline void remember(const std::filesystem::path &state, std::string value) {
  if (value.empty() || value.size() > maxBytes || value.find('\0') != std::string::npos ||
      !wire::validUtf8(value))
    return;
  auto history = entries(state);
  if (!history.empty() && history.front() == value)
    return;
  history.erase(std::remove(history.begin(), history.end(), value), history.end());
  history.insert(history.begin(), std::move(value));
  if (history.size() > maxEntries)
    history.resize(maxEntries);
  std::error_code error;
  if (std::filesystem::create_directories(state, error))
    chmod(state.c_str(), 0700);
  if (error)
    return;
  wire::Json array(json_object_new_array());
  for (const auto &text : history)
    json_object_array_add(array.get(), json_object_new_string_len(text.data(), text.size()));
  replacePrivateFile(state / "clipboard-history.json", wire::dump(array.get()));
}
} // namespace wetype::clipboard_history
