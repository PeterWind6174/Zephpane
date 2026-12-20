#pragma once
#include "clipboard.h"
#include "peer.h"
#include "tcp.h"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QObject>
#include <QSettings>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

namespace zeph { struct FileResult; }
class TransferCenter;
QStringList pastedPaths(zeph::ClipboardDevice *device, uint64_t expected);
std::optional<zeph::Clip> dropImage(const QByteArray &bytes);
std::unique_ptr<zeph::ClipboardDevice> macClipboard(const QString &folder);
#ifdef ZP_FIXTURE_BINARY
bool isolatedClipboardCheck();
QStringList isolatedFiles(zeph::ClipboardDevice *device);
bool copyFixtureFiles(zeph::ClipboardDevice *device, const QStringList &paths);
bool clipboardImageCodecCheck();
#endif
class DataControls final : public QObject {
  Q_OBJECT
  friend class DocumentCenter;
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
  void expectCopy();
  void cancelCopy();
#ifdef ZP_FIXTURE_BINARY
  zeph::ClipboardDevice *isolatedBoard() { return clipboardDevice.get(); }
#endif
  std::optional<zeph::Clip> dragDelivery();
signals:
  void clipboardChanged();
  void finderCopyFailed();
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
  struct FinderCopy {
    QDeadlineTimer waiting{0};
    uint64_t sequence{}, received{};
    uint32_t epoch{};
    std::shared_ptr<QTemporaryDir> folder;
    QSet<uint64_t> jobs;
    std::vector<std::string> paths;
  } copy;
  std::shared_ptr<QTemporaryDir> pasted;
  uint64_t pastedSequence{};
  // Staged files can still back the system pasteboard after a newer
  // attempt failed. Describe only the most recent gesture in the UI.
  enum class FinderResult { None, Ready, Failed };
  FinderResult finderResult{};
  uint64_t finderSequence{};
  void copyFailed();
  void acceptCopy();
  void copyFinished(const zeph::FileResult &item);
  void refreshClipboard();
  void update();
};
