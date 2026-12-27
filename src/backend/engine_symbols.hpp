#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace wetype::host {
using EngineSymbols = std::map<std::string, uintptr_t>;

// 可选能力在服务启动时绑定，旧版映像缺少对应符号时只禁用该能力。
template <typename Function>
Function optionalSymbol(const EngineSymbols &symbols, const char *name) {
  const auto it = symbols.find(name);
  return it == symbols.end() ? nullptr : reinterpret_cast<Function>(it->second);
}
} // namespace wetype::host
