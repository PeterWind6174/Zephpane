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

// Mac window origins are local presentation state. They are never a target
// for input, a persisted history, a network message or a Windows move.
class FusionPlacement {
public:
  using Snapshot = QHash<QByteArray, QPointF>;

  void moved(const QJsonObject &row, const QJsonObject &packet, const QString &app) {
    const auto id = row["id"].toInt();
    const auto x = packet["left"].toDouble(1e7);
    const auto y = packet["top"].toDouble(1e7);
    if (id <= 0 || packet["id"] != row["id"] || !eligible(row) ||
        row["app"].toString() != app || packet["track"] != row["track"] ||
        packet["epoch"] != row["epoch"] || packet["geometry"] != row["geometry"] ||
        !std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1000000 ||
        std::abs(y) > 1000000 || (!current.contains(id) && current.size() >= limit))
      return;
    current.insert(id, QPointF(x, y));
  }

  void forget(int id) { current.remove(id); }
  void reset(Snapshot next = {}) {
    current.clear();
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

private:
  static bool eligible(const QJsonObject &row) {
    return row["id"].toInt() > 0 && !row["app"].toString().isEmpty() &&
           !row["owner"].toInteger() && !row["menu"].toBool() &&
           !row["restricted"].toBool() && !row["activeDialog"].toBool() &&
           row["width"].toInt() > 0 && row["height"].toInt() > 0;
  }
  static QByteArray match(const QJsonObject &r) {
    // Track and source numbers change when a new session starts. Only carry
    // an origin for a matching app, title and desktop geometry. Never carry
    // window titles, screen pixels, or the previous input destination.
    const QJsonArray fields{r["app"], r["title"], r["display"], r["x"], r["y"],
                            r["width"], r["height"], r["dpi"]};
    return QCryptographicHash::hash(QJsonDocument(fields).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
  }
  static constexpr int limit = 128;
  QHash<int, QPointF> current;
  Snapshot pending;
  bool consuming{};
  QDeadlineTimer until{0};
};
