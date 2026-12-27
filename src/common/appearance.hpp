#pragma once

#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>

namespace wetype {
inline std::string trimAppearance(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return {};
  return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

// Classic UI's top-level options share a file with section-specific options.
// Keep comments, quoting and the other sections intact when changing a field.
inline std::optional<std::string> classicUiValue(const std::string &text,
                                                 const std::string &key) {
  std::optional<std::string> value;
  for (size_t begin = 0; begin < text.size();) {
    const auto end = text.find('\n', begin);
    const auto line = trimAppearance(text.substr(begin, end - begin));
    if (!line.empty() && line.front() == '[')
      break;
    const auto equals = line.find('=');
    if (equals != std::string::npos &&
        trimAppearance(line.substr(0, equals)) == key)
      value = trimAppearance(line.substr(equals + 1));
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }
  return value;
}

inline std::string
updateClassicUi(const std::string &text,
                const std::map<std::string, std::string> &values) {
  std::string output;
  std::set<std::string> written;
  const std::string newline =
      text.find("\r\n") == std::string::npos ? "\n" : "\r\n";
  auto appendMissing = [&] {
    for (const auto &[key, value] : values) {
      if (written.insert(key).second) {
        if (!output.empty() && output.back() != '\n')
          output += newline;
        output += key + "=" + value + newline;
      }
    }
  };
  bool root = true;
  for (size_t begin = 0; begin < text.size();) {
    const auto end = text.find('\n', begin);
    const auto raw = text.substr(begin, end - begin);
    const auto line = trimAppearance(raw);
    if (root && !line.empty() && line.front() == '[') {
      appendMissing();
      root = false;
    }
    const auto equals = line.find('=');
    const auto key = equals == std::string::npos
                         ? std::string()
                         : trimAppearance(line.substr(0, equals));
    const auto setting = values.find(key);
    if (root && setting != values.end()) {
      output += key + "=" + setting->second;
      if (!raw.empty() && raw.back() == '\r')
        output += '\r';
      written.insert(key);
    } else {
      output += raw;
    }
    if (end == std::string::npos)
      break;
    output += '\n';
    begin = end + 1;
  }
  appendMissing();
  return output;
}

struct CandidateFont {
  std::string family, style, size, unit, suffix;
  bool quoted = false;

  std::string description() const {
    auto value = family + style;
    if (!size.empty())
      value += " " + size + unit;
    value += suffix;
    return quoted ? '"' + value + '"' : value;
  }
};

inline CandidateFont parseCandidateFont(std::string font) {
  CandidateFont result;
  font = trimAppearance(std::move(font));
  result.quoted = font.size() >= 2 && font.front() == '"' && font.back() == '"';
  if (result.quoted)
    font = font.substr(1, font.size() - 2);
  // Pango 的可变轴和特性位于字号之后，调整字体时原样保留。
  static const std::regex suffixExpression("[ \t]+(?=[@#])");
  static const std::regex sizeExpression(
      "(^|[ \t]+)([0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(px)?$");
  static const std::regex styleExpression(
      "([ \t]+((Ultra|Extra|Semi|Demi)?-?(Light|Bold|Condensed|Expanded)|"
      "Black|Thin|Book|Normal|Regular|Medium|Heavy|Italic|Oblique|Small-Caps))+$",
      std::regex::icase);
  std::smatch match;
  if (std::regex_search(font, match, suffixExpression)) {
    result.suffix = font.substr(match.position());
    font.resize(match.position());
  }
  font = trimAppearance(std::move(font));
  if (std::regex_search(font, match, sizeExpression)) {
    result.size = match[2];
    result.unit = match[3];
    font.resize(match.position());
  }
  if (std::regex_search(font, match, styleExpression)) {
    result.style = match.str();
    font.resize(match.position());
  }
  result.family = font.empty() ? "Sans" : font;
  return result;
}

inline std::string updateCandidateFont(std::string font, std::optional<int> size,
                                       const std::string &family = {}) {
  auto value = parseCandidateFont(std::move(font));
  if (size)
    value.size = std::to_string(*size);
  if (!family.empty())
    value.family = family;
  return value.description();
}
} // namespace wetype
