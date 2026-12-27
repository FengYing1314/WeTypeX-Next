#include "wayland_clipboard.hpp"

extern "C" {
#include "ext-data-control-v1.h"
#include "wlr-data-control-unstable-v1.h"
}

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QList>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <wayland-client.h>

namespace {
using Result = ClipboardResult;

struct Ext {
  using Manager = ext_data_control_manager_v1;
  static constexpr auto interface = &ext_data_control_manager_v1_interface;
  static constexpr auto destroyManager = ext_data_control_manager_v1_destroy;
  using Device = ext_data_control_device_v1;
  using DeviceListener = ext_data_control_device_v1_listener;
  static constexpr auto listenDevice = ext_data_control_device_v1_add_listener;
  static constexpr auto destroyDevice = ext_data_control_device_v1_destroy;
  using Source = ext_data_control_source_v1;
  using SourceListener = ext_data_control_source_v1_listener;
  static constexpr auto listenSource = ext_data_control_source_v1_add_listener;
  static constexpr auto destroySource = ext_data_control_source_v1_destroy;
  using Offer = ext_data_control_offer_v1;
  using OfferListener = ext_data_control_offer_v1_listener;
  static constexpr auto listenOffer = ext_data_control_offer_v1_add_listener;
  static constexpr auto destroyOffer = ext_data_control_offer_v1_destroy;
  static constexpr auto getDevice = ext_data_control_manager_v1_get_data_device;
  static constexpr auto createSource = ext_data_control_manager_v1_create_data_source;
  static constexpr auto setSelection = ext_data_control_device_v1_set_selection;
  static constexpr auto receive = ext_data_control_offer_v1_receive;
  static constexpr auto offer = ext_data_control_source_v1_offer;
};

struct Wlr {
  using Manager = zwlr_data_control_manager_v1;
  static constexpr auto interface = &zwlr_data_control_manager_v1_interface;
  static constexpr auto destroyManager = zwlr_data_control_manager_v1_destroy;
  using Device = zwlr_data_control_device_v1;
  using DeviceListener = zwlr_data_control_device_v1_listener;
  static constexpr auto listenDevice = zwlr_data_control_device_v1_add_listener;
  static constexpr auto destroyDevice = zwlr_data_control_device_v1_destroy;
  using Source = zwlr_data_control_source_v1;
  using SourceListener = zwlr_data_control_source_v1_listener;
  static constexpr auto listenSource = zwlr_data_control_source_v1_add_listener;
  static constexpr auto destroySource = zwlr_data_control_source_v1_destroy;
  using Offer = zwlr_data_control_offer_v1;
  using OfferListener = zwlr_data_control_offer_v1_listener;
  static constexpr auto listenOffer = zwlr_data_control_offer_v1_add_listener;
  static constexpr auto destroyOffer = zwlr_data_control_offer_v1_destroy;
  static constexpr auto getDevice = zwlr_data_control_manager_v1_get_data_device;
  static constexpr auto createSource = zwlr_data_control_manager_v1_create_data_source;
  static constexpr auto setSelection = zwlr_data_control_device_v1_set_selection;
  static constexpr auto receive = zwlr_data_control_offer_v1_receive;
  static constexpr auto offer = zwlr_data_control_source_v1_offer;
};

// 一个进程只处理一次读取或一次所有权交接，不建立可见窗口。
template <class T> class Session {
  using Device = typename T::Device;
  using Offer = typename T::Offer;
  using Source = typename T::Source;
  wl_display *display_ = nullptr;
  wl_registry *registry_ = nullptr;
  wl_seat *seat_ = nullptr;
  typename T::Manager *manager_ = nullptr;
  Device *device_ = nullptr;
  Source *source_ = nullptr;
  Offer *selected_ = nullptr;
  std::map<Offer *, QList<QByteArray>> offers_;
  bool received_ = false, changed_ = false, finished_ = false;
  QByteArray content_;

  static void registryGlobal(void *data, wl_registry *registry, uint32_t name,
                             const char *interface, uint32_t) {
    auto *self = static_cast<Session *>(data);
    if (!self->seat_ && !std::strcmp(interface, wl_seat_interface.name))
      self->seat_ = static_cast<wl_seat *>(
          wl_registry_bind(registry, name, &wl_seat_interface, 1));
    if (!self->manager_ && !std::strcmp(interface, T::interface->name))
      self->manager_ = static_cast<typename T::Manager *>(
          wl_registry_bind(registry, name, T::interface, 1));
  }

  static void offer(void *data, Device *, Offer *item) {
    auto *self = static_cast<Session *>(data);
    if (self->source_) {
      T::destroyOffer(item);
      return;
    }
    static const typename T::OfferListener listener{
        [](void *data, Offer *item, const char *type) {
          auto &types = static_cast<Session *>(data)->offers_[item];
          if (type && types.size() < 256)
            types.append(QByteArray(type));
        }};
    self->offers_[item];
    T::listenOffer(item, &listener, self);
  }

  static void selection(void *data, Device *, Offer *item) {
    auto *self = static_cast<Session *>(data);
    self->changed_ = self->received_;
    self->received_ = true;
    self->selected_ = item;
  }

  static void send(void *data, Source *, const char *, int fd) {
    const auto &bytes = static_cast<Session *>(data)->content_;
    // 请求方没有继续读取时，不能让剪贴板所有者一直阻塞。
    QDeadlineTimer deadline(3000);
    int offset = 0;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) >= 0) {
      while (offset < bytes.size() && !deadline.hasExpired()) {
        const auto n = ::write(fd, bytes.constData() + offset, bytes.size() - offset);
        if (n > 0)
          offset += int(n);
        else if (n < 0 && errno == EAGAIN) {
          pollfd out{fd, POLLOUT, 0};
          if (poll(&out, 1, int(deadline.remainingTime())) <= 0)
            break;
        } else if (n == 0 || errno != EINTR)
          break;
      }
    }
    close(fd);
  }

  Result receive(const QByteArray &mime, int limit, QByteArray &payload) {
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) < 0)
      return Result::Error;
    T::receive(selected_, mime.constData(), pipefd[1]);
    close(pipefd[1]);
    payload.clear();
    QDeadlineTimer deadline(3000);
    bool complete = false;
    while (!changed_ && !finished_ && !deadline.hasExpired()) {
      if (wl_display_flush(display_) < 0 && errno != EAGAIN)
        break;
      pollfd fds[] = {{wl_display_get_fd(display_), POLLIN, 0}, {pipefd[0], POLLIN, 0}};
      const auto ready = poll(fds, 2, int(deadline.remainingTime()));
      if (ready < 0 && errno == EINTR)
        continue;
      if (ready <= 0)
        break;
      if (fds[0].revents && wl_display_dispatch(display_) < 0)
        break;
      if (!fds[1].revents)
        continue;
      char buffer[16384];
      const auto n = ::read(pipefd[0], buffer, sizeof(buffer));
      if (n < 0 && errno == EINTR)
        continue;
      if (!n) {
        complete = true;
        break;
      }
      if (n < 0 || payload.size() + n > limit)
        break;
      payload.append(buffer, int(n));
    }
    close(pipefd[0]);
    // 只有明确的 null selection 表示空。中途换主、超限及读取失败均不能授权覆盖。
    if (!complete || payload.isEmpty() || wl_display_roundtrip(display_) < 0 ||
        changed_ || finished_)
      return Result::Error;
    return Result::Ok;
  }

public:
  ~Session() {
    for (const auto &item : offers_)
      T::destroyOffer(item.first);
    if (source_)
      T::destroySource(source_);
    if (device_)
      T::destroyDevice(device_);
    if (manager_)
      T::destroyManager(manager_);
    if (seat_)
      wl_seat_destroy(seat_);
    if (registry_)
      wl_registry_destroy(registry_);
    if (display_)
      wl_display_disconnect(display_);
  }

  Result connect() {
    display_ = wl_display_connect(nullptr);
    if (!display_ || !(registry_ = wl_display_get_registry(display_)))
      return Result::Error;
    static const wl_registry_listener registryListener{
        registryGlobal, [](void *, wl_registry *, uint32_t) {}};
    wl_registry_add_listener(registry_, &registryListener, this);
    if (wl_display_roundtrip(display_) < 0)
      return Result::Error;
    if (!manager_ || !seat_)
      return Result::Unavailable;
    device_ = T::getDevice(manager_, seat_);
    if (!device_)
      return Result::Error;
    static const typename T::DeviceListener deviceListener{
        offer, selection,
        [](void *data, Device *) { static_cast<Session *>(data)->finished_ = true; },
        [](void *, Device *, Offer *) {}};
    T::listenDevice(device_, &deviceListener, this);
    if (wl_display_roundtrip(display_) < 0 || !received_ || finished_ || changed_)
      return Result::Error;
    return Result::Ok;
  }

  Result read(QByteArray &kind, QByteArray &payload) {
    if (!selected_) {
      kind = "empty";
      payload.clear();
      return Result::Empty;
    }
    const auto &types = offers_[selected_];
    for (auto preferred : {"image/png", "text/plain;charset=utf-8",
                           "utf8_string", "text/plain"}) {
      for (const auto &mime : types) {
        if (mime.toLower() != preferred)
          continue;
        const bool image = mime.toLower() == "image/png";
        kind = image ? "image" : "text";
        return receive(mime, image ? 8 * 1024 * 1024 : 16384, payload);
      }
    }
    return Result::Error;
  }

  Result copy(const QByteArray &payload, bool image, const QByteArray &expected,
              bool notifyReady) {
    if (!expected.isEmpty()) {
      QByteArray kind, current;
      const auto result = read(kind, current);
      if (result != Result::Empty && result != Result::Ok)
        return Result::Error;
      const auto digest = QCryptographicHash::hash(current, QCryptographicHash::Sha256);
      if (kind + ' ' + digest.toHex() != expected)
        return Result::Error;
    }
    content_ = payload;
    source_ = T::createSource(manager_);
    if (!source_)
      return Result::Error;
    static const typename T::SourceListener listener{
        send, [](void *data, Source *) { static_cast<Session *>(data)->finished_ = true; }};
    T::listenSource(source_, &listener, this);
    if (image) {
      T::offer(source_, "image/png");
    } else {
      T::offer(source_, "text/plain;charset=utf-8");
      T::offer(source_, "UTF8_STRING");
      T::offer(source_, "text/plain");
    }
    T::setSelection(device_, source_);
    if (wl_display_roundtrip(display_) < 0 || finished_)
      return Result::Error;
    if (notifyReady) {
      if (std::fputs("ready\n", stdout) < 0 || std::fflush(stdout))
        return Result::Error;
    } else {
      alarm(60);
    }
    while (!finished_ && wl_display_dispatch(display_) >= 0) {}
    return Result::Ok;
  }
};

template <typename Action> Result withSelection(Action action) {
  Session<Ext> ext;
  auto result = ext.connect();
  if (result == Result::Ok)
    return action(ext);
  if (result != Result::Unavailable)
    return result;
  Session<Wlr> wlr;
  result = wlr.connect();
  return result == Result::Ok ? action(wlr) : result;
}
} // namespace

ClipboardResult readWaylandClipboard(QByteArray &kind, QByteArray &payload) {
  return withSelection([&](auto &session) { return session.read(kind, payload); });
}

ClipboardResult copyWaylandClipboard(const QByteArray &payload, bool image,
                                     const QByteArray &expected, bool notifyReady) {
  if (notifyReady) {
    const pid_t parent = getppid();
    if (parent == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 || getppid() != parent)
      return Result::Error;
  }
  std::signal(SIGPIPE, SIG_IGN);
  return withSelection([&](auto &session) {
    return session.copy(payload, image, expected, notifyReady);
  });
}
