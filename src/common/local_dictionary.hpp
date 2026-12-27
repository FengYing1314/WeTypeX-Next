#pragma once

#include <algorithm>
#include <fcitx-utils/utf8.h>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace wetype {

struct LocalDictionary {
  static constexpr auto filename = "wetype-local.tsv";
  static constexpr auto disabled = "# wetypex:disabled\n";
  static constexpr size_t maxBytes = 2 * 1024 * 1024;
  using Words = std::vector<std::string>;

  bool enabled = true;
  std::map<std::string, Words> entries;

  // 编辑器和输入插件使用同一套导入规则。返回首个错误行号，零表示成功。
  size_t parse(std::string_view text) {
    entries.clear();
    if (text.size() > maxBytes)
      return 1;
    if (text.substr(0, 3) == "\xef\xbb\xbf")
      text.remove_prefix(3);
    enabled = text.substr(0, std::string_view(disabled).size()) != disabled;
    for (size_t n = 1; !text.empty(); ++n) {
      const auto end = text.find('\n');
      auto line = text.substr(0, end);
      text.remove_prefix(end == text.npos ? text.size() : end + 1);
      const auto start = line.find_first_not_of(" \t\r");
      if (start == line.npos || line[start] == '#')
        continue;
      line.remove_prefix(start);
      const auto sep = line.find_first_of(" \t");
      if (sep > 80)
        return n;
      auto code = std::string(line.substr(0, sep));
      for (auto &c : code) {
        if (c >= 'A' && c <= 'Z')
          c += 'a' - 'A';
        if (c < 'a' || c > 'z')
          return n;
      }
      const auto begin = line.find_first_not_of(" \t", sep);
      const auto last = line.find_last_not_of(" \t\r");
      if (begin == line.npos || begin > last)
        return n;
      const auto word = line.substr(begin, last - begin + 1);
      if (word.size() > 320 || fcitx::utf8::lengthValidated(word) > 80 ||
          std::any_of(word.begin(), word.end(), [](unsigned char c) {
            return c < 32 || c == 127;
          }))
        return n;
      auto &words = entries[code];
      if (std::find(words.begin(), words.end(), word) != words.end())
        continue;
      if (words.size() >= 3)
        return n;
      words.emplace_back(word);
    }
    return 0;
  }

  std::string serialize() const {
    std::string out = enabled ? "" : disabled;
    for (const auto &[code, words] : entries)
      for (const auto &word : words)
        out += code + '\t' + word + '\n';
    return out;
  }

  const Words *lookup(const std::string &raw) const {
    if (!enabled || entries.empty())
      return nullptr;
    auto spelling = raw;
    spelling.erase(std::remove(spelling.begin(), spelling.end(), '\''), spelling.end());
    const auto it = entries.find(spelling);
    return it == entries.end() ? nullptr : &it->second;
  }
};

// 本地词插到原版首选之后。原版返回的索引、分页偏移和云候选标记保持不变。
struct LocalCandidates {
  LocalDictionary::Words words;
  std::vector<int> duplicates;

  template <typename NativeWord>
  void merge(const LocalDictionary::Words *matches, int count, NativeWord nativeWord) {
    words.clear();
    duplicates.clear();
    if (!matches || count == 0)
      return;
    for (const auto &term : *matches)
      if (term != nativeWord(0))
        words.push_back(term);
    if (words.empty())
      return;
    for (int i = 1; i < count; ++i)
      if (std::find(words.begin(), words.end(), nativeWord(i)) != words.end())
        duplicates.push_back(i);
  }

  int displayCount(int nativeCount) const {
    return nativeCount + int(words.size()) -
           int(std::lower_bound(duplicates.begin(), duplicates.end(), nativeCount) -
               duplicates.begin());
  }

  bool isLocal(int slot) const {
    return slot > 0 && slot <= int(words.size());
  }

  int nativeIndex(int slot) const {
    if (!slot || words.empty())
      return slot;
    if (isLocal(slot))
      return -1;
    int index = slot - int(words.size());
    for (int duplicate : duplicates) {
      if (duplicate > index)
        break;
      ++index;
    }
    return index;
  }
};

} // namespace wetype
