#include "../src/backend/hotwords.hpp"
#include "../src/settings/microphones.hpp"
#include "../src/settings/phrase_panel.hpp"
#include <QApplication>
#include <QLocalServer>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}
template <class Predicate> void waitFor(Predicate ready) {
  QElapsedTimer timer;
  timer.start();
  while (!ready()) {
    check(timer.elapsed() < 6000, "等待界面或临时服务超时");
    QApplication::processEvents();
    QThread::msleep(3);
  }
}

int temporaryBackend() {
  QThread::msleep(200);
  std::cout << "{\"event\":\"ready\"}" << std::endl;
  std::string line;
  if (!std::getline(std::cin, line))
    return 1;
  std::cout << R"({"hotwords":[{"id":"one","key":"cs","words":"测试"}]})"
            << std::endl;
  return std::getline(std::cin, line) && line.find("quit") != std::string::npos
             ? 0
             : 1;
}

int edits = 0;
bool save(wetype::host::HotWord) {
  ++edits;
  return true;
}
void list(decltype(&wetype::host::collectHotword), void *) {}

void dictionaryReadiness() {
  wetype::host::DictionaryReady loaded;
  auto fields =
      wire::parse(R"({"op":"hotword_set","words":"测试","key":"cs"})");
  auto reply = wire::object();
  wetype::host::Hotwords missing({}, loaded);
  missing.handle(fields.get(), reply.get(), true);
  check(wire::get(reply.get(), "error"), "缺少原版符号应明确返回错误");
  wetype::host::Hotwords words(
      {{"_wxime_set_user_hot_word", reinterpret_cast<uintptr_t>(save)},
       {"_wxime_get_user_hot_word", reinterpret_cast<uintptr_t>(list)}},
      loaded);
  loaded.observe("unrelated");
  reply = wire::object();
  words.handle(fields.get(), reply.get(), true);
  check(!edits && wire::number(reply.get(), "loading") &&
            !wire::get(reply.get(), "hotwords"),
        "加载时不可写入也不能返回空表");
  loaded.observe("User hot word loaded");
  reply = wire::object();
  words.handle(fields.get(), reply.get(), true);
  check(edits == 1 && wire::get(reply.get(), "hotwords"), "就绪后才可以写入");
}

void controlSocket(const QString &path) {
  QDir().mkpath(path);
  qputenv("WETYPE_STATE_DIR", QFile::encodeName(path));
  int dir = open(QFile::encodeName(path).constData(), O_DIRECTORY | O_RDONLY);
  QLocalServer server;
  check(dir >= 0 &&
            server.listen(QString("/proc/self/fd/%1/control.sock").arg(dir)),
        "监听模拟服务");
  int calls = 0;
  QObject::connect(&server, &QLocalServer::newConnection, &server, [&] {
    auto *client = server.nextPendingConnection();
    QObject::connect(client, &QLocalSocket::readyRead, client, [&, client] {
      while (client->canReadLine()) {
        const auto input = QJsonDocument::fromJson(client->readLine()).object();
        ++calls;
        if (input.value("op") == "hotword_set") {
          client->disconnectFromServer();
          return;
        }
        QJsonObject response{{"seq", input.value("seq")}};
        if (calls == 1)
          response["loading"] = true;
        else
          response["hotwords"] = QJsonArray{QJsonObject{{"words", "测试"}}};
        client->write(QJsonDocument(response).toJson(QJsonDocument::Compact) +
                      '\n');
      }
    });
  });
  int callbacks = 0;
  wetype::HotwordRequest::start(
      &server, {}, [&](const QJsonArray &items, const QString &error) {
        check(error.isEmpty() && items.size() == 1 &&
                  items.at(0).toObject().value("words") == "测试",
              "常用语响应");
        ++callbacks;
      });
  waitFor([&] { return callbacks; });
  check(calls == 2 && callbacks == 1, "明确加载中才重试");
  wetype::HotwordRequest::start(
      &server, {{"id", "test"}, {"words", "draft"}},
      [&](const QJsonArray &, const QString &error) {
        check(!error.isEmpty(), "断线不能当作保存成功");
        ++callbacks;
      },
      QCoreApplication::applicationFilePath());
  waitFor([&] { return callbacks == 2; });
  check(calls == 3, "断线写入不能再次发送");
  server.close();
  close(dir);
}

void phrasePanel() {
  qputenv("WETYPE_TEST_BACKEND", "1");
  settings_ui::PhrasePanel panel(QCoreApplication::applicationFilePath());
  auto *list = panel.findChild<QListWidget *>();
  QPushButton *add = nullptr;
  for (auto *button : panel.findChildren<QPushButton *>())
    if (button->text() == "添加")
      add = button;
  check(add && list && !add->isEnabled() &&
            panel.findChildren<QProcess *>().isEmpty(),
        "不打开页面时不启动后端或允许编辑");
  bool ticked = false;
  panel.show();
  QTimer::singleShot(30, &panel, [&] { ticked = true; });
  waitFor([&] { return ticked; });
  check(!add->isEnabled(), "后端尚未就绪时不能编辑");
  waitFor([&] { return add->isEnabled(); });
  check(list->count() == 1, "临时后端返回真实列表后再启用编辑");
  bool unavailable = false;
  wetype::HotwordRequest::start(&panel, {},
                                [&](const QJsonArray &, const QString &error) {
                                  unavailable = !error.isEmpty();
                                });
  waitFor([&] { return unavailable; });
  qunsetenv("WETYPE_TEST_BACKEND");
}

void audio(const QString &path) {
  auto script = [&](const QString &name, const QByteArray &program) {
    QFile file(path + "/" + name);
    check(file.open(QIODevice::WriteOnly), "创建探测器");
    file.write("#!/bin/sh\n" + program + '\n');
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
  };
  script("pw-dump", "echo '[]'");
  script("pactl", "printf 'Source #1\\n Name: monitor\\n Monitor of Sink: "
                  "sink\\nSource #2\\n Name: microphone\\n Description: "
                  "测试设备\\n Monitor of Sink: n/a\\n'");
  qputenv("PATH", QFile::encodeName(path));
  settings_ui::Microphones combo("microphone");
  check(combo.count() == 0, "未显示时不探测音频设备");
  combo.show();
  waitFor([&] { return combo.isEnabled(); });
  check(combo.count() == 2 && combo.currentText() == "测试设备",
        "按保存的节点名恢复 PulseAudio 设备");
  combo.hide();
  script(
      "pw-dump",
      R"(echo '[{"info":{"props":{"media.class":"Audio/Source","node.name":"microphone","node.description":"PipeWire"}}}]')");
  combo.show();
  waitFor([&] { return combo.isEnabled(); });
  check(combo.currentText() == "PipeWire", "优先使用 PipeWire");
}
} // namespace

int main(int argc, char **argv) {
  if (qgetenv("WETYPE_TEST_BACKEND") == "1")
    return temporaryBackend();
  QTemporaryDir temp;
  check(temp.isValid(), "临时用户目录");
  qputenv("HOME", temp.path().toUtf8());
  qputenv("XDG_DATA_HOME", temp.path().toUtf8());
  qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
  qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
  QApplication app(argc, argv);
  dictionaryReadiness();
  controlSocket(temp.path() + "/state");
  controlSocket(temp.path() + "/" + QString(132, 'x'));
  phrasePanel();
  audio(temp.path());
}
