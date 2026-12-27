#include "../src/common/local_dictionary.hpp"

#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

int main() {
  wetype::LocalDictionary dict;
  check(!dict.parse("\xef\xbb\xbf# example\r\nDYPZ 点云配准\ndypz\t点云配准\n"
                    "dypz 术语二\ndypz 术语三\n"), "导入和去重");
  const auto *matches = dict.lookup("dy'pz");
  check(matches && matches->size() == 3 && matches->front() == "点云配准",
        "音节分隔符和词条顺序");
  check(!dict.lookup("dy") && !dict.lookup("dypz@"), "仅完整匹配编码");

  wetype::LocalCandidates list;
  std::vector<std::string> native{"原首选", "点云配准", "原第三", "原第四"};
  auto merge = [&] {
    list.merge(matches, int(native.size()), [&](int i) { return std::string_view(native[i]); });
  };
  merge();
  check(list.displayCount(4) == 6 && list.nativeIndex(0) == 0 && list.isLocal(1) &&
            list.isLocal(3) && list.nativeIndex(4) == 2 && list.nativeIndex(5) == 3,
        "跨页选词仍使用原版索引");
  native = {"点云配准", "云候选", "术语三", "原第四", "术语二", "后续候选"};
  merge();
  check(list.displayCount(6) == 6 && list.words.size() == 2 &&
            list.nativeIndex(3) == 1 && list.nativeIndex(4) == 3 &&
            list.nativeIndex(5) == 5,
        "云候选或追加页与本地词重复时保留原首选和后续索引");
  list.merge(nullptr, 6, [](int) { return ""; });
  check(list.displayCount(6) == 6 && list.nativeIndex(3) == 3, "无匹配恢复原列表");

  dict.enabled = false;
  const auto saved = dict.serialize();
  check(!dict.parse(saved) && !dict.lookup("dypz") && !dict.entries.empty(), "停用后保留数据");
  check(dict.parse("a 一\na 二\na 三\na 四") == 4, "同码上限");
  check(dict.parse("a valid\n123 invalid") == 2, "错误行号");
  check(dict.parse("abc \xff") && dict.parse("abc a\tb") &&
            dict.parse("abc " + std::string(81, 'x')), "无效编码、控制字符和超长词条");
}
