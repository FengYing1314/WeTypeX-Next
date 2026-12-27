#pragma once

#include "original_windows.hpp"
#include "preferences.hpp"
#include <QDialog>
#include <QHideEvent>
#include <QLocale>
#include <QProgressBar>
#include <QSet>
#include <QShowEvent>
#include <QTimer>

namespace settings_ui {
class OfflineVoiceModelPanel final : public QFrame {
  QString tool_;
  QTimer *forceStop_ = new QTimer(this);
  QTimer *refreshTimer_ = new QTimer(this);
  QProcess *operation_ = new QProcess(this);
  QProcess *probe_ = new QProcess(this);
  QLabel *status_ = new QLabel("正在检查离线模型…", this);
  QPushButton *download_ = original_ui::greenButton("下载模型");
  QPushButton *remove_ = new QPushButton("删除模型", this);
  QProgressBar *progress_ = new QProgressBar(this);
  QByteArray pending_;
  QString error_;
  QComboBox *models_ = new QComboBox(this);
  QLabel *description_ = new QLabel(this);
  QString downloadDetails_;
  QString selectedModel_;
  bool ready_ = false;
  bool cancelled_ = false;
  QSet<QString> acceptedDownloads_;
  QString consentKey_;
  bool resumable_ = false;

  bool message(const QString &title, const QString &text, const QString &action,
               bool question = true) {
    QDialog dialog(window(), Qt::Dialog | Qt::FramelessWindowHint);
    dialog.setWindowTitle(title);
    dialog.setObjectName("windowSurface");
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 16, 22, 20);
    layout->setSpacing(16);
    auto *heading = new QHBoxLayout;
    auto *label = new QLabel(title);
    label->setObjectName("pageHeading");
    heading->addWidget(label, 1);
    auto *close = new original_ui::SourceIconButton(
        original_ui::asset("icon_windows_close_btn"));
    close->setFixedSize(26, 26);
    heading->addWidget(close);
    QObject::connect(close, &QAbstractButton::clicked, &dialog,
                     &QDialog::reject);
    layout->addLayout(heading);
    auto *body = new QLabel(text);
    body->setWordWrap(true);
    layout->addWidget(body);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    if (question) {
      auto *cancel = new QPushButton("取消");
      cancel->setDefault(true);
      cancel->setFocus();
      buttons->addWidget(cancel);
      QObject::connect(cancel, &QPushButton::clicked, &dialog,
                       &QDialog::reject);
    }
    auto *confirm = original_ui::greenButton(action);
    confirm->setAutoDefault(true);
    confirm->setDefault(!question);
    buttons->addWidget(confirm);
    QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
    layout->addLayout(buttons);
    const auto *screen = window()->windowHandle()
                             ? window()->windowHandle()->screen()
                             : QGuiApplication::primaryScreen();
    dialog.setFixedWidth(
        screen ? qMin(460, qMax(240, screen->availableGeometry().width() - 24))
               : 460);
    dialog.adjustSize();
    return dialog.exec() == QDialog::Accepted;
  }

  void refresh() {
    if (operation_->state() == QProcess::NotRunning &&
        probe_->state() == QProcess::NotRunning) {
      probe_->setProperty("model", models_->currentData());
      probe_->start(tool_, {"model", "status", "--model",
                            models_->currentData().toString()});
    }
  }
  void stop() {
    if (cancelled_ || operation_->state() == QProcess::NotRunning)
      return;
    cancelled_ = true;
    download_->setEnabled(false);
    forceStop_->start();
    operation_->terminate();
  }
  void run(const QString &action) {
    forceStop_->stop();
    operation_->setProperty("action", action);
    error_.clear();
    pending_.clear();
    cancelled_ = false;
    progress_->setValue(0);
    progress_->setVisible(action == "install");
    download_->setEnabled(action == "install");
    if (action == "install")
      download_->setText("取消下载");
    remove_->setEnabled(false);
    status_->setText(action == "install"  ? "正在连接下载，可取消后继续"
                     : action == "verify" ? "正在校验离线模型…"
                                          : "正在删除离线模型…");
    models_->setEnabled(false);
    QStringList args{"model", action, "--model",
                     models_->currentData().toString()};
    if (action == "install")
      args << "--accept-upstream-license";
    operation_->start(tool_, args);
  }

public:
  explicit OfflineVoiceModelPanel(QString tool) : tool_(std::move(tool)) {
    operation_->setObjectName("modelOperation");
    forceStop_->setSingleShot(true);
    forceStop_->setInterval(2500);
    QObject::connect(forceStop_, &QTimer::timeout, this, [this] {
      if (cancelled_ && operation_->state() != QProcess::NotRunning)
        operation_->kill();
    });
    setObjectName("card");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(15, 12, 15, 12);
    auto *title = new QLabel("离线语音模型");
    title->setObjectName("rowTitle");
    layout->addWidget(title);
    models_->setObjectName("local-voice-model-selector");
    models_->addItem("微信输入法官方模型", "wetype");
    models_->addItem("X-ASR · 中英实时识别", "xasr");
    models_->addItem("Qwen3-ASR 0.6B · INT8", "qwen3");
    models_->addItem("FireRedASR2 CTC · INT8", "firered");
    models_->addItem("Fun-ASR-Nano · INT8", "funasr");
    models_->setCurrentIndex(qMax(
        0, models_->findData(
               readSettings().value("local_voice_model").toString("wetype"))));
    selectedModel_ = models_->currentData().toString();
    layout->addWidget(models_);
    description_->setObjectName("rowSubtitle");
    description_->setWordWrap(true);
    description_->setText("录音在本机识别，不上传；下载后可在单机模式使用。");
    layout->addWidget(description_);
    QObject::connect(
        models_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
          if (!writeSetting("local_voice_model",
                            models_->currentData().toString())) {
            QSignalBlocker block(models_);
            models_->setCurrentIndex(models_->findData(selectedModel_));
            return;
          }
          selectedModel_ = models_->currentData().toString();
          if (probe_->state() != QProcess::NotRunning)
            probe_->kill();
          resumable_ = ready_ = false;
          download_->setEnabled(false);
          remove_->setEnabled(false);
          status_->setText("正在检查所选模型…");
          refresh();
        });
    auto *actions = new QHBoxLayout;
    status_->setObjectName("rowSubtitle");
    status_->setWordWrap(true);
    actions->addWidget(status_, 1);
    actions->addWidget(remove_);
    actions->addWidget(download_);
    download_->setObjectName("local-voice-model-download");
    remove_->setObjectName("local-voice-model-remove");
    remove_->setEnabled(false);
    download_->setEnabled(false);
    layout->addLayout(actions);
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);
    progress_->setStyleSheet("QProgressBar{border:0;background:#eee}"
                             "QProgressBar::chunk{background:#13b77a}");
    progress_->setVisible(false);
    layout->addWidget(progress_);
    QObject::connect(download_, &QPushButton::clicked, this, [this] {
      if (operation_->state() != QProcess::NotRunning) {
        stop();
        return;
      }
      if (ready_) {
        run("verify");
        return;
      }
      if (acceptedDownloads_.contains(consentKey_)) {
        run("install");
        return;
      }
      if (message("下载离线语音模型", downloadDetails_, "下载")) {
        acceptedDownloads_.insert(consentKey_);
        run("install");
      }
    });
    QObject::connect(remove_, &QPushButton::clicked, this, [this] {
      if (message("删除离线语音模型",
                  "将删除离线模型和未完成的下载缓存，语音设置和原版在线识别会保"
                  "留。",
                  "删除"))
        run("remove");
    });
    QObject::connect(
        operation_, &QProcess::readyReadStandardOutput, this, [this] {
          pending_ += operation_->readAllStandardOutput();
          while (pending_.contains('\n')) {
            auto index = pending_.indexOf('\n');
            const auto value =
                QJsonDocument::fromJson(pending_.left(index)).object();
            pending_.remove(0, index + 1);
            if (value.contains("error"))
              error_ = value.value("error").toString();
            if (value.value("state").toString() == "downloading") {
              const auto total = value.value("total").toDouble();
              const int percent =
                  total > 0
                      ? qBound(0,
                               int(100 * value.value("received").toDouble() /
                                   total),
                               100)
                      : 0;
              progress_->setValue(percent);
              status_->setText(QString("正在下载 · %1%").arg(percent));
            } else if (value.value("state").toString() == "verifying") {
              status_->setText("正在校验并准备模型…");
            }
          }
          if (pending_.size() > 65536)
            pending_.clear();
        });
    wetype::onProcessDone(
        operation_, this, [this](int code, QProcess::ExitStatus status) {
          forceStop_->stop();
          progress_->setVisible(false);
          remove_->setEnabled(false);
          models_->setEnabled(true);
          download_->setEnabled(false);
          if (!code && status == QProcess::NormalExit &&
              operation_->property("action") == "remove")
            acceptedDownloads_.remove(consentKey_);
          if ((code || status != QProcess::NormalExit) && !cancelled_) {
            const auto error = operation_->error() == QProcess::FailedToStart
                                   ? "无法启动语音组件，请检查 WeTypeX 安装。"
                                   : "操作未完成，请检查网络、可用空间或离线模"
                                     "型使用状态后重试。";
            message("离线模型未准备好", error_.isEmpty() ? error : error_,
                    "知道了", false);
          }
          if (isVisible())
            refresh();
        });
    wetype::onProcessDone(
        probe_, this, [this](int code, QProcess::ExitStatus status) {
          if (operation_->state() != QProcess::NotRunning)
            return;
          const auto value =
              QJsonDocument::fromJson(probe_->readAllStandardOutput()).object();
          if (probe_->property("model") != models_->currentData()) {
            refresh();
            return;
          }
          if (code || status != QProcess::NormalExit ||
              !value.value("ok").toBool()) {
            status_->setText("无法读取模型状态，请检查语音组件安装");
            download_->setEnabled(false);
            remove_->setEnabled(false);
            return;
          }
          ready_ = value.value("ready").toBool();
          consentKey_ =
              selectedModel_ + "/" + value.value("version").toString();
          const bool supported = value.value("supported").toBool();
          resumable_ = value.value("downloaded_bytes").toDouble() > 0;
          const bool present = value.value("present").toBool();
          download_->setEnabled(supported);
          download_->setText(ready_       ? "校验模型"
                             : resumable_ ? "继续下载"
                             : present    ? "修复模型"
                                          : "下载模型");
          remove_->setText(present ? "删除模型" : "清除下载");
          remove_->setEnabled(value.value("removable").toBool());
          const auto mb = [](double bytes) {
            return QString::number(bytes / 1000000., 'f', 0) + " MB";
          };
          const auto size = mb(value.value("size").toDouble());
          const auto installed = mb(value.value("model_bytes").toDouble());
          const auto runtime = value.value("runtime_size").toDouble();
          description_->setText(value.value("description").toString() +
                                " 录音不上传，可在单机模式使用。");
          downloadDetails_ =
              QString("模型下载约 %1，安装后约 %2。许可：%3。来源：%4。")
                  .arg(size, installed, value.value("license").toString(),
                       value.value("source").toString());
          if (runtime > 0)
            downloadDetails_ +=
                QString("首次另需下载约 %1 共享运行组件，其他可选模型会复用。")
                    .arg(mb(runtime));
          const auto shared =
              value.value("runtime_downloaded_bytes").toDouble();
          if (shared > 0)
            downloadDetails_ +=
                QString("共享组件已有 %1 缓存。")
                    .arg(QLocale().formattedDataSize(qint64(shared)));
          status_->setText(!supported ? "当前平台或安装缺少离线组件，请检查安装"
                           : ready_   ? "已下载 · 约 " + installed
                           : resumable_ ? "下载未完成，可继续下载"
                           : present    ? "模型需要修复，可重新下载"
                                        : "未下载 · 约 " + size);
        });
    refreshTimer_->setInterval(3000);
    QObject::connect(refreshTimer_, &QTimer::timeout, this,
                     [this] { refresh(); });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
      if (probe_->state() != QProcess::NotRunning) {
        probe_->kill();
        probe_->waitForFinished(300);
      }
      if (operation_->state() != QProcess::NotRunning) {
        stop();
        if (!operation_->waitForFinished(700))
          operation_->kill();
      }
    });
  }
  QComboBox *modelSelector() const { return models_; }
  void setLocal(bool value) {
    if (!value && operation_->state() != QProcess::NotRunning)
      stop();
    setVisible(value);
  }

protected:
  void showEvent(QShowEvent *event) override {
    QFrame::showEvent(event);
    refresh();
    refreshTimer_->start();
  }
  void hideEvent(QHideEvent *event) override {
    refreshTimer_->stop();
    QFrame::hideEvent(event);
  }
};
} // namespace settings_ui
