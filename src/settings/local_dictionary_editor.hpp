#pragma once

#include "../common/local_dictionary.hpp"
#include "original_windows.hpp"
#include <QCheckBox>
#include <QFileDialog>
#include <QLockFile>
#include <QPlainTextEdit>
#include <QSaveFile>

namespace wetype {

class LocalDictionaryEditor final : public QWidget {
  QString path_;
  QByteArray saved_;
  QCheckBox *enabled_ = new QCheckBox("启用本地扩展词库");
  QPlainTextEdit *editor_ = new QPlainTextEdit;
  QPushButton *undo_ = new QPushButton("撤销上次保存");
  QPushButton *save_ = original_ui::greenButton("保存词库");
  QLabel *status_ = new QLabel;
  bool loaded_ = false;

  bool read(const QString &path, QByteArray &data) {
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
      status_->setText("无法读取词库文件");
      return false;
    }
    data = file.read(LocalDictionary::maxBytes + 1);
    if (data.startsWith("\xef\xbb\xbf"))
      data.remove(0, 3);
    if (file.error() != QFile::NoError || data.size() > int(LocalDictionary::maxBytes) ||
        QString::fromUtf8(data.constData(), data.size()).toUtf8() != data) {
      status_->setText("请选择不超过 2 MiB 的 UTF-8 文本文件");
      return false;
    }
    return true;
  }

  static bool write(const QString &path, const QByteArray &data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(data) == data.size() && file.commit();
  }

  void showText(QByteArray data) {
    const bool enabled = !data.startsWith(LocalDictionary::disabled);
    if (!enabled)
      data.remove(0, int(std::string_view(LocalDictionary::disabled).size()));
    enabled_->setChecked(enabled);
    editor_->setPlainText(QString::fromUtf8(data));
  }

  void save() {
    LocalDictionary dictionary;
    const auto text = editor_->toPlainText().toUtf8();
    if (text.size() > int(LocalDictionary::maxBytes)) {
      status_->setText("词库超过 2 MiB，请精简后再保存");
      return;
    }
    const auto line = dictionary.parse({text.constData(), size_t(text.size())});
    if (line) {
      auto cursor = editor_->textCursor();
      cursor.movePosition(QTextCursor::Start);
      cursor.movePosition(QTextCursor::Down, QTextCursor::MoveAnchor, int(line - 1));
      cursor.select(QTextCursor::LineUnderCursor);
      editor_->setTextCursor(cursor);
      editor_->setFocus();
      status_->setText(QString("第 %1 行格式有误。编码仅限英文字母，编码与词条各限 80 字，同码最多 3 条。").arg(line));
      return;
    }
    dictionary.enabled = enabled_->isChecked();
    const auto data = QByteArray::fromStdString(dictionary.serialize());
    if (data.size() > int(LocalDictionary::maxBytes)) {
      status_->setText("词库超过 2 MiB，请精简后再保存");
      return;
    }
    const auto directory = QFileInfo(path_).absolutePath();
    if (!QDir(directory).exists() && QDir().mkpath(directory))
      QFile::setPermissions(directory, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                          QFileDevice::ExeOwner);
    QLockFile lock(path_ + ".lock");
    QByteArray current;
    if (!lock.tryLock() || (QFile::exists(path_) && !read(path_, current)) ||
        current != saved_) {
      status_->setText("词库已在其他窗口更改或不可读，请重新打开设置");
      return;
    }
    if (current != data &&
        (!write(path_ + ".bak", current) || !write(path_, data))) {
      status_->setText("保存失败，请检查配置目录的写入权限");
      return;
    }
    saved_ = data;
    showText(data);
    undo_->setEnabled(QFile::exists(path_ + ".bak"));
    status_->setText(dictionary.enabled ? "已保存，重新输入拼音即可使用" : "已保存并停用，词条仍保留在本机");
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (loaded_)
      return;
    loaded_ = true;
    if (QFile::exists(path_) && !read(path_, saved_)) {
      save_->setEnabled(false);
      return;
    }
    showText(saved_);
    undo_->setEnabled(QFile::exists(path_ + ".bak"));
  }

public:
  explicit LocalDictionaryEditor(const QString &config)
      : path_(config + "/" + LocalDictionary::filename) {
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(12);
    body->addWidget(enabled_);
    auto *hint = new QLabel("仅全拼模式使用，保留原版首选。每行填写拼音或缩写、空格和词条，同码最多 3 条。仅保存在本机。");
    hint->setWordWrap(true);
    body->addWidget(hint);
    editor_->setPlaceholderText("dypz 点云配准\ndianyunpeizhun 点云配准");
    editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
    editor_->setAccessibleName("本地词条");
    editor_->setStyleSheet("background:white;border-radius:8px;padding:10px;");
    body->addWidget(editor_, 1);
    status_->setWordWrap(true);
    status_->setObjectName("rowSubtitle");
    body->addWidget(status_);
    auto *actions = new QHBoxLayout;
    auto *importButton = new QPushButton("导入文本");
    actions->addWidget(importButton);
    actions->addWidget(undo_);
    actions->addStretch();
    actions->addWidget(save_);
    body->addLayout(actions);
    connect(importButton, &QPushButton::clicked, this, [this] {
      const auto path = QFileDialog::getOpenFileName(this, "导入 UTF-8 词库");
      QByteArray data;
      if (path.isEmpty() || !read(path, data))
        return;
      if (editor_->toPlainText().toUtf8().size() + data.size() + 1 >
          int(LocalDictionary::maxBytes)) {
        status_->setText("合并后的词库不能超过 2 MiB");
        return;
      }
      editor_->appendPlainText(QString::fromUtf8(data));
      status_->setText("已追加到编辑区，保存时自动去重");
    });
    connect(undo_, &QPushButton::clicked, this, [this] {
      QByteArray previous;
      if (read(path_ + ".bak", previous)) {
        showText(previous);
        status_->setText("已载入上次保存前的词库，点击保存后生效");
      }
    });
    connect(save_, &QPushButton::clicked, this, [this] { save(); });
  }
};

} // namespace wetype
