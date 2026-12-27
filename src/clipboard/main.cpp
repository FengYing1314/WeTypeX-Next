#include "wayland_clipboard.hpp"
#include <QBuffer>
#include <QMimeData>
#include <QClipboard>
#include <QCoreApplication>
#include <sysexits.h>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QTimer>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <sys/prctl.h>
#include <unistd.h>
#include <wayland-client.h>

static int clipboardProtocols() {
  auto *display = wl_display_connect(nullptr);
  if (!display)
    return 2;
  struct Protocols {
    bool wlr = false;
    bool ext = false;
  } protocols;
  auto *registry = wl_display_get_registry(display);
  static const wl_registry_listener listener{
      [](void *data, wl_registry *, uint32_t, const char *name, uint32_t) {
        auto &protocols = *static_cast<Protocols *>(data);
        if (std::strcmp(name, "zwlr_data_control_manager_v1") == 0)
          protocols.wlr = true;
        if (std::strcmp(name, "ext_data_control_manager_v1") == 0)
          protocols.ext = true;
      },
      [](void *, wl_registry *, uint32_t) {}};
  wl_registry_add_listener(registry, &listener, &protocols);
  const bool ready = wl_display_roundtrip(display) >= 0;
  wl_registry_destroy(registry);
  wl_display_disconnect(display);
  if (!ready)
    return 2;
  if (protocols.wlr)
    std::puts("zwlr_data_control_manager_v1");
  if (protocols.ext)
    std::puts("ext_data_control_manager_v1");
  return 0;
}

static QImage decodeClipboardImage(const QByteArray &bytes) {
  QBuffer source;
  source.setData(bytes);
  source.open(QIODevice::ReadOnly);
  QImageReader reader(&source);
  const auto size = reader.size();
  // Bound decoded pixels before allocating, including with Qt 5.
  constexpr qint64 MaxPixels = 32 * 1024 * 1024;
  if (size.isEmpty() || qint64(size.width()) * size.height() > MaxPixels)
    return {};
  return reader.read();
}

#ifdef WETYPE_DATA_CONTROL
static bool validClipboardData(const QByteArray &bytes, bool image) {
  if (bytes.isEmpty())
    return false;
  if (image)
    return bytes.startsWith("\x89PNG\r\n\x1a\n") && !decodeClipboardImage(bytes).isNull();
  return !bytes.contains('\0') &&
         QString::fromUtf8(bytes.constData(), bytes.size()).toUtf8() == bytes;
}

static int readSelection() {
  QByteArray kind, payload;
  const auto result = readWaylandClipboard(kind, payload);
  if (result != ClipboardResult::Ok)
    return int(result);
  if (!validClipboardData(payload, kind == "image"))
    return int(ClipboardResult::Error);
  QFile output;
  kind.append('\n');
  return output.open(stdout, QIODevice::WriteOnly) &&
                 output.write(kind) == kind.size() &&
                 output.write(payload) == payload.size() && output.flush()
             ? 0 : int(ClipboardResult::Error);
}

static int copySelection(int argc, char **argv) {
  bool image = false, notify = false, verify = false;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--image"))
      image = true;
    else if (!std::strcmp(argv[i], "--notify-ready"))
      notify = true;
    else if (!std::strcmp(argv[i], "--verify"))
      verify = true;
    else
      return int(ClipboardResult::Error);
  }
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly))
    return int(ClipboardResult::Error);
  QByteArray expected;
  if (verify) {
    expected = input.readLine(96);
    if (!expected.endsWith('\n') || expected.size() < 66)
      return int(ClipboardResult::Error);
    expected.chop(1);
  }
  const int limit = image ? 8388608 : 65536;
  const auto payload = input.read(limit + 1);
  if (input.error() != QFile::NoError || payload.size() > limit ||
      !validClipboardData(payload, image))
    return int(ClipboardResult::Error);
  return int(copyWaylandClipboard(payload, image, expected, notify));
}
#endif

// 只有确认内容无效时返回 EX_DATAERR。其他错误保留远端游标供下次重试。
static int normalizeImage() {
  constexpr int limit = 8 * 1024 * 1024;
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly))
    return EX_IOERR;
  const auto data = input.read(limit + 1);
  if (input.error() != QFile::NoError)
    return EX_IOERR;
  if (data.isEmpty() || data.size() > limit)
    return EX_DATAERR;
  const auto image = decodeClipboardImage(data);
  if (image.isNull())
    return EX_DATAERR;
  QBuffer output;
  if (!output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG"))
    return EX_IOERR;
  if (output.data().size() > limit)
    return EX_DATAERR;
  QFile stream;
  if (!stream.open(stdout, QIODevice::WriteOnly) ||
      stream.write(output.data()) != output.data().size() || !stream.flush())
    return EX_IOERR;
  return 0;
}

int main(int argc, char **argv) {
  qunsetenv("WAYLAND_SOCKET");
  // Query only the registry, before Qt can initialize a clipboard or surface.
  if (argc == 2 && std::strcmp(argv[1], "--wayland-clipboard-protocols") == 0)
    return clipboardProtocols();
#ifdef WETYPE_DATA_CONTROL
  if (argc == 2 && !std::strcmp(argv[1], "--wayland-read"))
    return readSelection();
  if (argc >= 2 && !std::strcmp(argv[1], "--wayland-copy"))
    return copySelection(argc, argv);
#else
  if (argc >= 2 && (!std::strcmp(argv[1], "--wayland-read") ||
                    !std::strcmp(argv[1], "--wayland-copy")))
    return int(ClipboardResult::Unavailable);
#endif
  if (argc == 2 && !std::strcmp(argv[1], "--normalize-image")) {
    QCoreApplication app(argc, argv);
    return normalizeImage();
  }
  QGuiApplication app(argc, argv);
  const QStringList arguments = app.arguments();
  if (arguments.contains("--read-text")) {
    int result = 1;
    QTimer::singleShot(100, &app, [&] {
      const QByteArray text = QGuiApplication::clipboard()->text().toUtf8();
      QFile output;
      if (!text.isEmpty() && text.size() <= 65536 &&
          output.open(stdout, QIODevice::WriteOnly) &&
          output.write(text) == text.size())
        result = 0;
      else if (!text.isEmpty() ||
               (QGuiApplication::clipboard()->mimeData() &&
                !QGuiApplication::clipboard()->mimeData()->formats().isEmpty()))
        result = 2;
      app.exit();
    });
    app.exec();
    return result;
  }
  if (arguments.contains("--read-image")) {
    int result = 1;
    QTimer::singleShot(100, &app, [&] {
      const QImage image = QGuiApplication::clipboard()->image();
      if (!image.isNull()) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QFile output;
        if (image.save(&buffer, "PNG") && png.size() <= 8388608 &&
            output.open(stdout, QIODevice::WriteOnly) &&
            output.write(png) == png.size())
          result = 0;
        else
          result = 2;
      }
      app.exit();
    });
    app.exec();
    return result;
  }
  QFile input;
  if (!input.open(stdin, QIODevice::ReadOnly))
    return 2;
  const int limit = arguments.contains("--image") ? 8388608 : 65536;
  const QByteArray bytes = input.read(limit + 1);
  if (bytes.isEmpty() || bytes.size() > limit)
    return 2;
  if (arguments.contains("--image")) {
    const QImage image = decodeClipboardImage(bytes);
    if (image.isNull())
      return 2;
    QGuiApplication::clipboard()->setImage(image, QClipboard::Clipboard);
  } else {
    auto text = QString::fromUtf8(bytes);
    QGuiApplication::clipboard()->setText(text, QClipboard::Clipboard);
  }
  // X11 selections are owned by a client. Keep this tiny process alive long
  // enough for a clipboard manager or the target application to request it.
  if (arguments.contains("--notify-ready")) {
    // A managed owner outlives the old one-minute CLI timeout, but stops
    // when its daemon exits or another application replaces the selection.
    const pid_t parent = getppid();
    if (parent == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) < 0 ||
        getppid() != parent)
      return 2;
    QObject::connect(QGuiApplication::clipboard(), &QClipboard::changed, &app,
                     [&app](QClipboard::Mode mode) {
                       if (mode == QClipboard::Clipboard &&
                           !QGuiApplication::clipboard()->ownsClipboard())
                         app.quit();
                     });
    std::puts("ready");
    std::fflush(stdout);
  } else
    QTimer::singleShot(60000, &app, &QCoreApplication::quit);
  return app.exec();
}
