#include "common/layer_shell.hpp"
#include "common/qt_helpers.hpp"
#include <QApplication>
#include <QCursor>
#include <QWidget>
#include <QElapsedTimer>
#include <QPainter>
#include <QScreen>
#include <QSocketNotifier>
#include <QTimer>
#include <algorithm>
#include <array>
#include <unistd.h>

class VoiceOverlay final : public QWidget {
  QByteArray phase_;
  QString preview_;
  QElapsedTimer elapsed_;
  QTimer timer_;
  std::array<int, 16> levels_{};
  bool meter_ = false;

public:
  VoiceOverlay()
      : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint |
                             Qt::WindowStaysOnTopHint |
                             Qt::WindowDoesNotAcceptFocus |
                             Qt::WindowTransparentForInput) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    setFixedSize(246, 48);
    connect(&timer_, &QTimer::timeout, this, [this] { update(); });
  }

  void receive(const QByteArray &line) {
    if (line == "hide") {
      timer_.stop();
      hide();
      return;
    }
    const auto parts = line.split('\t');
    if (parts.size() != 3 || (parts[0] != "level" && parts[0] != "show"))
      return;
    phase_ = parts[1];
    meter_ = parts[0] == "level";
    if (meter_) {
      if (!isVisible()) {
        elapsed_.start();
        timer_.start(250);
      }
      if (phase_ == "recording") {
        std::rotate(levels_.begin(), levels_.begin() + 1, levels_.end());
        levels_.back() = std::clamp(parts[2].toInt(), 0, 100);
      }
    } else {
      // 桌面快捷键仍使用原有的 show 协议，普通语音只接收状态和音量。
      preview_ = QString::fromUtf8(parts[2]);
      if (preview_.isEmpty())
        preview_ = phase_ == "polishing" ? "正在整理…"
                   : phase_ == "recognizing" ? "正在识别…" : "正在聆听…";
      preview_ = fontMetrics().elidedText(preview_, Qt::ElideRight, 410);
      setFixedSize(qBound(120, fontMetrics().horizontalAdvance(preview_) + 40, 450), 40);
    }
    if (!isVisible() && !wetype::waylandSession()) {
      auto *screen = QGuiApplication::screenAt(QCursor::pos());
      const auto area = (screen ? screen : QGuiApplication::primaryScreen())->availableGeometry();
      move(area.center().x() - width() / 2, area.bottom() - height() - 48);
    }
    show();
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(27, 29, 31, 242));
    p.drawRoundedRect(rect(), 20, 20);
    p.setPen(Qt::white);
    if (!meter_) {
      p.drawText(rect(), Qt::AlignCenter, preview_);
      return;
    }
    const bool recording = phase_ == "recording";
    const auto seconds = elapsed_.elapsed() / 1000;
    QString label = recording ? QString("录音中  %1:%2")
                                    .arg(seconds / 60, 2, 10, QChar('0'))
                                    .arg(seconds % 60, 2, 10, QChar('0'))
                    : phase_ == "polishing" ? "正在整理" : "正在识别";
    if (!recording)
      label += QString(1 + (elapsed_.elapsed() / 350) % 3, QChar('.'));
    p.drawText(rect().adjusted(20, 0, -106, 0), Qt::AlignVCenter | Qt::AlignLeft,
               label);
    p.setPen(Qt::NoPen);
    for (size_t i = 0; i < levels_.size(); ++i) {
      const int h = 3 + levels_[i] * 24 / 100;
      p.setBrush(recording ? QColor("#24d699") : QColor("#9ca7a4"));
      p.drawRoundedRect(QRect(150 + 5 * int(i), (height() - h) / 2, 3, h), 1, 1);
    }
  }
};

int main(int argc, char **argv) {
  qunsetenv("WAYLAND_SOCKET");
  const bool layerShell = wetype::prepareLayerShell();
  if (wetype::waylandSession() && !layerShell)
    return 69;
  wetype::initializeHighDpi();
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  VoiceOverlay pill;
#ifdef WETYPE_LAYER_SHELL
  if (layerShell && app.platformName().startsWith("wayland")) {
    pill.winId();
    auto *layer = LayerShellQt::Window::get(pill.windowHandle());
    if (!layer)
      return 69;
    layer->setLayer(LayerShellQt::Window::LayerOverlay);
    layer->setAnchors(LayerShellQt::Window::AnchorBottom);
    layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
    layer->setExclusiveZone(0);
    layer->setMargins(QMargins(0, 0, 0, 48));
  }
#endif
  QByteArray pending;
  QSocketNotifier input(STDIN_FILENO, QSocketNotifier::Read, &app);
  QObject::connect(&input, &QSocketNotifier::activated, &app, [&] {
    char chunk[4096];
    const auto count = read(STDIN_FILENO, chunk, sizeof(chunk));
    if (count <= 0) {
      app.quit();
      return;
    }
    pending.append(chunk, int(count));
    while (true) {
      const auto end = pending.indexOf('\n');
      if (end < 0)
        break;
      pill.receive(pending.left(end));
      pending.remove(0, end + 1);
    }
    if (pending.size() > 4096)
      app.quit();
  });
  return app.exec();
}
