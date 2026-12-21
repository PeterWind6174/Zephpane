#pragma once
#include "FinderDrag.h"
#include "clipboard.h"
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QVariantMap>
class QMimeData;
class QWindow;
class Viewer;

class DropCenter final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap offer READ offer NOTIFY changed)
  Q_PROPERTY(bool hovering READ hovering NOTIFY hoverChanged)
  friend class ViewerTests;

public:
  explicit DropCenter(Viewer &viewer);
  ~DropCenter() override;
  void attach(QWindow *window);
  QVariantMap offer() const { return preview; }
  bool hovering() const { return hover; }
  unsigned formats() const;
  QJsonObject pasteStatus() const;
  bool fromSurface(const QJsonObject &payload, const QString &app);
  Q_INVOKABLE void dismiss();
  Q_INVOKABLE bool submit(QString ticket);
  Q_INVOKABLE bool dragFiles(QStringList items);
  Q_INVOKABLE bool dragRemoteFiles(QStringList items);
  Q_INVOKABLE bool dragReceived();
signals:
  void changed();
  void hoverChanged();
  void showClipboard();

private:
  Viewer &v;
  QPointer<QWindow> window;
  QVariantMap preview;
  zeph::Clip item;
  uint64_t session{};
  uint32_t input{}, permission{}, announced{};
  QJsonObject lastPaste;
  QDeadlineTimer expiry;
  bool hover = false;
  zeph::finder::Session fileSession;
  uint64_t fileEpoch{};
  struct Pending {
    QString name;
    bool folder{};
    zeph::finder::Staging root;
    zeph::finder::Ready ready;
  };
  QHash<quint64, Pending> downloads;
  void cancelDownloads();
  QList<zeph::finder::Promise> remoteFiles(QStringList items);
  void stageFile(QVariantMap row, zeph::finder::Ready ready);
  bool eventFilter(QObject *watched, QEvent *event) override;
  bool review(zeph::Clip data, QString app);
  bool active() const;
  bool fileActive() const;
  bool valid() const;
  void refresh();
  std::unique_ptr<QMimeData> files(QStringList items) const;
  std::unique_ptr<QMimeData> received() const;
  bool sendToSystem(std::unique_ptr<QMimeData> data);
};
