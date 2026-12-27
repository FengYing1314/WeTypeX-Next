#pragma once

#include "engine_symbols.hpp"

namespace wetype::host {
class DictionaryReady;

void serveInput(const EngineSymbols &symbols, const std::string &workspace,
                DictionaryReady &dictionary, bool (*selectWubi)(unsigned),
                void (*waitForIdle)());
} // namespace wetype::host
