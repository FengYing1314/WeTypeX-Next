#pragma once

#include "../common/appearance_settings.hpp"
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
// Qt 5 的 QJsonValue 用 double 存数值。先在整数域取出界面需要的开关位，
// 组号只参与显示、比较和命令参数拼接，保留十进制原值。
inline QJsonObject deviceData(wire::Json data) {
  if (!data || !json_object_is_type(data.get(), json_type_object))
    return {};
  if (wire::get(data.get(), "group_id"))
    wire::put(data.get(), "group_id", std::to_string(wire::number(data.get(), "group_id")));
  if (wire::get(data.get(), "func_switch"))
    wire::put(data.get(), "func_switch", wire::number(data.get(), "func_switch") & 7);
  return QJsonDocument::fromJson(QByteArray::fromStdString(wire::dump(data.get()))).object();
}

inline QJsonObject readSettings() {
  auto settings = wetype::preferences::read();
  if (!settings)
    return {{"standalone", true}, {"auto_update", false}};
  return QJsonDocument::fromJson(
             QByteArray::fromStdString(wire::dump(settings.get())))
      .object();
}

inline void reloadAddon(const QString &addon) {
  auto message = QDBusMessage::createMethodCall(
      "org.fcitx.Fcitx5", "/controller", "org.fcitx.Fcitx.Controller1",
      "ReloadAddonConfig");
  message << addon;
  QDBusConnection::sessionBus().asyncCall(message);
}

inline bool writeSettings(const QJsonObject &changes, const QString &family = {}) {
  auto patch = wire::parse(
      QJsonDocument(changes).toJson(QJsonDocument::Compact).toStdString());
  using Result = wetype::preferences::Result;
  const auto result = wetype::savePreferences(patch.get(), family.toStdString());
  if (result != Result::Saved && result != Result::Unchanged) {
    const auto reason = result == Result::TooLarge ? "偏好内容超过 16 KiB。"
                        : result == Result::Invalid
                            ? "无法读取现有偏好，请检查文件内容与权限。"
                            : "无法写入偏好文件，请检查权限和可用空间后重试。";
    QMessageBox::warning(QApplication::activeWindow(), "设置未保存", reason);
    return false;
  }
  if (result == Result::Saved)
    reloadAddon(QStringLiteral("wetypex"));
  if (wetype::changesClassicUi(patch.get()) || !family.isEmpty())
    reloadAddon(QStringLiteral("classicui"));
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
