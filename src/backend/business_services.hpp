#pragma once

#include "engine_symbols.hpp"

namespace wetype::host {
void login(const EngineSymbols &symbols, bool report);
void businessService(const EngineSymbols &symbols, const std::string &workspace,
                     const std::string &appVersion);
} // namespace wetype::host
