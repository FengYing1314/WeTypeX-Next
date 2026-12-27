#include "native_voice.hpp"
#include <cstdlib>

namespace {
struct Request {
  bool called = false;
  bool recap = false;
};

void legacy(void *engine, bool traditional, const char *uin, bool first,
            bool second, bool third) {
  if (!traditional || std::string_view(uin) != "42" || !first || !second || !third)
    std::abort();
  static_cast<Request *>(engine)->called = true;
}

void modern(void *engine, bool traditional, const char *uin, bool first,
            bool second, bool third, bool recap) {
  legacy(engine, traditional, uin, first, second, third);
  static_cast<Request *>(engine)->recap = recap;
}
} // namespace

int main() {
  using namespace native_voice;
  if (startSessionTakesRecap("") || startSessionTakesRecap("3.0(689x)") ||
      startSessionTakesRecap("2.2.3(688)") || !startSessionTakesRecap("3.0.0(689)") ||
      !startSessionTakesRecap("3.0.4(702)"))
    return 1;
  wetype::host::EngineSymbols symbols;
  if (StartSession(symbols, "3.0.4(702)"))
    return 2;
  for (auto version : {"2.2.3(657)", "3.0.0(689)"}) {
    const bool current = startSessionTakesRecap(version);
    symbols["_voice_engine_start_session"] =
        current ? reinterpret_cast<uintptr_t>(&modern) : reinterpret_cast<uintptr_t>(&legacy);
    Request request{false, current};
    const StartSession start(symbols, version);
    start(&request, true, "42", true);
    if (!request.called || request.recap)
      return 3;
  }
}
