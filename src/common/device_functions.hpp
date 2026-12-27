#pragma once

#include "json.hpp"

namespace wetype {
struct DeviceFunction {
  const char *key;
  int bit;
};
inline constexpr DeviceFunction clipboardSync{"device_clipboard_sync", 1};
inline constexpr DeviceFunction phraseSync{"device_phrase_sync", 2};
inline constexpr DeviceFunction dictionarySync{"device_dictionary_sync", 4};

struct DeviceChange {
  int changed;
  int enabled;

  wire::Json preferences() const {
    auto result = wire::object();
    for (auto field : {clipboardSync, phraseSync, dictionarySync})
      if (changed & field.bit)
        wire::put(result.get(), field.key, bool(enabled & field.bit));
    return result;
  }
};
} // namespace wetype
