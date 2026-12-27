#pragma once

namespace wetype {
struct DeviceFunction {
  const char *key;
  int bit;
};
inline constexpr DeviceFunction clipboardSync{"device_clipboard_sync", 1};
inline constexpr DeviceFunction phraseSync{"device_phrase_sync", 2};
inline constexpr DeviceFunction dictionarySync{"device_dictionary_sync", 4};

} // namespace wetype
