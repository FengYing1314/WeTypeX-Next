#pragma once

#include "preferences.hpp"
#include <QProcessEnvironment>
#include <QShowEvent>
#include <QTimer>

namespace settings_ui {
// 只在用户进入语音页时枚举设备。识别服务使用节点名，界面显示设备描述。
class Microphones final : public QComboBox {
  QString selected_;
  bool probing_ = false;

  void selectSaved() {
    auto index = findData(selected_);
    if (index < 0) {
      addItem(selected_ + QStringLiteral("（当前不可用）"), selected_);
      index = count() - 1;
    }
    setCurrentIndex(index);
    setToolTip(currentText());
  }

  void pipewireSources(const QByteArray &bytes) {
    for (const auto &value : QJsonDocument::fromJson(bytes).array()) {
      const auto props =
          value.toObject().value("info").toObject().value("props").toObject();
      const auto id = props.value("node.name").toString();
      if (props.value("media.class").toString() == "Audio/Source" &&
          !id.isEmpty())
        addItem(props.value("node.description").toString(id), id);
    }
  }

  void pulseSources(const QByteArray &bytes) {
    // PulseAudio 13 没有 JSON 输出。按 C 区域设置解析，排除输出监听设备。
    QString id, label;
    bool monitor = false;
    auto add = [&] {
      if (!id.isEmpty() && !monitor)
        addItem(label.isEmpty() ? id : label, id);
    };
    for (const auto &line : QString::fromUtf8(bytes).split('\n')) {
      const auto field = line.trimmed();
      if (line.startsWith("Source #")) {
        add();
        id.clear();
        label.clear();
        monitor = false;
      } else if (field.startsWith("Name: ")) {
        id = field.mid(6);
      } else if (field.startsWith("Description: ")) {
        label = field.mid(13);
      } else if (field.startsWith("Monitor of Sink: ")) {
        monitor = field.mid(17) != "n/a";
      }
    }
    add();
  }

  void probe(bool pulse) {
    auto *process = new QProcess(this);
    auto environment = QProcessEnvironment::systemEnvironment();
    if (pulse)
      environment.insert("LC_ALL", "C");
    process->setProcessEnvironment(environment);
    wetype::onProcessDone(
        process, this,
        [this, pulse, process](int code, QProcess::ExitStatus status) {
          process->deleteLater();
          if (!code && status == QProcess::NormalExit) {
            const auto data = process->readAllStandardOutput();
            if (pulse)
              pulseSources(data);
            else
              pipewireSources(data);
          }
          if (!pulse && count() == 1) {
            probe(true);
            return;
          }
          selectSaved();
          probing_ = false;
          setEnabled(true);
        });
    QTimer::singleShot(2000, process, [process] {
      if (process->state() != QProcess::NotRunning)
        process->kill();
    });
    process->start(pulse ? QStringLiteral("pactl") : QStringLiteral("pw-dump"),
                   pulse ? QStringList{"list", "sources"} : QStringList{});
  }

public:
  explicit Microphones(QString saved) : selected_(std::move(saved)) {
    if (selected_.isEmpty())
      selected_ = "自动检测";
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(12);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    connect(this, qOverload<int>(&QComboBox::activated), this,
            [this](int index) {
              const auto id = itemData(index).toString();
              if (writeSetting("voice_microphone", id))
                selected_ = id;
              selectSaved();
            });
  }

protected:
  void showEvent(QShowEvent *event) override {
    QComboBox::showEvent(event);
    if (!probing_) {
      probing_ = true;
      clear();
      addItem("自动检测", "自动检测");
      setEnabled(false);
      probe(false);
    }
  }
};
} // namespace settings_ui
