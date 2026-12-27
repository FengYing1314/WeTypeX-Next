#pragma once

#include "../common/preferences.hpp"
#include "../common/qt_helpers.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QMessageBox>
#include <QSignalBlocker>

namespace settings_ui {
inline QJsonObject readSettings() {
  auto settings = wetype::preferences::read();
  if (!settings)
    return {{"standalone", true}, {"auto_update", false}};
  return QJsonDocument::fromJson(
             QByteArray::fromStdString(wire::dump(settings.get())))
      .object();
}

inline bool writeSettings(const QJsonObject &changes) {
  auto patch = wire::parse(
      QJsonDocument(changes).toJson(QJsonDocument::Compact).toStdString());
  using Result = wetype::preferences::Result;
  const auto result = wetype::preferences::update(patch.get());
  if (result == Result::Unchanged)
    return true;
  if (result != Result::Saved) {
    const auto reason = result == Result::TooLarge ? "偏好内容超过 16 KiB。"
                        : result == Result::Invalid
                            ? "无法读取现有偏好，请检查文件内容与权限。"
                            : "无法写入偏好文件，请检查权限和可用空间后重试。";
    QMessageBox::warning(QApplication::activeWindow(), "设置未保存", reason);
    return false;
  }
  auto message = QDBusMessage::createMethodCall(
      "org.fcitx.Fcitx5", "/controller", "org.fcitx.Fcitx.Controller1",
      "ReloadAddonConfig");
  message << QStringLiteral("wetypex");
  QDBusConnection::sessionBus().asyncCall(message);
  return true;
}

inline bool writeSetting(const QString &key, const QJsonValue &value) {
  return writeSettings({{key, value}});
}

inline void bindToggle(QAbstractButton *control, const QString &key) {
  QObject::connect(
      control, &QAbstractButton::toggled, control, [control, key](bool value) {
        if (!writeSetting(key, value)) {
          const QSignalBlocker block(control);
          control->setChecked(
              wetype::settingBool(readSettings().value(key), !value));
        }
      });
}

template <class Value>
void bindChoice(QComboBox *box, const QString &key, Value value) {
  QObject::connect(
      box, qOverload<int>(&QComboBox::currentIndexChanged), box,
      [box, key, value, previous = box->currentIndex()](int index) mutable {
        if (writeSetting(key, value(index))) {
          previous = index;
        } else {
          const QSignalBlocker block(box);
          box->setCurrentIndex(previous);
        }
      });
}
} // namespace settings_ui
