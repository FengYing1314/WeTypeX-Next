#pragma once

#include "qt_helpers.hpp"
#include <QDateTime>
#include <QTimer>
#include <fcntl.h>
#include <unistd.h>

namespace wetype {
// 每次请求独占连接。只有尚未发送请求时才可启用临时核心，避免重复增删。
class HotwordRequest final : public QObject {
public:
  using Reply = std::function<void(const QJsonArray &, const QString &)>;
  static void start(QObject *owner, QJsonObject fields, Reply done,
                    const QString &fallback = {}) {
    auto *call = new HotwordRequest(owner, fields, std::move(done), fallback);
    QTimer::singleShot(0, call, [call] { call->open(); });
  }

  ~HotwordRequest() override {
    releaseDirectory();
    QObject::disconnect(&socket_, nullptr, this, nullptr);
    stopProcess(backend_, this);
  }

private:
  enum class Phase { Connecting, Starting, Waiting, Closing, Done };
  Phase phase_ = Phase::Connecting;
  QLocalSocket socket_;
  QProcess backend_;
  QIODevice *channel_ = nullptr;
  QJsonArray items_;
  QString error_;
  QTimer deadline_;
  QString fallback_;
  QJsonObject request_;
  QByteArray buffer_;
  Reply done_;
  int directory_ = -1;

  HotwordRequest(QObject *owner, const QJsonObject &fields, Reply done,
                 const QString &fallback)
      : QObject(owner), fallback_(fallback), request_(fields),
        done_(std::move(done)) {
    request_["session"] = 1;
    request_["epoch"] = 1;
    request_["seq"] = QDateTime::currentMSecsSinceEpoch();
    request_["op"] = fields.isEmpty() ? "hotword_list" : "hotword_set";
    request_["nonblocking"] = true;
    deadline_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this, [this] {
      if (phase_ == Phase::Closing) {
        backend_.kill();
      } else {
        finish({}, phase_ == Phase::Starting ? "输入核心初始化超时"
                                             : "读取常用语超时，请重试");
      }
    });
    connect(&socket_, &QLocalSocket::connected, this, [this] {
      releaseDirectory();
      begin(&socket_);
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    connect(&socket_, &QLocalSocket::errorOccurred, this,
#else
    connect(&socket_,
            qOverload<QLocalSocket::LocalSocketError>(&QLocalSocket::error),
            this,
#endif
            [this](QLocalSocket::LocalSocketError) { unavailable(); });
    connect(&socket_, &QLocalSocket::readyRead, this,
            [this] { receive(socket_.readAll()); });
    connect(&backend_, &QProcess::readyReadStandardOutput, this,
            [this] { receive(backend_.readAllStandardOutput()); });
    onProcessDone(&backend_, this, [this](int, QProcess::ExitStatus) {
      if (phase_ == Phase::Closing)
        deliver(items_, error_);
      else
        finish({}, "输入核心无法启动或已退出，请检查运行时");
    });
  }

  void releaseDirectory() {
    if (directory_ >= 0)
      close(std::exchange(directory_, -1));
  }

  void open() {
    const auto state = stateDirectory();
    directory_ = ::open(QFile::encodeName(state).constData(),
                        O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    deadline_.start(1500);
    socket_.connectToServer(
        directory_ >= 0
            ? QStringLiteral("/proc/self/fd/%1/control.sock").arg(directory_)
            : state + QStringLiteral("/control.sock"));
  }

  void unavailable() {
    releaseDirectory();
    if (phase_ == Phase::Connecting && !fallback_.isEmpty()) {
      phase_ = Phase::Starting;
      deadline_.start(180000);
      backend_.setStandardErrorFile(QProcess::nullDevice());
      backend_.start(fallback_, QStringList{});
    } else if (phase_ == Phase::Connecting || phase_ == Phase::Waiting) {
      finish({}, "输入核心暂不可用，请确认输入法已启动");
    }
  }

  void begin(QIODevice *channel) {
    if (phase_ != Phase::Connecting && phase_ != Phase::Starting)
      return;
    channel_ = channel;
    phase_ = Phase::Waiting;
    deadline_.start(16000);
    send();
  }

  void send() {
    if (phase_ != Phase::Waiting)
      return;
    const auto bytes =
        QJsonDocument(request_).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > 65536 || channel_->write(bytes) != bytes.size())
      finish({}, "无法发送常用语请求");
  }

  void receive(const QByteArray &bytes) {
    if (phase_ == Phase::Done || phase_ == Phase::Closing)
      return;
    buffer_ += bytes;
    if (buffer_.size() > 4194304) {
      finish({}, "常用语响应过大");
      return;
    }
    for (;;) {
      const auto end = buffer_.indexOf('\n');
      if (end < 0)
        return;
      const auto reply = QJsonDocument::fromJson(buffer_.left(end)).object();
      buffer_.remove(0, end + 1);
      if (phase_ == Phase::Starting && reply.value("event") == "ready") {
        begin(&backend_);
        continue;
      }
      if (reply.value("event") == "update")
        continue;
      if (phase_ != Phase::Waiting ||
          (reply.contains("seq") &&
           reply.value("seq") != request_.value("seq"))) {
        finish({}, "输入核心返回了不匹配的响应");
      } else if (reply.value("loading").toBool()) {
        // 仅在核心明确尚未执行时重试。连接中断、超时等情况不重发写入。
        QTimer::singleShot(200, this, [this] { send(); });
      } else if (reply.contains("error") ||
                 !reply.value("hotwords").isArray()) {
        finish({}, reply.value("error").toString("常用语响应无效，请重试"));
      } else {
        finish(reply.value("hotwords").toArray(), {});
      }
      return;
    }
  }

  void finish(const QJsonArray &items, const QString &error) {
    if (phase_ == Phase::Done || phase_ == Phase::Closing)
      return;
    releaseDirectory();
    deadline_.stop();
    phase_ = Phase::Done;
    socket_.abort();
    if (backend_.state() != QProcess::NotRunning) {
      phase_ = Phase::Closing;
      items_ = items;
      error_ = error;
      backend_.write("{\"op\":\"quit\",\"session\":1,\"seq\":0}\n");
      backend_.closeWriteChannel();
      deadline_.start(3000);
    } else {
      deliver(items, error);
    }
  }

  void deliver(const QJsonArray &items, const QString &error) {
    phase_ = Phase::Done;
    deadline_.stop();
    auto callback = std::move(done_);
    deleteLater();
    callback(items, error);
  }
};
} // namespace wetype
