#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>
#include <fcitxqtconfiguiplugin.h>
#include <fcitxqtconfiguiwidget.h>

namespace fcitx {

class WeTypeXConfigWidget final : public FcitxQtConfigUIWidget {
  Q_OBJECT

public:
  explicit WeTypeXConfigWidget(QWidget *parent = nullptr)
      : FcitxQtConfigUIWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    auto *description = new QLabel(
        QStringLiteral("在 WeTypeX 完整设置的“输入”页切换单机模式，"
                       "在“跨设备”页管理配对、同步和隔空传送。"));
    description->setWordWrap(true);
    auto *open = new QPushButton(QStringLiteral("打开 WeTypeX 完整设置"));
    connect(open, &QPushButton::clicked, this, [] {
      QProcess::startDetached(QStringLiteral(WETYPE_SETTINGS), {});
    });
    layout->addWidget(description);
    layout->addWidget(open, 0, Qt::AlignLeft);
    layout->addStretch();
  }

  void load() override {}
  void save() override { Q_EMIT changed(false); }
  QString title() override { return QStringLiteral("WeTypeX 完整设置"); }
  QString icon() override { return QStringLiteral("fcitx5-wetypex"); }
};

class WeTypeXConfigPlugin final : public FcitxQtConfigUIPlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID FcitxQtConfigUIFactoryInterface_iid FILE
                    "wetypexconfig.json")

public:
  explicit WeTypeXConfigPlugin(QObject *parent = nullptr)
      : FcitxQtConfigUIPlugin(parent) {}
  FcitxQtConfigUIWidget *create(const QString &) override {
    return new WeTypeXConfigWidget;
  }
};

} // namespace fcitx

#include "main.moc"
