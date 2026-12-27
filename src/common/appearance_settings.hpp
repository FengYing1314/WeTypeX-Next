#pragma once

#include "appearance.hpp"
#include "preferences.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <locale>
#include <sstream>

namespace wetype {
inline std::optional<std::string> classicUiText(const std::filesystem::path &path) {
  std::error_code error;
  const bool exists = std::filesystem::exists(path, error);
  if (!exists && !error && !std::filesystem::is_symlink(path, error))
    return std::string{};
  if (!std::filesystem::is_regular_file(path, error))
    return std::nullopt;
  std::ifstream input(path);
  if (!input)
    return std::nullopt;
  std::string text((std::istreambuf_iterator<char>(input)), {});
  if (input.bad() || !wire::validUtf8(text))
    return std::nullopt;
  return text;
}

struct ClassicAppearance {
  CandidateFont font;
  int size;
  int mode;
};

inline ClassicAppearance readClassicAppearance(int defaultSize, int defaultMode) {
  const auto text = classicUiText(preferences::path().parent_path() / "conf/classicui.conf")
                        .value_or("");
  auto font = parseCandidateFont(classicUiValue(text, "Font").value_or(""));
  std::istringstream number(font.size);
  number.imbue(std::locale::classic());
  double size;
  if (number >> size)
    defaultSize = int(std::round(std::clamp(size, 10., 18.)));
  const auto system = classicUiValue(text, "UseDarkTheme");
  const auto theme = classicUiValue(text, "Theme");
  if (system || theme)
    defaultMode = !system || *system == "True" || *system == "\"True\"" ? 0
                  : theme && theme->find("dark") != std::string::npos ? 2 : 1;
  return {std::move(font), defaultSize, defaultMode};
}

inline bool changesClassicUi(json_object *changes) {
  return WETYPE_ENABLE_THEME && (wire::get(changes, "theme_mode") ||
                                 wire::get(changes, "candidate_size"));
}

// 两个设置入口共用文件锁和首次备份。改主题不重写字体，改字号保留样式与单位。
inline preferences::Result savePreferences(json_object *changes, const std::string &family = {}) {
  using preferences::Result;
  if (!WETYPE_ENABLE_THEME || (!changesClassicUi(changes) && family.empty()))
    return preferences::update(changes);
  return preferences::update(changes, [&](const auto &config, const auto &bytes) {
    auto path = config.parent_path() / "conf/classicui.conf";
    const auto before = classicUiText(path);
    if (!before)
      return Result::WriteError;
    std::map<std::string, std::string> values;
    if (auto *theme = wire::get(changes, "theme_mode")) {
      const int mode = json_object_get_int(theme);
      values = {{"Theme", mode == 2 ? "wetypex-dark" : "wetypex-light"},
                {"DarkTheme", "wetypex-dark"}, {"UseDarkTheme", mode == 0 ? "True" : "False"},
                {"UseAccentColor", "False"}, {"PreferTextIcon", "False"}};
    }
    auto *size = wire::get(changes, "candidate_size");
    if (size || !family.empty())
      values["Font"] = updateCandidateFont(
          classicUiValue(*before, "Font").value_or(""),
          size ? std::optional<int>(json_object_get_int(size)) : std::nullopt, family);
    const auto updated = updateClassicUi(*before, values);
    if (updated == *before)
      return preferences::store(config, bytes);

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
      return Result::WriteError;
    const bool existed = std::filesystem::exists(path, error);
    if (error)
      return Result::WriteError;
    const auto backup = config.parent_path() / "wetype-appearance-backup.json";
    if (!std::filesystem::exists(backup, error)) {
      auto saved = wire::object();
      wire::put(saved.get(), "existed", existed);
      wire::put(saved.get(), "content", *before);
      if (error || std::filesystem::is_symlink(backup, error) ||
          !replacePrivateFile(backup, wire::dump(saved.get())))
        return Result::WriteError;
    }
    if (std::filesystem::is_symlink(path, error)) {
      path = std::filesystem::canonical(path, error);
      if (error)
        return Result::WriteError;
    }
    if (!replacePrivateFile(path, updated))
      return Result::WriteError;
    const auto result = preferences::store(config, bytes);
    if (result == Result::WriteError && classicUiText(path) == updated) {
      // 恢复失败前的内容，外部程序已经改过的文件保持不动。
      if (existed)
        replacePrivateFile(path, *before);
      else
        std::filesystem::remove(path, error);
    }
    return result;
  });
}
} // namespace wetype
