#include "FolderDiff.h"
#include <QMap>
#include <QRegularExpression>
#include <QSet>

using namespace zeph;
namespace {
QString folded(const QString &name) {
  return name.toCaseFolded().normalized(QString::NormalizationForm_C);
}
QString parent(const QString &name) {
  const auto slash = name.lastIndexOf('/');
  return slash < 0 ? QString() : name.left(slash);
}
QString path(const QString &dir, const QString &name) {
  return dir.isEmpty() ? name : dir + "/" + name;
}
bool privateCopy(const QString &name) {
  static const QRegularExpression generated(
      R"( \((?:backup [a-f0-9]{32}|copy [0-9]{1,3})\)(?:\.[^./]+)?$)",
      QRegularExpression::CaseInsensitiveOption);
  return generated.match(name).hasMatch() ||
         name.startsWith(".zephpane-", Qt::CaseInsensitive) ||
         name == ".DS_Store" || name.startsWith("._");
}
struct Item {
  const FileEntry *sides[2]{};
};
} // namespace

bool FolderDiff::compare(const FileResult &result, bool upload, bool replace) {
  *this = {};
  local = QString::fromStdString(result.job.source);
  remote = QString::fromStdString(result.job.target);
  QMap<QString, Item> files;
  QMap<QString, QString> spelling;
  QSet<QString> unsafe, omitted;
  for (int side : {0, 1}) {
    const auto &entries = side ? result.remote : result.entries;
    const auto &dir = side ? remote : local;
    const auto prefix = dir.isEmpty() ? QString() : dir + "/";
    for (const auto &file : entries) {
      const auto full = QString::fromStdString(file.path);
      if (!full.startsWith(prefix) || full.size() == prefix.size() ||
          full.toStdString() != file.path ||
          (!file.directory && file.digest.size() != 64))
        return false;
      auto name = full.mid(prefix.size());
      auto key = folded(name);
      auto &stored = spelling[key];
      if (!stored.isEmpty() && stored != name)
        unsafe.insert(key);
      stored = name;
      auto &entry = files[name].sides[side];
      if (entry)
        return false;
      entry = &file;
    }
  }
  // QMap places a path before its children. Propagate both file-vs-directory
  // and case/normalization collisions down the tree. Never merge ambiguous
  // roots.
  for (auto it = files.cbegin(); it != files.cend(); ++it) {
    const auto &name = it.key();
    const auto base = parent(name);
    if (omitted.contains(base) || privateCopy(name.section('/', -1))) {
      omitted.insert(name);
      ++excluded;
      continue;
    }
    const auto *a = it->sides[0];
    const auto *b = it->sides[1];
    if (!base.isEmpty()) {
      const auto dir = files.constFind(base);
      if (dir == files.cend() ||
          (a && (!dir->sides[0] || !dir->sides[0]->directory)) ||
          (b && (!dir->sides[1] || !dir->sides[1]->directory)))
        return false;
    }
    Row row;
    row.name = name;
    row.folder = (a ? a : b)->directory;
    row.blocked = unsafe.contains(folded(name)) ||
                  unsafe.contains(folded(base)) ||
                  (a && b && a->directory != b->directory);
    if (row.blocked)
      unsafe.insert(folded(name));
    else if (a && b && (a->directory || a->digest == b->digest)) {
      ++same;
      continue;
    }
    if (a) {
      row.mac = QString::fromStdString(a->digest);
      row.localSize = qint64(a->size);
    }
    if (b) {
      row.windows = QString::fromStdString(b->digest);
      row.remoteSize = qint64(b->size);
    }
    row.replace = a && b && !row.blocked;
    row.upload = a && !row.blocked && upload && (!b || replace);
    row.download = b && !row.blocked && (!a || replace);
    if (!row.replace)
      row.choice = row.upload ? ToWindows : row.download ? ToMac : Skip;
    rows.append(std::move(row));
  }
  return true;
}
bool FolderDiff::choose(int index, int direction) {
  if (index < 0 || index >= rows.size())
    return false;
  auto &row = rows[index];
  if (direction != Skip && !(direction == ToWindows && row.upload) &&
      !(direction == ToMac && row.download))
    return false;
  // Skipping a missing parent skips its children. Selecting a child
  // also selects its required directories.
  if (direction == Skip && row.folder) {
    const auto prefix = row.name + "/";
    for (auto &child : rows)
      if (child.name.startsWith(prefix))
        child.choice = Skip;
  } else if (direction != Skip) {
    for (int n = 0; n < index; ++n) {
      auto &p = rows[n];
      if (p.folder && row.name.startsWith(p.name + "/"))
        p.choice = Direction(direction);
    }
  }
  row.choice = Direction(direction);
  return true;
}
QVariantList FolderDiff::view() const {
  QVariantList values;
  values.reserve(rows.size());
  for (const auto &r : rows) {
    values.append(QVariantMap{{"name", r.name},
                              {"mac", r.mac.left(12)},
                              {"windows", r.windows.left(12)},
                              {"localSize", r.localSize},
                              {"remoteSize", r.remoteSize},
                              {"folder", r.folder},
                              {"blocked", r.blocked},
                              {"replace", r.replace},
                              {"upload", r.upload},
                              {"download", r.download},
                              {"choice", int(r.choice)}});
  }
  return values;
}
std::deque<FileJob> FolderDiff::jobs() const {
  std::deque<FileJob> out;
  for (const auto &r : rows) {
    if (r.choice == Skip || r.blocked)
      continue;
    bool down = r.choice == ToMac;
    auto source = path(down ? remote : local, r.name).toStdString();
    auto target = path(down ? local : remote, r.name).toStdString();
    if (r.folder)
      out.push_back({down ? FileOp::LocalFolder : FileOp::RemoteFolder, target,
                     target, true});
    else
      out.push_back({down ? FileOp::Download : FileOp::Upload, source, target,
                     false, (down ? r.mac : r.windows).toStdString(),
                     (down ? r.windows : r.mac).toStdString()});
  }
  return out;
}
