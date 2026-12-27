#pragma once

#include <string_view>

namespace wetype {

inline bool addressComposition(std::string_view preedit) {
  return preedit.find_first_of("@._+-") != std::string_view::npos;
}

inline bool addressCandidateDigit(std::string_view spelling, char digit,
                                  bool enabled) {
  return enabled && digit >= '1' && digit <= '9' && !spelling.empty() &&
         !addressComposition(spelling) &&
         spelling.find_first_of("0123456789") == std::string_view::npos;
}

} // namespace wetype
