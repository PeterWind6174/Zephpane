#pragma once
#include "clipboard.h"
#include "peer.h"
#include "tcp.h"
#include <QElapsedTimer>
#include <QObject>
#include <QSettings>
#include <QTimer>
#include <QVariantMap>

class TransferCenter;
std::optional<zeph::Clip> dropImage(const QByteArray &bytes);
std::unique_ptr<zeph::ClipboardDevice> macClipboard(const QString &folder);
#ifdef ZP_FIXTURE_BINARY
bool isolatedClipboardCheck();
bool clipboardImageCodecCheck();
#endif
class DataControls final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap tunnel READ tunnel NOTIFY portsChanged)
  Q_PROPERTY(QVariantMap clip READ clip NOTIFY clipboardChanged)
public:
  explicit DataControls(TransferCenter &files);
  void bind(zeph::Peer *peer, uint32_t rights, QString root,
            QSettings *store = nullptr, QString key = {}, bool personal = false);
  void close();
  bool listening() const;
  void forget(const QString &key);
  QVariantMap tunnel() const { return portView; }
  Q_INVOKABLE bool addPort(QString name, int local, int target);
  Q_INVOKABLE bool changePort(int local, QString action);
  QVariantMap clip() const { return clipView; }
  Q_INVOKABLE bool synchronize(int mode, int formats, bool rich);
  Q_INVOKABLE bool pasteFiles();
  zeph::ClipboardStatus clipboardStatus() const;
  bool submitDrop(zeph::Clip item, uint32_t generation);
  std::optional<zeph::Clip> dragDelivery();
signals:
  void clipboardChanged();
  void portsChanged();

private:
  TransferCenter &files;
  zeph::Peer *connection = nullptr;
  uint32_t scope{};
  QString root;
  QTimer timer;
  std::unique_ptr<zeph::ClipboardDevice> clipboardDevice;
  std::unique_ptr<zeph::ClipboardSync> clipboard;
  struct Rule {
    QString name;
    quint16 target{};
    bool automatic{};
    zeph::TcpStatus status = zeph::TcpStatus::Idle;
  };
  QMap<int, Rule> rules;
  QElapsedTimer portTimer;
  QSettings *preferences{};
  QString device;
  std::unique_ptr<zeph::PortSharing> tcp;
  QVariantMap portView;
  bool checked{}, owner{}, manuallyConfigured{};
  void refreshPorts();
  void storePorts();
  void readPorts();
  void pollPorts();
  QVariantMap clipView;
  void refreshClipboard();
  void update();
};
