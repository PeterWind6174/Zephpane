#pragma once
#include "exchange.h"
#include <QVariantList>
#include <deque>

// One explicit review, bounded by the two manifests. No path received from
// QML becomes a filesystem operation. Rows name only jobs made by compare().
class FolderDiff {
public:
  enum Direction { Skip, ToWindows, ToMac };
  struct Row {
    QString name, mac, windows;
    qint64 localSize = -1, remoteSize = -1;
    bool folder{}, blocked{}, replace{}, upload{}, download{};
    Direction choice = Skip;
  };
  int same{}, excluded{};
  QList<Row> rows;
  QString local, remote;
  bool compare(const zeph::FileResult &result, bool upload, bool replace);
  bool choose(int index, int direction);
  QVariantList view() const;
  std::deque<zeph::FileJob> jobs() const;
};
