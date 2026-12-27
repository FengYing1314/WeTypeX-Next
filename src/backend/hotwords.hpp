#pragma once

#include "../common/json.hpp"
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include <unistd.h>

namespace wetype::host {
// 目前支持的兼容档案通过这条日志报告异步加载完成。没有信号时不能将空表视为用户数据。
class DictionaryReady {
  std::mutex mutex_;
  std::condition_variable loaded_;
  bool ready_ = false;

public:
  void observe(const char *line) {
    if (!line || !strstr(line, "User hot word loaded"))
      return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ready_ = true;
    }
    loaded_.notify_all();
  }

  bool ready(bool wait) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!wait)
      return ready_;
    return loaded_.wait_for(lock, std::chrono::seconds(15),
                            [this] { return ready_; });
  }
};

// Verified against +[WXIMEUtil addHotWord:value:] and removeHotWord:.
// The 80-byte aggregate is passed BY VALUE, including in the enumerator
// callback.
struct HotWord {
  const char *id;
  uint32_t idlen, pad0;
  const char *key;
  uint32_t keylen, pad1;
  const char *words;
  uint32_t wordslen, flag;
  const char *file;
  uint32_t filelen, pad2;
  const char *thumb;
  uint32_t thumblen, kind;
};
static_assert(sizeof(HotWord) == 80);
// ARM64 先在 x0 传入按值结构的地址，x1 传上下文。x86-64 的结构在栈上，
// 上下文仍由第一个整数寄存器传入。
#if defined(__aarch64__)
static bool collectHotword(HotWord item, void *opaque) {
#else
static bool collectHotword(void *opaque, HotWord item) {
#endif
  auto *array = static_cast<json_object *>(opaque);
  if (json_object_array_length(array) >= 10000)
    return false;
  auto row = wire::object();
  for (auto field : {std::tuple{"id", item.id, item.idlen},
                     std::tuple{"key", item.key, item.keylen},
                     std::tuple{"words", item.words, item.wordslen}}) {
    auto [name, data, size] = field;
    if (size > 65536 || (!data && size))
      _exit(89);
    wire::put(row.get(), name, std::string(data ? data : "", size));
  }
  wire::put(row.get(), "flag", int64_t(item.flag));
  wire::put(row.get(), "kind", int64_t(item.kind));
  json_object_array_add(array, row.release());
  return true;
}

class Hotwords {
  using List = void (*)(decltype(&collectHotword), void *);
  using Set = bool (*)(HotWord);
  DictionaryReady &dictionary_;
  List list_ = nullptr;
  Set set_ = nullptr;

public:
  Hotwords(const std::map<std::string, uintptr_t> &symbols,
           DictionaryReady &dictionary)
      : dictionary_(dictionary) {
    if (auto it = symbols.find("_wxime_get_user_hot_word"); it != symbols.end())
      list_ = reinterpret_cast<List>(it->second);
    if (auto it = symbols.find("_wxime_set_user_hot_word"); it != symbols.end())
      set_ = reinterpret_cast<Set>(it->second);
  }

  void handle(json_object *request, json_object *response, bool management) {
    const bool editing = wire::str(request, "op") == "hotword_set";
    if (!list_ || (editing && !set_)) {
      wire::put(response, "error",
                std::string("original hotword interface unavailable"));
      return;
    }
    // 管理连接和新插件不阻塞按键队列。保留旧版一次性 stdin 请求的等待语义。
    const bool wait = !management && !wire::number(request, "nonblocking");
    if (!dictionary_.ready(wait)) {
      wire::put(response, "loading", true);
      wire::put(response, "error",
                std::string("user dictionary is still loading"));
      return;
    }
    if (editing) {
      auto id = wire::str(request, "id"), key = wire::str(request, "key"),
           words = wire::str(request, "words");
      if (id.size() > 256 || key.size() > 256 || words.size() > 16384 ||
          (id.empty() && words.empty())) {
        wire::put(response, "error", std::string("invalid hotword"));
        return;
      }
      HotWord item{};
      item.id = id.empty() ? nullptr : id.data();
      item.idlen = id.size();
      item.key = key.empty() ? nullptr : key.data();
      item.keylen = key.size();
      item.words = words.empty() ? nullptr : words.data();
      item.wordslen = words.size();
      if (!set_(item)) {
        wire::put(response, "error",
                  std::string("original engine rejected hotword"));
        return;
      }
    }
    auto *array = json_object_new_array();
    list_(collectHotword, array);
    json_object_object_add(response, "hotwords", array);
  }
};
} // namespace wetype::host
