#pragma once

#include "engine_symbols.hpp"
#include <atomic>
#include <charconv>
#include <string_view>

namespace native_voice {
inline bool startSessionTakesRecap(std::string_view version) {
  const auto open = version.rfind('(');
  if (open == std::string_view::npos || version.back() != ')')
    return false;
  unsigned build = 0;
  const auto end = version.data() + version.size() - 1;
  const auto result = std::from_chars(version.data() + open + 1, end, build);
  return result.ec == std::errc{} && result.ptr == end && build >= 689;
}

// 689 起原版在参数尾部追加 needRecap。普通语音转写关闭摘要。
class StartSession {
  using Legacy = void (*)(void *, bool, const char *, bool, bool, bool);
  using WithRecap = void (*)(void *, bool, const char *, bool, bool, bool, bool);
  Legacy legacy_ = nullptr;
  WithRecap recap_ = nullptr;

public:
  StartSession(const wetype::host::EngineSymbols &symbols, std::string_view version) {
    constexpr auto entry = "_voice_engine_start_session";
    if (startSessionTakesRecap(version))
      recap_ = wetype::host::optionalSymbol<WithRecap>(symbols, entry);
    else
      legacy_ = wetype::host::optionalSymbol<Legacy>(symbols, entry);
  }
  explicit operator bool() const { return recap_ || legacy_; }
  void operator()(void *engine, bool traditional, const char *uin, bool polish) const {
    if (recap_)
      recap_(engine, traditional, uin, polish, polish, polish, false);
    else
      legacy_(engine, traditional, uin, polish, polish, polish);
  }
};

void run(const wetype::host::EngineSymbols &symbols, std::string_view version,
         const std::atomic<unsigned long long> &account);
} // namespace native_voice
