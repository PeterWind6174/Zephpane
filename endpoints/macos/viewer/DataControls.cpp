#include "DataControls.h"
#include "TransferCenter.h"
#include "policy.h"
using namespace zeph;

DataControls::DataControls(TransferCenter &files) : files(files) {
  timer.setInterval(15);
  connect(&timer, &QTimer::timeout, this, &DataControls::update);
  refreshClipboard();
}
void DataControls::bind(Peer *peer, uint32_t rights, QString folder) {
  uint32_t grant = peer ? sanitize(rights) & dataRights : 0;
  if (grant == scope && peer == connection && root == folder)
    return;
  if (connection != peer || root != folder)
    close();
  if ((grant & clipboardRights) != (scope & clipboardRights)) {
    clipboard.reset();
    device.reset();
  }
  connection = peer;
  scope = grant;
  root = folder;
  if (scope)
    timer.start();
  else
    timer.stop();
  refreshClipboard();
}
void DataControls::close() {
  timer.stop();
  clipboard.reset();
  device.reset();
  connection = nullptr;
  scope = 0;
  root.clear();
  refreshClipboard();
}
bool DataControls::synchronize(int mode, int formats, bool rich) {
  if (!connection || !(scope & clipboardRights) || mode < 0 || mode > 3)
    return false;
  if (mode && (!formats || (uint32_t(formats) & ~(scope & clipboardRights))))
    return false;
  try {
    if (!clipboard) {
      if (!mode)
        return true;
      device = macClipboard(root);
      clipboard = std::make_unique<ClipboardSync>(
          connection->port(Stream::Clipboard), false, scope);
    }
    if (!clipboard->configure(unsigned(mode), uint32_t(formats), rich))
      return false;
    refreshClipboard();
    return true;
  } catch (...) {
    clipboard.reset();
    device.reset();
    refreshClipboard();
    return false;
  }
}
void DataControls::refreshClipboard() {
  auto s = clipboard ? clipboard->status() : ClipboardStatus{};
  QVariantMap next{{"grants", int(scope & clipboardRights)},
                   {"ready", s.ready},
                   {"mode", int(s.mode)},
                   {"formats", int(s.rights)},
                   {"rich", s.rich},
                   {"sent", qint64(s.sent)},
                   {"received", qint64(s.received)},
                   {"skipped", qint64(s.skipped)},
                   {"files", clipboard ? int(clipboard->files().size()) : 0},
                   {"fromHost", clipboard && clipboard->fromHost()}};
  if (next != clipView) {
    clipView = next;
    emit clipboardChanged();
  }
}
bool DataControls::pasteFiles() {
  if (!clipboard || clipboard->files().empty() || !(scope & ClipFile))
    return false;
  QStringList paths;
  for (auto &p : clipboard->files())
    paths.append(QString::fromStdString(p));
  if (!files.paste(clipboard->fromHost(), paths))
    return false;
  clipboard->clearFiles();
  refreshClipboard();
  return true;
}
void DataControls::update() {
  if (clipboard) {
    auto old = clipboard->status();
    if (!clipboard->poll(*device)) {
      clipboard.reset();
      device.reset();
    }
    if (!clipboard || old != clipboard->status() ||
        clipView.value("files").toInt() != int(clipboard->files().size()))
      refreshClipboard();
  }
}
