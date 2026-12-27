#pragma once

#include <algorithm>

namespace wetype {

// 普通列表和多行候选共用绝对位置。每行长度由用户的每页候选数决定。
struct CandidateNavigation {
  int page = 0;
  int cursor = 0;
  int first = 0;
  bool expanded = false;

  enum class Direction { Up, Down, Left, Right };

  // 扩展候选分批传输，尚未传完的一行不能当作最后一行。
  static int visibleCount(int loaded, int total, int width) {
    return loaded >= width && loaded < total ? loaded - loaded % width : loaded;
  }

  // 返回 false 时等待后端补齐该行。原位置保持不变，重放按键时仍可保留列号。
  bool move(Direction direction, int width, int visible, int total) {
    if (direction == Direction::Up || direction == Direction::Down) {
      const int row = std::max(0, page + (direction == Direction::Down ? 1 : -1));
      const int start = row * width;
      if (start >= visible)
        return start >= total;
      cursor = std::min(visible - 1, start + cursor % width);
      page = row;
    } else {
      const int start = page * width;
      if (start >= visible)
        return start >= total;
      cursor = std::clamp(cursor + (direction == Direction::Right ? 1 : -1),
                          start, std::min(start + width, visible) - 1);
    }
    return true;
  }

  // 普通分页以页号为准，展开面板以光标为准。返回窗口末端的后一位置。
  int layout(int width, int rows, int visible) {
    first = 0;
    if (!visible) {
      page = cursor = 0;
      return 0;
    }
    if (!expanded) {
      page = std::clamp(page, 0, (visible - 1) / width);
      const int start = page * width;
      cursor = std::clamp(cursor, start, std::min(start + width, visible) - 1);
      return visible;
    }
    cursor = std::clamp(cursor, 0, visible - 1);
    page = cursor / width;
    first = std::max(0, page - rows + 1) * width;
    return std::min(visible, first + rows * width);
  }
};

} // namespace wetype
