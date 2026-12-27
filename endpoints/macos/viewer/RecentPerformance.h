#pragma once
#include <QJsonObject>
#include <QMap>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <array>

// One observation per completed control request, including timeouts. A QoS
// report can arrive multiple times for one control response. Sampling those
// reports would overweight stale values while the connection is congested.
struct ControlSamples {
  static constexpr qint64 timeoutMs = 4000;
  QMap<int, quint32> counts;
  quint32 replies{}, timeouts{};

  void observe(qint64 ms) {
    if (ms > timeoutMs)
      ++timeouts;
    else if (ms >= 0) {
      ++counts[int(ms)];
      ++replies;
    }
  }

  void summarize(QVariantMap &out) const {
    out.remove("medianMs");
    out.remove("p95Ms");
    out["replies"] = replies;
    out["timeouts"] = timeouts;
    quint64 total = 0;
    for (auto i = counts.cbegin(); i != counts.cend(); ++i) {
      total += i.value();
      if (total * 2 >= replies && !out.contains("medianMs"))
        out["medianMs"] = i.key();
      if (total * 100 >= quint64(replies) * 95) {
        out["p95Ms"] = i.key();
        break;
      }
    }
  }
};

// Split at measured ICE transport changes. Freeze each finished histogram
// as scalars. Keep aggregate percentiles across the entire connection.
struct ControlHistory : ControlSamples {
  ControlSamples part;
  QVariantList sections;
  quint32 changes{};
  void route(const QString &kind, qint64 atMs) {
    if (kind.isEmpty() || kind == "unknown" || atMs < 0) return;
    if (!sections.isEmpty()) {
      auto last = sections.last().toMap();
      if (last.value("route") == kind) return;
      part.summarize(last);
      sections.last() = last;
      ++changes;
      part = {};
    }
    if (sections.size() == 8) sections.removeFirst();
    sections.append(QVariantMap{{"route", kind}, {"atMs", atMs}});
  }
  void observe(qint64 ms) {
    ControlSamples::observe(ms);
    if (!sections.isEmpty()) part.observe(ms);
  }
  void summarize(QVariantMap &out) const {
    ControlSamples::summarize(out);
    out["routeChanges"] = changes;
    out.remove("pathSections");
    if (sections.size() < 2) return;
    auto list = sections;
    auto last = list.last().toMap();
    part.summarize(last);
    list.last() = last;
    out["pathSections"] = list;
  }
};

// Viewer-thread only. No pixels, titles, IDs, wall clock, strings from peers
// or per-frame allocations. A gap without observations is not a zero sample.
// atMs is relative to startConnection, including for a delayed host report.
class RecentPerformance {
public:
  static constexpr int periodMs = 200;
  static constexpr int capacity = 30000 / periodMs;
  struct Bucket {
    qint64 atMs{-1};
    int modes{}, received{}, shown{}, focusGains{}, focusLosses{};
    int activateConfirmed{}, foregroundDenied{}, linkHolds{}, linkReturns{};
    int reports{}, shortSendSamples{};
    int excessPeakMs{-1};
    qint64 controlPeakMs{-1};
    double rttPeakMs{-1}, packetSendPeakMs{-1}, shortSendPeakMs{-1};
    double encoderMinKbps{-1}, encoderMaxKbps{-1}, mediaKbps{-1};

    static int shortSamples(const QJsonObject &row) {
      const int n = row["shortSendSamples"].toInt();
      const double peak = row["shortSendPeakMs"].toDouble(-1);
      return n > 0 && n <= 8 && peak >= 0 && peak <= 60000 ? n : 0;
    }

    void sender(const QJsonObject &row) {
      const auto maximum = [](double &peak, const QJsonValue &field) {
        const auto ms = field.toDouble(-1);
        if (ms >= 0 && ms <= 60000)
          peak = std::max(peak, ms);
      };
      maximum(rttPeakMs, row["rtt"]);
      maximum(packetSendPeakMs, row["packetSendMs"]);
      if (const int count = shortSamples(row)) {
        shortSendSamples += count;
        shortSendPeakMs = std::max(shortSendPeakMs, row["shortSendPeakMs"].toDouble());
      }
      const auto kbps = row["encoderKbps"].toDouble(-1);
      if (kbps > 0 && kbps <= 64000) {
        encoderMaxKbps = std::max(encoderMaxKbps, kbps);
        if (encoderMinKbps < 0 || kbps < encoderMinKbps)
          encoderMinKbps = kbps;
      }
    }

    QVariantMap exportValues() const {
      QVariantMap out{{"atMs", atMs}, {"modes", modes}};
      const auto count = [&](const char *name, int n) {
        if (n)
          out[name] = n;
      };
      count("received", received);
      count("shown", shown);
      count("focusGains", focusGains);
      count("focusLosses", focusLosses);
      count("activateConfirmed", activateConfirmed);
      count("foregroundDenied", foregroundDenied);
      count("linkHolds", linkHolds);
      count("linkReturns", linkReturns);
      count("reports", reports);
      count("shortSendSamples", shortSendSamples);
      const auto metric = [&](const char *name, auto v) {
        if (v >= 0)
          out[name] = v;
      };
      metric("excessPeakMs", excessPeakMs);
      metric("controlPeakMs", controlPeakMs);
      metric("rttPeakMs", rttPeakMs);
      metric("packetSendPeakMs", packetSendPeakMs);
      metric("shortSendPeakMs", shortSendPeakMs);
      metric("encoderMinKbps", encoderMinKbps);
      metric("encoderMaxKbps", encoderMaxKbps);
      metric("mediaKbps", mediaKbps);
      return out;
    }
  };

  void advance(qint64 ms) {
    const auto tick = ms / periodMs;
    if (tick < last || tick - last >= capacity)
      ring.fill({});
    else
      for (auto t = last + 1; t <= tick; ++t)
        ring[t % capacity] = {};
    last = tick;
  }
  Bucket &sample(qint64 ms, bool fusion, bool preview) {
    advance(ms);
    auto &b = ring[last % capacity];
    b.atMs = last * periodMs;
    b.modes |= preview ? 4 : fusion ? 2 : 1;
    return b;
  }
  QVariantList values(qint64 ms) const {
    QVariantList result;
    const auto now = ms / periodMs;
    for (auto t = std::max<qint64>(0, now - capacity + 1); t <= now; ++t) {
      const auto &b = ring[t % capacity];
      if (b.atMs == t * periodMs)
        result.append(b.exportValues());
    }
    return result;
  }

private:
  std::array<Bucket, capacity> ring{};
  qint64 last{-1};
};
