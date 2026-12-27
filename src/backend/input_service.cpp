// Native engine IPC. All engine operations are serialized on the service
// thread.
#include "input_service.hpp"
#include "../common/wechat_emoticons.hpp"
#include "control.hpp"
#include "hotwords.hpp"
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace wetype::host {
static const wetype::WeChatEmoticons &service_emoticons() {
  static const wetype::WeChatEmoticons data(
      std::filesystem::path(getenv("WETYPE_SUPPORT_DIR")
                                ? getenv("WETYPE_SUPPORT_DIR")
                                : "/support") /
      "wechat-emoticons.json");
  return data;
}
// macOS 2.2.3.657 / Windows 2.1.3.18: the 40-byte aggregate is passed by
// value, and is embedded at session config +0xf8 by mac-capi-v1.
struct GroupSyncInfo {
  bool unknown, debug;
  unsigned char padding[6];
  uint64_t groupId, functions, phraseVersion, dictionaryVersion;
};
static_assert(sizeof(GroupSyncInfo) == 40);
static_assert(offsetof(GroupSyncInfo, groupId) == 8);
static_assert(offsetof(GroupSyncInfo, dictionaryVersion) == 32);

// 一个宿主进程只加载一份原版映像。启动时一次性绑定键盘热路径，
// 会话、回调和迭代器共用同一份 ABI，附加功能按符号可用性启用。
struct InputApi {
  using Session = void (*)(uint64_t);
  using Listener = void (*)(uint64_t, int32_t *, void **, uint32_t, void *);
  using Select = void (*)(uint64_t, const char *, uint32_t, const void *, uint32_t,
                          const char *, uint32_t, const void *, uint32_t,
                          const void *, uint32_t, const void *);
  using Surround = void (*)(uint64_t, const char *, uint32_t, const char *, uint32_t,
                            const char *, uint32_t, int);
  const EngineSymbols &symbols;
  template <typename Function> Function required(const char *name) const {
    auto entry = optionalSymbol<Function>(symbols, name);
    if (!entry) {
      fprintf(stderr, "Missing original input API: %s\n", name);
      _exit(78);
    }
    return entry;
  }

  uint64_t (*create)(void *) = required<decltype(create)>("_wxime_create_session");
  Session destroy = required<Session>("_wxime_destroy_session");
  Session reset = required<Session>("_wxime_reset_session");
  void (*listen)(uint64_t, Listener, void *) =
      required<decltype(listen)>("_wxime_add_session_listener");
  bool (*next)(void *, void *) = required<decltype(next)>("_wxime_candidate_next");
  void (*release)(void *) = required<decltype(release)>("_wxime_delete_candidate_iterator");
  void (*input)(uint64_t, const char *, uint32_t, const void *, uint32_t) =
      required<decltype(input)>("_wxime_process_input");
  bool (*dropLast)(uint64_t, uint8_t, const void *, uint32_t) =
      required<decltype(dropLast)>("_wxime_drop_last");
  void (*move)(uint64_t, uint32_t) =
      required<decltype(move)>("_wxime_reset_internal_cursor");
  void (*setOption)(uint64_t, uint32_t, bool) =
      required<decltype(setOption)>("_wxime_session_set_bool_option");
  Select select = required<Select>("_wxime_select_candidate");
  void (*finalize)() = required<decltype(finalize)>("_wxime_finalize");
  void (*syncGroup)(GroupSyncInfo) =
      optionalSymbol<decltype(syncGroup)>(symbols, "_wxime_group_sync_info_changed");
  int (*warmup)(uint64_t) = optionalSymbol<decltype(warmup)>(symbols, "_wxime_warm_up_session");
  Surround surround = optionalSymbol<Surround>(symbols, "_wxime_set_text_around_cursor");
  Session predict = optionalSymbol<Session>(symbols, "_wxime_get_most_likely_sequel");
};

struct ServiceCandidate {
  std::string text, engineText;
  std::vector<unsigned char> id;
  uint32_t cover = 0;
  bool cloud = false, calendarFormat = false;
};
enum class ServiceMode { Spelling, Tools, Calendar };
struct ServiceSession {
  explicit ServiceSession(const InputApi &api) : api(api) {}
  const InputApi &api;
  uint64_t engine = 0, revision = 0;
  std::optional<uint32_t> nativeCandidateVersion;
  uint64_t sequence = 0, epoch = 0, update = 0, sentUpdate = 0;
  ServiceTransport *transport = nullptr;
  const std::thread::id serviceThread = std::this_thread::get_id();
  bool predicting = false;
  uint32_t keyboard = 0;
  std::string preedit, selected;
  size_t cursor = 0;
  std::string pendingRaw, displayPreedit;
  size_t pendingSelectedSize = 0, pendingCursor = 0;
  size_t displayCursor = 0;
  std::vector<size_t> cursorStops;
  unsigned pending = 0;
  ServiceMode mode = ServiceMode::Spelling;
  bool inVMode() const { return mode != ServiceMode::Spelling; }
  bool preserveCommitSpacing = false;
  bool wechatEmoji = false;
  bool extendedCandidates = false;
  std::mutex mutex;
  std::vector<ServiceCandidate> candidates;
  struct PublishedCandidates {
    uint64_t revision;
    std::vector<ServiceCandidate> candidates;
  };
  std::deque<PublishedCandidates> published;
  std::vector<std::string> commits;
};
static void clear_pending_input(ServiceSession &s) {
  s.pendingRaw.clear();
  s.pendingSelectedSize = 0;
  s.pendingCursor = 0;
  s.displayPreedit.clear();
  s.displayCursor = 0;
  s.cursorStops.clear();
}
// The caller holds the session mutex. Reset the native and published
// candidate identities together so late results cannot revive an old list.
static void clear_service_candidates(ServiceSession &s) {
  s.nativeCandidateVersion.reset();
  s.published.clear();
  if (!s.candidates.empty()) {
    s.candidates.clear();
    ++s.revision;
  }
}
static void clear_service_composition(ServiceSession &s) {
  s.pending = 0;
  s.preedit.clear();
  s.selected.clear();
  s.cursor = 0;
  clear_pending_input(s);
  clear_service_candidates(s);
}
// Caller holds the session mutex. Retain the exact candidate IDs sent to the
// client so a cloud refresh cannot change the meaning of a displayed rank.
static void publish_service_candidates(ServiceSession &s) {
  // A page fetch reads the same immutable revision. Reuse its IDs instead
  // of copying up to 512 candidates again for every window.
  if (s.candidates.empty() ||
      (!s.published.empty() && s.published.back().revision == s.revision))
    return;
  s.published.push_back({s.revision, s.candidates});
  while (s.published.size() > 4)
    s.published.pop_front();
}
static void append_pending_scalar(std::string &output, unsigned char value) {
  if (value)
    output.push_back(char(value));
}
static void append_utf8_stops(std::vector<size_t> &stops,
                              const std::string &text, size_t begin) {
  size_t offset = 0;
  while (offset < text.size()) {
    const auto first = static_cast<unsigned char>(text[offset]);
    size_t length = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    if (offset + length > text.size())
      break;
    offset += length;
    stops.push_back(begin + offset);
  }
}
static void configure_cloud_session(unsigned char *config, bool cloudCandidates) {
  // Windows 2.1.3.18 desktop defaults recovered from wetype_server.exe's
  // SessionConfigRW fallback object and its field serializer.  In particular,
  // the desktop enables cloud candidates while typing, but keeps the mobile-
  // style post-commit "most likely" list disabled.
  config[0x41] = cloudCandidates;   // cloud.enable_cloud_search_by_input
  *(uint32_t *)(config + 0x50) = 3; // cloud.process_input.return_cnt
  *(uint32_t *)(config + 0x54) = 1; // cloud.process_input.predict_next_n
}
constexpr size_t kLegacyCandidateLimit = 50;
constexpr size_t kExtendedCandidateLimit = 512;
constexpr size_t kExtendedCandidateBytes = 1024 * 1024;

static void read_service_candidates(const InputApi &api, void *iterator,
                                    std::vector<ServiceCandidate> &output,
                                    bool wechat, bool calendarFirst,
                                    bool extendedCandidates) {
  output.clear();
  const auto limit = extendedCandidates ? kExtendedCandidateLimit
                                        : kLegacyCandidateLimit;
  size_t bytes = 0;
  auto hasRoom = [&](size_t size) {
    return !extendedCandidates || size <= kExtendedCandidateBytes - bytes;
  };
  for (size_t rank = 0; iterator && rank < limit && output.size() < limit;
       ++rank) {
    alignas(16) unsigned char c[512]{};
    if (!api.next(iterator, c))
      break;
    const char *text;
    const unsigned char *id;
    uint32_t len, n;
    memcpy(&text, c, 8);
    memcpy(&len, c + 8, 4);
    memcpy(&id, c + 0x20, 8);
    memcpy(&n, c + 0x28, 4);
    if (!text || len > 65536 || n > 65536)
      _exit(89);
    ServiceCandidate candidate;
    candidate.text.assign(text, len);
    if ((extendedCandidates && candidate.text.empty()) ||
        service_emoticons().hidden(candidate.text, wechat))
      continue;
    candidate.engineText = candidate.text;
    if (wechat)
      if (const auto *entry = service_emoticons().find(candidate.text))
        candidate.text = entry->commit;
    memcpy(&candidate.cover, c + 0x64, 4);
    // Cloud candidates carry a fixed marker pair in the engine's candidate
    // struct; local candidates leave both fields zero.
    uint16_t marker;
    int64_t origin;
    memcpy(&marker, c + 0x44, 2);
    memcpy(&origin, c + 0x58, 8);
    candidate.cloud = marker == 0xfffd && origin == 11000;
    if (id && n)
      candidate.id.assign(id, id + n);
    const auto candidateBytes = candidate.text.size() +
                                candidate.engineText.size() + candidate.id.size();
    // Calendar candidates carry their display formats as linked C API info
    // nodes, not in the base word (which remains "日期" or "时间").
    // NewAndCopyCandidateInfoToCStruct: type +0, next +8; TimeFormat (9)
    // stores UTF-8 text +16 and its byte count +24.
    const void *info = nullptr;
    memcpy(&info, c + 0x30, sizeof(info));
    const auto formatBegin = output.size();
    bool expanded = false;
    for (unsigned count = 0; info && count < 128; ++count) {
      const auto *node = static_cast<const unsigned char *>(info);
      uint32_t type = 0, length = 0;
      const char *value = nullptr;
      memcpy(&type, node, sizeof(type));
      if (type == 9 && output.size() < (calendarFirst ? limit : limit - 1)) {
        memcpy(&value, node + 16, sizeof(value));
        memcpy(&length, node + 24, sizeof(length));
        if (length > 65536 || (!value && length))
          _exit(89);
        if (length) {
          const auto formatBytes = size_t(length) * 2 + candidate.id.size();
          if (!hasRoom(formatBytes))
            break;
          auto formatted = candidate;
          formatted.calendarFormat = true;
          formatted.text.assign(value, length);
          formatted.engineText = formatted.text;
          output.push_back(std::move(formatted));
          if (extendedCandidates)
            bytes += formatBytes;
          expanded = true;
        }
      }
      memcpy(&info, node + 8, sizeof(info));
    }
    if (expanded) {
      // Keep the original format group together. Ordinary typing promotes
      // one lexical candidate after the complete iterator has been read.
      std::rotate(output.begin(), output.begin() + formatBegin, output.end());
    } else {
      if (!hasRoom(candidateBytes))
        break;
      output.push_back(std::move(candidate));
      if (extendedCandidates)
        bytes += candidateBytes;
    }
  }
  if (!calendarFirst) {
    const auto word = std::find_if(output.begin(), output.end(),
                                  [](const auto &candidate) {
                                    return !candidate.calendarFormat;
                                  });
    if (word != output.end() && word != output.begin())
      std::rotate(output.begin(), word, word + 1);
  }
}
// mac-capi-v1 transfers ownership of the primary iterator in both events.
// Only CandidateUpdated also supplies a second, independently owned iterator.
using CandidateIterator = std::unique_ptr<void, void (*)(void *)>;

static bool receive_candidates(ServiceSession &s, const void *payload,
                               bool cloudResult) {
  const auto *bytes = static_cast<const unsigned char *>(payload);
  void *primary = nullptr, *secondary = nullptr;
  uint32_t version;
  memcpy(&primary, bytes, sizeof(primary));
  if (!cloudResult)
    memcpy(&secondary, bytes + 16, sizeof(secondary));
  memcpy(&version, bytes + 24, sizeof(version));
  CandidateIterator extra(secondary != primary ? secondary : nullptr, s.api.release);
  CandidateIterator iterator(primary, s.api.release);
  // A merged cloud result carries the local spelling's version. The IPC
  // revision, in contrast, advances for every replacement of that list.
  if (cloudResult && s.nativeCandidateVersion != version)
    return false;
  if (!cloudResult)
    s.nativeCandidateVersion = version;
  read_service_candidates(s.api, iterator.get(), s.candidates, s.wechatEmoji,
                          s.inVMode(), s.extendedCandidates);
  ++s.revision;
  return true;
}
static void service_listener(uint64_t, int32_t *types, void **payloads,
                             uint32_t count, void *opaque) {
  auto &s = *(ServiceSession *)opaque;
  if (count > 64 || (!types && count) || (!payloads && count))
    _exit(89);
  std::lock_guard<std::mutex> guard(s.mutex);
  bool changed = false;
  for (unsigned i = 0; i < count; i++) {
    // An empty PendingInput list is represented by a null head pointer.
    if (!payloads[i] && types[i] != 5)
      continue;
    if (types[i] == 0 || types[i] == 6) {
      changed |= receive_candidates(s, payloads[i], types[i] == 6);
    } else if (types[i] == 2) {
      const char *text = *(const char **)payloads[i];
      uint32_t n = *(uint32_t *)((char *)payloads[i] + 8);
      if (text && n < 65536) {
        changed = true;
        s.commits.emplace_back(
            service_emoticons().commit(std::string(text, n), s.wechatEmoji));
        s.selected.clear();
      }
    } else if (types[i] == 5) {
      changed = true;
      // CCallbackHolder::sigPendingInputUpdated emits event 5.  Its payload is
      // the head pointer of PendingInput's singly-linked list; each node keeps
      // the next pointer at +8.  Count it while the callback owns the list.
      void *node = payloads[i];
      unsigned pending = 0;
      std::string raw, display;
      std::vector<size_t> stops{0};
      size_t selectedSize = 0, rawCursor = 0, displayCursor = 0;
      bool hasCursor = false;
      while (node && pending < 4096) {
        ++pending;
        const auto type = *(uint32_t *)node;
        if (type <= 1) {
          const auto length = *(uint32_t *)((char *)node + 24);
          const auto data = *(const char **)((char *)node + 32);
          if (length > 65536 || (!data && length))
            _exit(89);
          std::string value(data ? data : "", length);
          const auto begin = raw.size();
          raw += value;
          display += value;
          // PendingInputSelectedText (type 0) contributes a stop for each
          // selected character. ExactlyMatched text is divided by explicit
          // Separator nodes instead.
          if (type == 0) {
            if (begin == selectedSize)
              selectedSize = raw.size();
            append_utf8_stops(stops, value, begin);
          }
        } else if (type == 2 || type == 4 || type == 5) {
          // Deletion/replacement/exchange records retain the user's original
          // byte at +24 for display; their synthetic correction is not shown.
          const auto value = *(unsigned char *)((char *)node + 24);
          append_pending_scalar(raw, value);
          append_pending_scalar(display, value);
        } else if (type == 6) {
          // Every separator is visible. Only a separator whose stored byte is
          // an apostrophe was explicitly typed and therefore belongs to raw.
          if (stops.empty() || stops.back() != raw.size())
            stops.push_back(raw.size());
          display.push_back('\'');
          if (*(unsigned char *)((char *)node + 24) == '\'')
            raw.push_back('\'');
        } else if (type == 7) {
          rawCursor = raw.size();
          displayCursor = display.size();
          hasCursor = true;
        }
        node = *(void **)((char *)node + 8);
      }
      if (node)
        _exit(89);
      s.pending = pending;
      s.pendingRaw = std::move(raw);
      s.pendingSelectedSize = selectedSize;
      s.pendingCursor = hasCursor ? rawCursor : s.pendingRaw.size();
      s.displayPreedit = std::move(display);
      s.displayCursor = hasCursor ? displayCursor : s.displayPreedit.size();
      s.cursorStops = std::move(stops);
    }
  }
  if (changed) {
    ++s.update;
    // Synchronous callbacks are already included in the current reply.
    if (s.transport && std::this_thread::get_id() != s.serviceThread)
      s.transport->notify();
  }
}
static void service_drop_last(ServiceSession &s, bool selectedPinyin) {
  s.api.dropLast(s.engine, 1, nullptr, 0);
  if (!selectedPinyin)
    return;
  // The first native deletion after a partial choice can undo that choice
  // and restore its spelling. The pending-input list owns both parts now.
  std::lock_guard<std::mutex> lock(s.mutex);
  const auto selected = std::min(s.pendingSelectedSize, s.pendingRaw.size());
  s.selected = s.pendingRaw.substr(0, selected);
  s.preedit = s.pendingRaw.substr(selected);
  s.cursor =
      std::clamp(s.pendingCursor, selected, s.pendingRaw.size()) - selected;
}
static void service_input_key(ServiceSession &s, char key) {
  s.cursor = std::min(s.cursor, s.preedit.size());
  s.preedit.insert(s.cursor, 1, key);
  ++s.cursor;
  s.api.input(s.engine, &key, 1, nullptr, 0);
}

static void service_set_mode(ServiceSession &s, ServiceMode mode) {
  const bool enabled = mode != ServiceMode::Spelling;
  const bool setOption = enabled || s.inVMode();
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.mode = mode;
  }
  if (setOption)
    s.api.setOption(s.engine, 0x11, enabled);
  if (!enabled)
    s.api.reset(s.engine);
  std::lock_guard<std::mutex> lock(s.mutex);
  clear_service_composition(s);
}

static bool service_calendar_code(const ServiceSession &s) {
  static constexpr std::string_view codes[] = {
      "vriqi", "vrq", "vdate", "vshijian", "vsj", "vtime"};
  return !s.inVMode() && s.cursor == s.preedit.size() && s.selected.empty() &&
         std::find(std::begin(codes), std::end(codes), s.preedit) != std::end(codes);
}

// 整次切换只发布一个候选快照。核心在 V 模式下只收后缀，外部仍按完整
// 编码显示、移动光标和提交原文。继续编辑时先回到普通拼写。
static void service_switch_calendar(ServiceSession &s, bool enable) {
  const auto spelling = s.preedit;
  service_set_mode(s, ServiceMode::Spelling);
  if (enable) {
    service_input_key(s, 'v');
    service_set_mode(s, ServiceMode::Calendar);
    s.preedit = "v";
    s.cursor = 1;
  }
  for (size_t i = s.cursor; i < spelling.size(); ++i)
    service_input_key(s, spelling[i]);
}

static bool service_select(ServiceSession &s, unsigned rank,
                           int64_t expected = -1) {
  ServiceCandidate c;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    const std::vector<ServiceCandidate> *candidates = &s.candidates;
    if (expected >= 0) {
      const auto snapshot = std::find_if(
          s.published.begin(), s.published.end(), [expected](const auto &item) {
            return item.revision == uint64_t(expected);
          });
      if (snapshot == s.published.end())
        return false;
      candidates = &snapshot->candidates;
    }
    if (rank >= candidates->size())
      return false;
    c = (*candidates)[rank];
    s.preserveCommitSpacing = c.calendarFormat || s.inVMode();
    s.published.clear();
  }
  s.api.select(s.engine, c.engineText.data(), c.engineText.size(), c.id.data(),
               c.id.size(), nullptr, 0, nullptr, 0, nullptr, 0, nullptr);
  bool finishVMode = false;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    finishVMode = s.inVMode() && !s.commits.empty();
    if (c.cover <= s.preedit.size())
      s.preedit.erase(0, c.cover);
    s.cursor = s.preedit.size();
    if (s.pending && s.commits.empty())
      s.selected += c.text;
    if (!s.pending) {
      s.preedit.clear();
      s.selected.clear();
      s.cursor = 0;
      clear_pending_input(s);
    }
  }
  if (finishVMode)
    service_set_mode(s, ServiceMode::Spelling);
  return true;
}
// Caller holds the session mutex; normal replies and callback updates share
// the same snapshot and candidate IDs. Commits are drained exactly once.
static void service_snapshot(ServiceSession &s, json_object *response,
                             size_t candidateOffset = 0) {
  // Wubi can commit the previous four-code word while keeping the fifth key
  // as a new composition. The native PendingInput event owns that remaining
  // spelling; the locally accumulated keys still include the committed code.
  if (s.keyboard == 5 && !s.inVMode() && !s.commits.empty()) {
    s.preedit = s.pendingRaw;
    s.selected.clear();
    s.cursor = s.preedit.size();
  }
  // PendingInput entries can combine letters (e.g. "zh"). Their
  // count is not the number of typed ASCII bytes.
  if (!s.pending && (!s.keyboard || !s.commits.empty())) {
    s.preedit.clear();
    s.selected.clear();
    s.cursor = 0;
    clear_pending_input(s);
  }
  if (!s.inVMode() && s.preedit.empty() && s.selected.empty() && !s.predicting)
    clear_service_candidates(s);
  publish_service_candidates(s);
  wire::put(response, "revision", int64_t(s.revision));
  wire::put(response, "preedit", s.selected + s.preedit);
  wire::put(response, "cursor",
            int64_t(s.selected.size() + s.cursor));
  wire::put(response, "editable_begin", int64_t(s.selected.size()));
  if (s.pendingRaw == s.selected + s.preedit) {
    wire::put(response, "display_preedit", s.displayPreedit);
    wire::put(response, "display_cursor", int64_t(s.displayCursor));
    auto *stops = json_object_new_array();
    for (auto stop : s.cursorStops)
      json_object_array_add(stops, json_object_new_int64(stop));
    json_object_object_add(response, "cursor_stops", stops);
  }
  // The native iterator belongs to the callback. Retain its snapshot, but
  // send only a small window over the wire; a batch is not the end of input.
  candidateOffset = s.extendedCandidates
                        ? std::min(candidateOffset, s.candidates.size()) : 0;
  auto *array = json_object_new_array();
  auto *cloud = json_object_new_array();
  size_t next = candidateOffset;
  size_t bytes = 0;
  while (next < s.candidates.size() &&
         next - candidateOffset < kLegacyCandidateLimit) {
    const auto &candidate = s.candidates[next];
    if (s.extendedCandidates && next != candidateOffset &&
        bytes + candidate.text.size() > 65536)
      break;
    bytes += candidate.text.size();
    json_object_array_add(array, json_object_new_string_len(
        candidate.text.data(), candidate.text.size()));
    json_object_array_add(cloud, json_object_new_boolean(candidate.cloud));
    ++next;
  }
  json_object_object_add(response, "candidates", array);
  json_object_object_add(response, "cloud", cloud);
  if (s.extendedCandidates) {
    wire::put(response, "candidate_offset", int64_t(candidateOffset));
    wire::put(response, "candidate_total", int64_t(s.candidates.size()));
  }
  array = json_object_new_array();
  // A native operation may emit a selected word and its punctuation
  // separately. They form one insertion: some Wayland clients only retain
  // the final CommitString before their next text-input done event.
  std::string committedText;
  for (auto &c : s.commits)
    committedText += c;
  if (!s.commits.empty())
    json_object_array_add(
        array,
        json_object_new_string_len(committedText.data(), committedText.size()));
  json_object_object_add(response, "commits", array);
  if (!s.commits.empty()) {
    wire::boolean(response, "preserve_spacing", s.preserveCommitSpacing);
    s.preserveCommitSpacing = false;
  }
  wire::put(response, "update_id", int64_t(s.update));
  s.sentUpdate = s.update;
  s.commits.clear();
}
void serveInput(const EngineSymbols &symbols, const std::string &workspace,
                DictionaryReady &dictionary, bool (*selectWubi)(unsigned),
                void (*waitForIdle)()) {
  const InputApi api{symbols};
  Hotwords hotwords(symbols, dictionary);
  GroupSyncInfo currentGroup{true, false, {}, 0, 0, 0, 0};
  auto configureGroup = [&](uint64_t id, uint64_t functions, uint64_t phraseVersion) {
    currentGroup = {false, false, {}, id, functions, phraseVersion, 0};
    api.syncGroup(currentGroup);
  };
  auto createSession = [&](unsigned char (&config)[2048]) {
    // 创建会话会改写原版的全局同步配置，包括用户明确关闭所有开关的情形。
    memcpy(config + 0xf8, &currentGroup, sizeof(currentGroup));
    return api.create(config);
  };
  if (api.syncGroup && getenv("WETYPE_NETWORK_LIVE")) {
    const auto groupId =
        strtoull(getenv("WETYPE_GROUP_ID") ? getenv("WETYPE_GROUP_ID") : "0",
                 nullptr, 10);
    const auto functions = strtoull(getenv("WETYPE_GROUP_FUNCTIONS")
                                        ? getenv("WETYPE_GROUP_FUNCTIONS")
                                        : "0",
                                    nullptr, 10);
    const auto phraseVersion = strtoull(getenv("WETYPE_HOTWORD_VERSION")
                                            ? getenv("WETYPE_HOTWORD_VERSION")
                                            : "0",
                                        nullptr, 10);
    if (groupId)
      configureGroup(groupId, functions, phraseVersion);
  }
  // Prime the original engine and QEMU's translation cache while the backend
  // starts. The warm-up session does not enable cloud candidates; real
  // sessions keep their original input, settings and candidate order.
  if (getenv("WETYPE_QEMU_WRAPPED") && api.warmup) {
    ServiceSession warm(api);
    alignas(16) unsigned char config[2048]{};
    config[1] = 1;
    for (unsigned offset : {0x8u, 0x9u, 0xau, 0xbu, 0xcu})
      config[offset] = 1;
    warm.engine = createSession(config);
    if (warm.engine) {
      api.listen(warm.engine, service_listener, &warm);
      api.warmup(warm.engine);
      api.reset(warm.engine);
      api.destroy(warm.engine);
    }
  }
  ServiceTransport transport(workspace);
  std::map<uint64_t, std::unique_ptr<ServiceSession>> sessions;
  printf("{\"event\":\"ready\",\"protocol\":1,\"backend\":\"original-wetype-"
         "native\",\"candidate_updates\":%s}\n",
         transport.supportsUpdates() ? "true" : "false");
  fflush(stdout);
  std::string line;
  int source = 0;
  while (transport.next(line, source)) {
    if (source < 0) {
      for (auto &[client, state] : sessions) {
        auto &s = *state;
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.transport || !s.sequence || s.update == s.sentUpdate)
          continue;
        auto response = wire::object();
        wire::put(response.get(), "event", std::string("update"));
        wire::put(response.get(), "session", int64_t(client));
        wire::put(response.get(), "seq", int64_t(s.sequence));
        wire::put(response.get(), "epoch", int64_t(s.epoch));
        service_snapshot(s, response.get());
        transport.reply(STDIN_FILENO, wire::dump(response.get()));
      }
      continue;
    }
    if (line.size() > 65536)
      _exit(90);
    auto request = wire::parse(line);
    if (!request || !json_object_is_type(request.get(), json_type_object)) {
      if (source == 0)
        _exit(90);
      transport.reply(source, "{\"error\":\"invalid JSON request\"}");
      continue;
    }
    auto op = wire::str(request.get(), "op");
    auto client = wire::number(request.get(), "session");
    auto seq = wire::number(request.get(), "seq");
    auto epoch = wire::number(request.get(), "epoch");
    if (source != 0 && op != "hotword_list" && op != "hotword_set" &&
        op != "group_sync") {
      transport.reply(source,
                      "{\"error\":\"management operation not allowed\"}");
      continue;
    }
    auto response = wire::object();
    wire::put(response.get(), "session", client);
    wire::put(response.get(), "seq", seq);
    wire::put(response.get(), "epoch", epoch);
    if (op == "quit")
      break;
    if (client <= 0 || seq < 0) {
      wire::put(response.get(), "error", std::string("invalid session"));
    } else if (op == "group_sync") {
      const auto group = wire::number(request.get(), "group_id");
      const auto functions = wire::number(request.get(), "func_switch");
      const auto hotwordVersion = wire::number(request.get(), "hotword_version");
      if (!getenv("WETYPE_NETWORK_LIVE") || group < 0 || functions < 0 ||
          hotwordVersion < 0 || (!group && (functions || hotwordVersion))) {
        wire::put(response.get(), "error",
                  std::string("network disabled or invalid device group"));
      } else if (!api.syncGroup) {
        wire::put(response.get(), "error", std::string("group sync unavailable"));
      } else {
        configureGroup(group, functions, hotwordVersion);
        // The native core schedules synchronization asynchronously. This
        // acknowledges the request, not a completed dictionary download.
        wire::boolean(response.get(), "requested", true);
        wire::put(response.get(), "group_id", group);
        wire::put(response.get(), "func_switch", functions);
        wire::put(response.get(), "hotword_version", hotwordVersion);
      }
    } else if (op == "hotword_list" || op == "hotword_set") {
      hotwords.handle(request.get(), response.get(), source != STDIN_FILENO);
    } else if (op == "close") {
      auto it = sessions.find(client);
      if (it != sessions.end()) {
        api.destroy(it->second->engine);
        sessions.erase(it);
      }
    } else {
      std::string restoreInput, restoreSelected;
      size_t restoreCursor = 0;
      uint64_t restoreRevision = 0;
      if (op == "reconfigure") {
        const auto previous = sessions.find(client);
        if (previous != sessions.end()) {
          {
            std::lock_guard<std::mutex> lock(previous->second->mutex);
            restoreInput = previous->second->preedit;
            restoreSelected = previous->second->selected;
            restoreCursor = previous->second->cursor;
            restoreRevision = previous->second->revision + 1;
          }
          api.destroy(previous->second->engine);
          sessions.erase(previous);
        }
      }
      if (!sessions.count(client)) {
        if (sessions.size() >= 64) {
          wire::put(response.get(), "error", std::string("session limit"));
          transport.reply(source, wire::dump(response.get()));
          continue;
        }
        auto state = std::make_unique<ServiceSession>(api);
        state->revision = restoreRevision;
        // Older frontends only understand request replies. Do not drain an
        // asynchronous commit into a pushed message they would discard.
        if (transport.supportsUpdates() &&
            wire::number(request.get(), "candidate_updates", 0))
          state->transport = &transport;
        state->wechatEmoji =
            service_emoticons().ready() &&
            wire::number(request.get(), "emoji_recommend", 1) &&
            wire::number(request.get(), "wechat_emoji", 0);
        alignas(16) unsigned char config[2048]{};
        config[1] = 1;
        if (getenv("WETYPE_NETWORK_LIVE"))
          configure_cloud_session(
              config, wire::number(request.get(), "cloud_candidates", 1));
        uint32_t keyboard =
            wire::number(request.get(), "keyboard", 0) == 5 ? 5 : 0;
        memcpy(config + 4, &keyboard, sizeof(keyboard));
        uint32_t doublePin = std::clamp<int>(
            wire::number(request.get(), "double_scheme", 0), 0, 7);
        memcpy(config + 0x20, &doublePin, sizeof(doublePin));
        // SessionCreator copies config[0x24..0x2a] into
        // WubiSessionV2::InitArgs: mixed pinyin, unique-result and next-code
        // commit are the bytes at 0x24/0x25/0x26. WubiSolution is the byte at
        // 0x28; dictionary registration must select the same scheme.
        uint32_t wubiSolution = std::clamp<int>(
            wire::number(request.get(), "wubi_solution", 0), 0, 2);
        if (keyboard == 5 && !selectWubi(wubiSolution)) {
          wire::put(response.get(), "error",
                    std::string("selected Wubi dictionary is unavailable"));
          transport.reply(source, wire::dump(response.get()));
          continue;
        }
        config[0x24] = wire::number(request.get(), "wubi_pinyin", 0);
        config[0x25] = wire::number(request.get(), "wubi_unique_commit", 0);
        config[0x26] = wire::number(request.get(), "wubi_next_commit", 0);
        config[0x28] = static_cast<unsigned char>(wubiSolution);
        config[0xaf] = wire::number(request.get(), "wubi_wildcard_comment", 0);
        if (wire::number(request.get(), "smart_input", 1)) {
          // InputAugmenter: transpose, neighbouring-key, insertion and skip
          // correction. Offsets are recovered from the original JNI bridge.
          for (unsigned offset : {0x8u, 0x9u, 0xau, 0xbu, 0xcu})
            config[offset] = 1;
        }
        config[0x0d] = wire::number(request.get(), "fuzzy_nl", 0);
        config[0x0e] = wire::number(request.get(), "fuzzy_rl", 0);
        config[0x0f] = wire::number(request.get(), "fuzzy_hf", 0);
        config[0x10] = wire::number(request.get(), "fuzzy_gk", 0);
        config[0x11] = wire::number(request.get(), "fuzzy_an_ang", 0);
        config[0x12] = wire::number(request.get(), "fuzzy_ian_iang", 0);
        config[0x13] = wire::number(request.get(), "fuzzy_uan_uang", 0);
        config[0x14] = wire::number(request.get(), "fuzzy_c_ch", 0);
        config[0x15] = wire::number(request.get(), "fuzzy_s_sh", 0);
        config[0x16] = wire::number(request.get(), "fuzzy_z_zh", 0);
        config[0x17] = wire::number(request.get(), "fuzzy_hui_fei", 0);
        config[0x18] = wire::number(request.get(), "fuzzy_en_eng", 0);
        config[0x19] = wire::number(request.get(), "fuzzy_in_ing", 0);
        config[0x1a] = wire::number(request.get(), "fuzzy_on_ong", 0);
        config[0x1b] = wire::number(request.get(), "fuzzy_huang_wang", 0);
        config[0x1c] = wire::number(request.get(), "fuzzy_un_ong", 0);
        config[0x1d] = wire::number(request.get(), "fuzzy_un_iong", 0);
        config[0x1e] = wire::number(request.get(), "fuzzy_an_ai", 0);
        config[0x1f] = wire::number(request.get(), "fuzzy_eng_ong", 0);
        if (wire::number(request.get(), "emoji_recommend", 1)) {
          config[0x33] = state->wechatEmoji;
          config[0x34] = wire::number(request.get(), "normal_emoji", 1);
          config[0x35] = wire::number(request.get(), "kaomoji", 1);
          config[0x36] = wire::number(request.get(), "large_emoji", 1);
          config[0x39] = wire::number(request.get(), "symbol_emoji", 1);
        }
        // SessionCreator gates construction of VModeV2 on config +0x125.
        // The UI later activates that wrapper with session bool option 0x11.
        config[0x125] = wire::number(request.get(), "v_mode", 1);
        // Calendar::Impl enables the original English date/time aliases.
        config[0x127] = 1;
        *(uint32_t *)(config + 0xb8) =
            wire::number(request.get(), "traditional", 0) ? 1 : 0;
        state->keyboard = keyboard;
        state->engine = createSession(config);
        if (!state->engine)
          _exit(91);
        api.listen(state->engine, service_listener, state.get());
        sessions[client] = std::move(state);
      }
      auto &s = *sessions.at(client);
      s.sequence = seq;
      s.epoch = epoch;
      s.predicting = op == "predict";
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.extendedCandidates = wire::number(request.get(), "extended_candidates", 0);
      }
      if (op == "select" && wire::number(request.get(), "revision", -1) < 0 &&
          wire::number(request.get(), "index") == 0) {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.candidates.empty())
          op = "raw";
      }
      if (op != "poll" && op != "open" && op != "select") {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.published.clear();
      }
      std::string cursorCommit;
      int64_t cursorCommitPosition = -1;
      const bool editing = op == "key" || op == "backspace" || op == "delete" ||
                           op == "move" || op == "reconfigure";
      if (editing && s.mode == ServiceMode::Calendar)
        service_switch_calendar(s, false);
      if (op == "reconfigure") {
        // Recreate using the new settings after preceding key requests have
        // completed. Selected text is final; replay the editable spelling.
        if (!restoreSelected.empty()) {
          std::lock_guard<std::mutex> lock(s.mutex);
          s.commits.push_back(std::move(restoreSelected));
        }
        for (char key : restoreInput)
          service_input_key(s, key);
        s.cursor = std::min(restoreCursor, s.preedit.size());
        if (s.cursor != s.preedit.size())
          api.move(s.engine, uint32_t(s.preedit.size() - s.cursor));
      } else if (op == "predict") {
        auto before = wire::str(request.get(), "before");
        if (before.size() > 4096 || s.pending)
          wire::put(response.get(), "error",
                    std::string("invalid prediction context"));
        else if (api.surround && api.predict) {
          api.surround(s.engine, before.data(), before.size(), "", 0, "", 0, 0);
          api.predict(s.engine);
        } else
          wire::put(response.get(), "error", std::string("prediction unavailable"));
      } else if (op == "vmode") {
        service_set_mode(s, wire::number(request.get(), "enabled", 1)
                                ? ServiceMode::Tools : ServiceMode::Spelling);
      } else if (op == "key") {
        auto key = wire::str(request.get(), "key");
        if (key.size() != 1 || (unsigned char)key[0] < 32 ||
            (unsigned char)key[0] > 126)
          _exit(90);
        if (s.preedit.size() >= 128 || s.selected.size() >= 384)
          wire::put(response.get(), "error", std::string("composition limit"));
        else
          service_input_key(s, key[0]);
      } else if (op == "punctuation") {
        static const std::map<std::string, std::string> map = {
            {",", "，"}, {".", "。"}, {";", "；"}, {":", "："},
            {"?", "？"}, {"!", "！"}, {"'", "'"},  {"/", "、"}};
        auto key = wire::str(request.get(), "key");
        auto it = map.find(key);
        if (key.size() != 1 || (unsigned char)key[0] < 0x20 ||
            (unsigned char)key[0] > 0x7e)
          _exit(90);
        auto mapped = wire::str(request.get(), "mapped");
        if (mapped.size() > 32 || mapped.find('\0') != std::string::npos)
          _exit(90);
        auto pairCursor = wire::number(request.get(), "pair_cursor", -1);
        if (pairCursor < -1 || pairCursor > 32)
          _exit(90);
        if (!s.preedit.empty() || !s.selected.empty())
          service_select(s, 0);
        if (!s.preedit.empty() || !s.selected.empty()) {
          auto raw = s.selected + s.preedit;
          s.api.reset(s.engine);
          std::lock_guard<std::mutex> lock(s.mutex);
          s.commits.push_back(raw);
          clear_service_composition(s);
        }
        if (pairCursor >= 0 && !mapped.empty()) {
          cursorCommit = mapped;
          cursorCommitPosition = pairCursor;
        } else {
          std::lock_guard<std::mutex> lock(s.mutex);
          s.commits.push_back(
              !mapped.empty()
                  ? mapped
                  : (it != map.end() && wire::number(request.get(),
                                                     "chinese_punctuation", 1)
                         ? it->second
                         : key));
        }
      } else if (op == "backspace") {
        const bool selectedPinyin =
            !s.selected.empty() && !s.keyboard && !s.inVMode();
        s.cursor = std::min(s.cursor, s.preedit.size());
        if (selectedPinyin)
          service_drop_last(s, true);
        else if (s.cursor) {
          s.preedit.erase(--s.cursor, 1);
          service_drop_last(s, false);
        }
      } else if (op == "move") {
        auto position = wire::number(request.get(), "cursor", -1);
        if (position < int64_t(s.selected.size()) ||
            size_t(position) > s.selected.size() + s.preedit.size())
          wire::put(response.get(), "error", std::string("invalid cursor"));
        else {
          s.cursor = size_t(position) - s.selected.size();
          api.move(s.engine, uint32_t(s.preedit.size() - s.cursor));
        }
      } else if (op == "delete") {
        s.cursor = std::min(s.cursor, s.preedit.size());
        if (s.cursor < s.preedit.size()) {
          const bool selectedPinyin =
              !s.selected.empty() && !s.keyboard && !s.inVMode();
          api.move(s.engine, uint32_t(s.preedit.size() - s.cursor - 1));
          service_drop_last(s, selectedPinyin);
          if (!selectedPinyin) {
            s.preedit.erase(s.cursor, 1);
            api.move(s.engine, uint32_t(s.preedit.size() - s.cursor));
          }
        }
      } else if (op == "select") {
        auto expected = wire::number(request.get(), "revision", -1);
        if (!service_select(s, wire::number(request.get(), "index"), expected))
          wire::put(response.get(), "error", std::string("stale candidate"));
      } else if (op == "reset" || op == "raw") {
        auto raw = s.selected + s.preedit;
        const bool wasVMode = s.inVMode();
        service_set_mode(s, ServiceMode::Spelling);
        std::lock_guard<std::mutex> lock(s.mutex);
        s.preserveCommitSpacing = op == "raw" && wasVMode;
        if (op == "raw" && !raw.empty())
          s.commits.push_back(raw);
      } else if (op != "open" && op != "poll")
        wire::put(response.get(), "error", std::string("unknown operation"));
      if (editing && wire::number(request.get(), "v_calendar") &&
          service_calendar_code(s))
        service_switch_calendar(s, true);
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        const auto offset = op == "poll" &&
                                    wire::number(request.get(), "revision", -1) ==
                                        int64_t(s.revision)
                                ? std::max<int64_t>(0, wire::number(request.get(), "index"))
                                : 0;
        service_snapshot(s, response.get(), size_t(offset));
        if (!cursorCommit.empty()) {
          wire::put(response.get(), "cursor_commit", cursorCommit);
          wire::put(response.get(), "cursor_commit_position",
                    cursorCommitPosition);
        }
      }
    }
    transport.reply(source, wire::dump(response.get()));
  }
  for (auto &[client, s] : sessions)
    api.destroy(s->engine);
  waitForIdle();
  api.finalize();
}
} // namespace wetype::host
