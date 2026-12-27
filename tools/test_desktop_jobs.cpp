#include "../src/settings/voice_models.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <csignal>
#include <cstdio>
#include <stdexcept>

namespace {
void check(bool valid, const char *message) {
  if (!valid)
    throw std::runtime_error(message);
}

template <class Predicate> void waitFor(Predicate ready, int timeout = 4500) {
  QElapsedTimer timer;
  timer.start();
  while (!ready()) {
    check(timer.elapsed() < timeout, "等待离屏界面超时");
    QCoreApplication::processEvents();
    QThread::msleep(5);
  }
}

int modelTool(const char *action) {
  if (QString::fromLatin1(action) == "status") {
    std::puts(
        R"({"ok":true,"version":"test","ready":false,"supported":true,"removable":false,"downloaded_bytes":0,"runtime_downloaded_bytes":1024,"license":"fixture-license","source":"fixture-source","size":123000000})");
    return 0;
  }
  if (QString::fromLatin1(action) != "install")
    return 2;
  const bool second = QFile::exists("installed-once");
  if (second)
    std::signal(SIGTERM, SIG_IGN);
  QFile flag(second ? "second-started" : "installed-once");
  if (!flag.open(QIODevice::WriteOnly))
    return 3;
  flag.close();
  for (;;)
    pause();
}

void repeatedProcess() {
  QProcess process;
  QList<int> outcomes;
  wetype::onProcessDone(
      &process, &process,
      [&](int code, QProcess::ExitStatus) { outcomes.append(code); });
  for (int code : {0, 0, 9, -1, 0}) {
    const auto expected = outcomes.size() + 1;
    process.start(code == -1 ? "/nonexistent/command"
                             : QCoreApplication::applicationFilePath(),
                  {"exit", QString::number(code)});
    waitFor([&] { return outcomes.size() >= expected; });
    check(outcomes.size() == expected && outcomes.last() == code,
          "进程结束回调必须逐次交付");
  }
}

void modelPanel() {
  settings_ui::OfflineVoiceModelPanel panel(
      QCoreApplication::applicationFilePath());
  panel.show();
  auto *selector = panel.modelSelector();
  selector->setCurrentIndex(selector->findData("qwen3"));
  auto *operation = panel.findChild<QProcess *>("modelOperation");
  QPushButton *download = nullptr;
  for (auto *button : panel.findChildren<QPushButton *>())
    if (button->text() == "下载模型")
      download = button;
  check(download && operation, "模型下载控件");
  waitFor([&] { return download->isEnabled(); });
  check(download->text() == "下载模型", "共享进度不是本模型进度");
  bool consent = false;
  QTimer::singleShot(0, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    for (auto *label : dialog->findChildren<QLabel *>()) {
      auto text = label->text();
      if (text.contains("fixture-license") && text.contains("fixture-source") &&
          text.contains("123 MB"))
        consent = true;
    }
    dialog->accept();
  });
  download->click();
  check(consent, "下载前确认大小、来源和许可");
  waitFor([] { return QFile::exists("installed-once"); });
  download->click();
  waitFor([&] {
    return operation->state() == QProcess::NotRunning && download->isEnabled();
  });
  download->click();
  waitFor([] { return QFile::exists("second-started"); });
  QElapsedTimer timer;
  timer.start();
  waitFor([&] { return timer.elapsed() >= 2800; });
  check(operation->state() == QProcess::Running, "取消旧任务不能终止新任务");
  download->click();
  waitFor(
      [&] {
        return operation->state() == QProcess::NotRunning &&
               download->isEnabled();
      },
      6000);
  check(operation->exitStatus() == QProcess::CrashExit,
        "无响应的本轮操作应被强制结束");
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "exit")
    return std::atoi(argv[2]);
  if (argc > 2 && QString::fromLocal8Bit(argv[1]) == "model")
    return modelTool(argv[2]);

  QTemporaryDir temp;
  check(temp.isValid() && QDir::setCurrent(temp.path()), "临时用户目录");
  qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
  qputenv("XDG_DATA_HOME", temp.path().toUtf8());
  qputenv("HOME", temp.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
  QApplication app(argc, argv);
  QDir().mkpath("fcitx5");
  QFile config("fcitx5/wetypex.json");
  check(config.open(QFile::WriteOnly) && config.write("{}") == 2, "临时偏好");
  config.close();
  repeatedProcess();
  modelPanel();
}
