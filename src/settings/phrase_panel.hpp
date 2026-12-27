#pragma once

#include "../common/hotword_client.hpp"
#include "original_windows.hpp"
#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMovie>
#include <QPlainTextEdit>
#include <QPointer>

namespace settings_ui {
class PhrasePanel final : public QWidget {
  QString backend_;
  QLineEdit *search_ = new QLineEdit(this);
  QListWidget *list_ = new QListWidget(this);
  QPushButton *add_ = original_ui::greenButton("添加");
  QPushButton *edit_ = new QPushButton("编辑");
  QPushButton *remove_ = new QPushButton("删除");
  QPushButton *refresh_ = new QPushButton("刷新");
  QLabel *status_ = new QLabel(this);
  QMovie *guide_ = nullptr;
  bool busy_ = false;
  bool loaded_ = false;

  QJsonObject current() const {
    const auto *item = list_->currentItem();
    if (!item || item->isHidden())
      return {};
    return item->data(Qt::UserRole).toJsonObject();
  }

  void updateActions() {
    const bool available = !busy_ && loaded_;
    const bool selected =
        available && !current().value("id").toString().isEmpty();
    list_->setEnabled(available);
    refresh_->setEnabled(!busy_);
    add_->setEnabled(available);
    edit_->setEnabled(selected);
    remove_->setEnabled(selected);
  }

  void filter() {
    const auto query = search_->text().trimmed();
    for (int i = 0; i < list_->count(); ++i) {
      auto *item = list_->item(i);
      item->setHidden(!item->text().contains(query, Qt::CaseInsensitive));
    }
    updateActions();
  }

  void request(const QJsonObject &change = {}, QDialog *editor = nullptr) {
    if (busy_)
      return;
    busy_ = true;
    updateActions();
    status_->setText(change.isEmpty() ? "正在加载常用语…" : "正在保存…");
    status_->show();
    if (editor)
      editor->setEnabled(false);
    wetype::HotwordRequest::start(
        this, change,
        [this, dialog = QPointer<QDialog>(editor)](const QJsonArray &items,
                                                   const QString &error) {
          busy_ = false;
          if (!error.isEmpty()) {
            loaded_ = false;
            status_->setText(error + "，请刷新后重试");
            updateActions();
            if (dialog) {
              dialog->setEnabled(true);
              QMessageBox::warning(dialog, "常用语未保存", error);
            }
            return;
          }
          loaded_ = true;
          list_->clear();
          for (const auto &value : items) {
            const auto item = value.toObject();
            auto *row =
                new QListWidgetItem(item.value("words").toString() + "    " +
                                        item.value("key").toString(),
                                    list_);
            row->setData(Qt::UserRole, item);
          }
          filter();
          status_->setText("暂无常用语");
          status_->setVisible(items.isEmpty());
          if (dialog)
            dialog->accept();
        },
        backend_);
  }

  void edit(const QJsonObject &item = {}) {
    if (busy_ || !loaded_)
      return;
    auto *dialog = new QDialog(this, Qt::Dialog | Qt::FramelessWindowHint);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("windowSurface");
    dialog->setFixedSize(430, 285);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 16, 22, 20);
    auto *title = new QLabel(item.isEmpty() ? "添加常用语" : "编辑常用语");
    title->setObjectName("pageHeading");
    title->setAlignment(Qt::AlignCenter);
    layout->addWidget(title);
    layout->addWidget(new QLabel("常用语内容"));
    auto *words = new QPlainTextEdit(item.value("words").toString());
    words->setFixedHeight(92);
    layout->addWidget(words);
    layout->addWidget(new QLabel("输入码（汉字、拼音或首字母）"));
    auto *key = new QLineEdit(item.value("key").toString());
    layout->addWidget(key);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    auto *cancel = new QPushButton("取消"),
         *save = original_ui::greenButton("保存");
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    const auto id = item.value("id").toString(
        QString::number(QDateTime::currentMSecsSinceEpoch()));
    connect(
        save, &QPushButton::clicked, dialog, [this, dialog, words, key, id] {
          const auto text = words->toPlainText().trimmed();
          const auto shortcut = key->text().trimmed();
          if (text.isEmpty() || shortcut.isEmpty()) {
            QMessageBox::warning(dialog, "常用语", "内容和输入码不能为空");
            (text.isEmpty() ? static_cast<QWidget *>(words) : key)->setFocus();
            return;
          }
          request({{"id", id}, {"key", shortcut}, {"words", text}}, dialog);
        });
    dialog->open();
  }

public:
  explicit PhrasePanel(const QString &backend) : backend_(backend) {
    setObjectName("phrasePanel");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    auto *demo = original_ui::card();
    auto *demoLayout = new QVBoxLayout(demo);
    demoLayout->setContentsMargins(12, 12, 12, 12);
    auto *box = new QLabel;
    const auto path = original_ui::imageAsset("hotword_guide.gif");
    if (!path.isEmpty()) {
      guide_ = new QMovie(path, {}, box);
      guide_->setScaledSize({436, 98});
      box->setMovie(guide_);
    } else {
      box->setText("原版常用语引导资源未安装");
    }
    box->setFixedHeight(98);
    box->setStyleSheet("background:#d8f7e5;border-radius:6px;color:#202124;");
    demoLayout->addWidget(box);
    demoLayout->addWidget(new QLabel(
        "添加文字到「常用语」后，输入前 3 个字或其拼音首字母即可使用"));
    layout->addWidget(demo);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setStyleSheet(
        "QListWidget{background:white;border-radius:10px;padding:4px;}"
        "QListWidget::item{min-height:42px;border-bottom:1px solid #eeeeee;}"
        "QListWidget::item:selected{background:#dff8ef;color:#202124;} ");
    search_->setPlaceholderText("搜索常用语或输入码");
    search_->setAccessibleName(search_->placeholderText());
    search_->setClearButtonEnabled(true);
    search_->setStyleSheet("QLineEdit{background:white;border:1px solid "
                           "#dedede;border-radius:6px;padding:5px 8px;}"
                           "QLineEdit:focus{border-color:#23c891;}");
    auto *actions = new QHBoxLayout;
    actions->addWidget(search_, 1);
    for (auto *button : {refresh_, remove_, edit_, add_})
      actions->addWidget(button);
    layout->addLayout(actions);
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    layout->addWidget(status_);
    layout->addWidget(list_, 1);
    connect(search_, &QLineEdit::textChanged, this, [this] { filter(); });
    connect(list_, &QListWidget::currentItemChanged, this,
            [this] { updateActions(); });
    connect(refresh_, &QPushButton::clicked, this, [this] { request(); });
    connect(add_, &QPushButton::clicked, this, [this] { edit(); });
    connect(edit_, &QPushButton::clicked, this, [this] { edit(current()); });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this] {
      if (edit_->isEnabled())
        edit(current());
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
      request({{"id", current().value("id")}, {"key", ""}, {"words", ""}});
    });
    updateActions();
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (guide_)
      guide_->start();
    request();
  }

  void hideEvent(QHideEvent *event) override {
    if (guide_)
      guide_->stop();
    QWidget::hideEvent(event);
  }
};
} // namespace settings_ui
