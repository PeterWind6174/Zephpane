#pragma once
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPointF>
#include <QSet>
#include <cmath>
#include <utility>

// Mac frame hints are local presentation state. Exact in-session matching
// remains transient. Only a numeric frame can cross sessions, never a title,
// input target or remote desktop position.
class FusionPlacement {
public:
  using Snapshot = QHash<QByteArray, QPointF>;
  static constexpr int slotsPerApp = 8;

  bool moved(const QJsonObject &row, const QJsonObject &packet, const QString &app) {
    const auto id = row["id"].toInt();
    const auto x = packet["left"].toDouble(1e7);
    const auto y = packet["top"].toDouble(1e7);
    if (id <= 0 || packet["id"] != row["id"] || !eligible(row) ||
        row["app"].toString() != app || packet["track"] != row["track"] ||
        packet["epoch"] != row["epoch"] || packet["geometry"] != row["geometry"] ||
        !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1000000 ||
        std::abs(y) > 1000000 || (!current.contains(id) && current.size() >= limit))
      return false;
    current.insert(id, QPointF(x, y));
    return true;
  }

  // Assign stable slots in opening order. A document rename never affects a
  // slot, and a second window from the same app never covers the first one.
  int windowSlot(const QJsonObject &row) {
    if (!eligible(row))
      return -1;
    const int id = row["id"].toInt();
    const auto app = row["app"].toString();
    auto previous = windows.constFind(id);
    if (previous != windows.constEnd() && previous->first == app)
      return previous->second;
    if (windows.size() >= limit)
      return -1;
    unsigned used{};
    for (const auto &window : std::as_const(windows))
      if (window.first == app)
        used |= 1u << window.second;
    for (int index = 0; index < slotsPerApp; ++index)
      if (!(used & (1u << index))) {
        windows.insert(id, {app, index});
        return index;
      }
    return -1;
  }
  static bool validFrame(const QJsonArray &frame) {
    if (frame.size() != 5)
      return false;
    for (auto field : frame)
      if (!field.isDouble() || !std::isfinite(field.toDouble()))
        return false;
    return frame[0].toInteger(-1) >= 0 && frame[0].toInteger() <= UINT32_MAX &&
           frame[1].toDouble() >= 0 && frame[1].toDouble() <= 1 &&
           frame[2].toDouble() >= 0 && frame[2].toDouble() <= 1 &&
           frame[3].toDouble() >= 80 && frame[3].toDouble() <= 32768 &&
           frame[4].toDouble() >= 40 && frame[4].toDouble() <= 32768;
  }
  void forget(int id) { current.remove(id); windows.remove(id); }
  void displaysChanged() {
    // Absolute points only make sense on the original Mac desktop.
    // Keep app slots, so a second document still gets its own relative
    // frame when we switch to the saved arrangement for the new screens.
    ++desktopRevision;
    current.clear();
    pending.clear();
    consuming = false;
  }
  void reset(Snapshot next = {}) {
    current.clear();
    windows.clear();
    pending = std::move(next);
    consuming = false;
  }

  Snapshot snapshot(const QMap<int, QJsonObject> &rows, bool fusion) const {
    if (!fusion)
      return pending;
    Snapshot result;
    if (current.isEmpty())
      return result;
    QSet<QByteArray> seen;
    for (auto it = rows.cbegin(); it != rows.cend(); ++it) {
      if (!eligible(*it))
        continue;
      const auto fingerprint = match(*it);
      if (seen.contains(fingerprint)) {
        result.remove(fingerprint); // Two indistinguishable windows.
        continue;
      }
      seen.insert(fingerprint);
      if (current.contains(it.key()))
        result.insert(fingerprint, current.value(it.key()));
    }
    return result;
  }

  // Apply at most once, after a fresh agent is actually running. Never
  // trust a placement supplied by a remote source description.
  QJsonObject forAgent(QJsonObject row) {
    row.remove("macOrigin");
    row.remove("macFrame");
    row.remove("macTarget");
    if (pending.isEmpty() || !eligible(row))
      return row;
    if (!consuming) {
      consuming = true;
      until = QDeadlineTimer(15000);
    } else if (until.hasExpired()) {
      pending.clear();
      return row;
    }
    const auto it = pending.find(match(row));
    if (it != pending.end() && current.size() < limit) {
      row.insert("macOrigin", QJsonArray{it->x(), it->y()});
      current.insert(row["id"].toInt(), *it);
      pending.erase(it);
    }
    return row;
  }

  static bool eligible(const QJsonObject &row) {
    return row["id"].toInt() > 0 && !row["app"].toString().isEmpty() &&
           !row["owner"].toInteger() && !row["menu"].toBool() &&
           !row["systemDialog"].toBool() &&
           !row["restricted"].toBool() && !row["activeDialog"].toBool() &&
           row["width"].toInt() > 0 && row["height"].toInt() > 0;
  }
private:
  QByteArray match(const QJsonObject &r) const {
    // Track and source numbers change when a new session starts. Only carry
    // an origin for a matching app, title and desktop geometry. Never carry
    // window titles, screen pixels, or the previous input destination.
    // Snapshots may already be waiting in a wake/reconnect request.
    const QJsonArray fields{QString::number(desktopRevision),
                            r["app"], r["title"], r["display"], r["x"], r["y"],
                            r["width"], r["height"], r["dpi"]};
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
  }
  static constexpr int limit = 128;
  quint64 desktopRevision{};
  QHash<int, QPointF> current;
  QHash<int, QPair<QString, int>> windows;
  Snapshot pending;
  bool consuming{};
  QDeadlineTimer until{0};
};
