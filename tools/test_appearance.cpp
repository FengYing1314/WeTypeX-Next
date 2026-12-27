#include "../src/common/appearance.hpp"

#include <stdexcept>

static void expect(const std::string &actual, const std::string &expected) {
  if (actual != expected)
    throw std::runtime_error("预期 " + expected + "，实际 " + actual);
}

int main() {
  using namespace wetype;
  const std::string original = R"("Noto Sans CJK SC Bold Italic 13.5px @wght=600 #liga=1")";
  const std::string config = "# keep\r\nFont=" + original +
                             "\r\nMenuFont=Sans 11\r\n[Section]\r\nFont=Mono 10\r\n";
  auto font = parseCandidateFont(classicUiValue(config, "Font").value());
  expect(font.family, "Noto Sans CJK SC");
  expect(font.description(), original);
  font.family = "Noto Serif CJK SC";
  expect(font.description(), R"("Noto Serif CJK SC Bold Italic 13.5px @wght=600 #liga=1")");
  expect(updateClassicUi(config, {{"Font", font.description()}}),
         "# keep\r\nFont=" + font.description() +
             "\r\nMenuFont=Sans 11\r\n[Section]\r\nFont=Mono 10\r\n");
  expect(candidateFontWithSize(original, 17),
         R"("Noto Sans CJK SC Bold Italic 17px @wght=600 #liga=1")");
  expect(candidateFontWithSize("Sans,文泉驿等宽微米黑 Semi-Bold 14", 12),
         "Sans,文泉驿等宽微米黑 Semi-Bold 12");
  expect(candidateFontWithSize("", 14), "Sans 14");
  expect(classicUiValue(updateClassicUi(config, {{"Theme", "wetypex-dark"}}),
                        "Font").value(), original);
}
