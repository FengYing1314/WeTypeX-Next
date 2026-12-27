#include "candidate_navigation.hpp"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool passed, const char *message) {
  if (!passed) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
} // namespace

int main() {
  using wetype::CandidateNavigation;
  using Direction = CandidateNavigation::Direction;
  for (int width = 3; width <= 9; ++width) {
    CandidateNavigation nav;
    nav.expanded = true;
    const int loaded = nav.visibleCount(50, 107, width);
    check(loaded % width == 0 && 50 - loaded < width, "批次末尾只显示完整行");
    nav.cursor = loaded - 2;
    nav.layout(width, 3, loaded);
    const auto first = nav.first;
    check(!nav.move(Direction::Down, width, loaded, 107) &&
              nav.cursor == loaded - 2 && nav.first == first,
          "加载之前不能提前移动或选中原行");
    check(nav.move(Direction::Down, width, nav.visibleCount(100, 107, width), 107) &&
              nav.cursor == loaded + width - 2, "批次到达后重放按键保留列号");
    nav.layout(width, 3, nav.visibleCount(100, 107, width));
    check(nav.first == first + width, "滚动一行");
    check(nav.move(Direction::Up, width, 107, 107) && nav.cursor == loaded - 2,
          "回到上一行原列");
    nav.cursor = width * 2 - 1;
    nav.layout(width, 3, width * 2 + 1);
    check(nav.move(Direction::Down, width, width * 2 + 1, width * 2 + 1) &&
              nav.cursor == width * 2, "末行不足时选中最后一项");
    for (auto direction : {Direction::Down, Direction::Right, Direction::Left})
      check(nav.move(direction, width, width * 2 + 1, width * 2 + 1) &&
                nav.cursor == width * 2, "末行不能越界或继续请求不存在的候选");
    nav.expanded = false;
    nav.layout(width, 1, width + 2);
    check(!nav.first && nav.page == 1 && nav.cursor == width + 1, "列表缩短后按页校正");
    nav.layout(width, 1, 0);
    check(!nav.cursor && !nav.page, "空列表清空位置");
  }
}
