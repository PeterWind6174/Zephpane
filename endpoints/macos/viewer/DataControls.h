#pragma once
#include "clipboard.h"
#include "peer.h"
#include <QObject>
#include <QTimer>
#include <QVariantMap>

class TransferCenter;
std::unique_ptr<zeph::ClipboardDevice> macClipboard(const QString &folder);
#ifdef ZP_FIXTURE_BINARY
bool isolatedClipboardCheck();
#endif
class DataControls final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap clip READ clip NOTIFY clipboardChanged)
public:
  explicit DataControls(TransferCenter &files);
  void bind(zeph::Peer *peer, uint32_t rights, QString root);
  void close();
  QVariantMap clip() const { return clipView; }
  Q_INVOKABLE bool synchronize(int mode, int formats, bool rich);
  Q_INVOKABLE bool pasteFiles();
signals:
  void clipboardChanged();

private:
  TransferCenter &files;
  zeph::Peer *connection = nullptr;
  uint32_t scope{};
  QString root;
  QTimer timer;
  std::unique_ptr<zeph::ClipboardDevice> device;
  std::unique_ptr<zeph::ClipboardSync> clipboard;
  QVariantMap clipView;
  void refreshClipboard();
  void update();
};
