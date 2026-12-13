#include "Viewer.h"
#include "policy.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QtEndian>

namespace {
using J = QJsonObject;
J denied(QString code, bool uncertain = false) {
  J value{{"ok", false}, {"error", code}};
  if (uncertain)
    value["uncertain"] = true;
  return value;
}
bool writes(QString action) {
  static const QSet<QString> changes{"activate", "focus",   "setValue",
                                     "invoke",   "toggle",  "select",
                                     "expand",   "collapse"};
  return changes.contains(action);
}
} // namespace
void Viewer::setupAutomation() {
  broker.changed = [this] {
    emit clientsChanged();
    emit changed();
  };
  broker.request = [this](QString key, J args, AgentBridge::Done cb) {
    automationCall(key, std::move(args), std::move(cb));
  };
  broker.cancel = [this](QString key) {
    if (pending.key == key)
      cancelAutomation("revoked");
  };
}
QString Viewer::enableAgent(QString name, bool input, bool capture,
                            QVariantList ids) {
  if (!connected() || automationPaused || !(rights & zeph::Inspect) ||
      (input && !(rights & zeph::Automate)) ||
      (capture && !(rights & zeph::CaptureWindow)))
    return {};
  QSet<int> windows;
  for (auto id : ids) {
    auto row = sources.value(id.toInt());
    if (row.isEmpty() || row["app"].toString().isEmpty())
      return {};
    windows.insert(id.toInt());
  }
  return broker.issue(name, input, capture, windows);
}
void Viewer::disableAgent(QString key) { broker.revoke(key); }
void Viewer::pauseAgents(bool value) {
  if (automationPaused == value)
    return;
  automationPaused = value;
  if (value)
    cancelAutomation("paused");
  for (auto &[_, a] : agents)
    configure(*a);
  emit changed();
}
void Viewer::cancelAutomation(QString why, bool notify) {
  if (!pending.op)
    return;
  if (notify && peer && epoch)
    send({{"action", "agentCancel"}, {"cancel", qint64(pending.op)}});
  finishAutomation(denied(why, pending.writing));
}
void Viewer::finishAutomation(J result) {
  auto current = std::move(pending);
  pending = {};
  if (!current.op)
    return;
  const auto status = result["ok"].toBool()
                          ? QStringLiteral("OK")
                          : result["error"].toString().left(48);
  audit.prepend(QDateTime::currentDateTime().toString("hh:mm:ss") +
                (current.key.startsWith("AX:") ? "   AX   " : "   MCP   ") +
                current.action + "   " + status);
  while (audit.size() > 40)
    audit.removeLast();
  emit changed();
  if (current.writing && !current.key.startsWith("AX:") &&
      (result["ok"].toBool() || result["uncertain"].toBool()))
    localAction("invalidateAX", current.target);
  if (current.done)
    current.done(result);
}
void Viewer::automationTick() {
  if (pending.op && pending.expiry.hasExpired())
    cancelAutomation("timeout");
}
void Viewer::automationCall(QString client, J args, AgentBridge::Done done) {
  static const QSet<QString> reads{"windows", "tree",  "find",
                                   "state",   "caret", "screenshot"};
  auto action = args.value("action").toString();
  bool change = writes(action);
  if (!connected() || !peer || automationPaused || !(rights & zeph::Inspect) ||
      (!change && !reads.contains(action)) ||
      (change && (!(rights & zeph::Automate) || suspended)) ||
      (action == "screenshot" && !(rights & zeph::CaptureWindow))) {
    done(denied("denied-or-paused"));
    return;
  }
  if (pending.op) {
    done(denied("busy"));
    return;
  }
  if (action != "windows" &&
      (args.value("epoch").toInteger() != qint64(epoch) ||
       args.value("id").toInt() <= 0 ||
       args.value("geometry").toInteger() <= 0)) {
    done(denied("stale-window"));
    return;
  }
  args.remove("epoch");
  J call{{"action", "agent"},
         {"id", args.take("id")},
         {"geometry", args.take("geometry")}};
  call["request"] = args;
  auto op = send(call);
  if (!op) {
    done(denied("send-failed"));
    return;
  }
  pending = {client, action,
             op,     std::move(done),
             {},     QDeadlineTimer(action == "screenshot" ? 20000 : 7500),
             change, call["id"].toInt()};
  emit changed();
}
void Viewer::automationReply(const J &j) {
  if (!pending.op || j["op"].toInteger() != qint64(pending.op))
    return;
  if (j["type"] == "agentChunk") {
    auto data = j["data"].toString().toLatin1();
    if (pending.action != "screenshot" || !(rights & zeph::CaptureWindow) ||
        data.isEmpty() || data.size() > 32768 ||
        pending.image.size() + data.size() > 12 * 1024 * 1024 ||
        j.value("offset").toInteger(-1) != pending.image.size())
      return cancelAutomation("invalid-image");
    pending.image += data;
    return;
  }
  auto result = j.value("result").toObject();
  if (pending.action != "tree" || !pending.key.startsWith("AX:") ||
      !(rights & zeph::Automate) || !prefs.value("axInput").toBool())
    result.remove("refreshActionsMs");
  if (result["ok"].toBool() && pending.action == "screenshot") {
    auto png = QByteArray::fromBase64(pending.image,
                                      QByteArray::AbortOnBase64DecodingErrors);
    const auto width = result["width"].toInt(),
               height = result["height"].toInt();
    if (!(rights & zeph::CaptureWindow) || result["mimeType"] != "image/png" ||
        result["bytesBase64"].toInteger() != pending.image.size() ||
        png.size() < 33 || !png.startsWith("\211PNG\r\n\032\n") ||
        png.mid(12, 4) != "IHDR" || width < 1 || height < 1 ||
        qint64(width) * height > 16777216 ||
        qFromBigEndian<quint32>(png.constData() + 16) != quint32(width) ||
        qFromBigEndian<quint32>(png.constData() + 20) != quint32(height))
      return finishAutomation(denied("invalid-image"));
    result["data"] = QString::fromLatin1(pending.image);
  } else
    result.remove("data");
  result["epoch"] = qint64(epoch);
  finishAutomation(result);
}
void Viewer::readAX(Agent &a, J packet) {
  auto app = a.app;
  auto id = packet["id"].toInt();
  auto row = sources.value(id);
  if (!isFusion || app.isEmpty() || !visibleSource(row) ||
      app != row["app"].toString() || packet["geometry"] != row["geometry"] ||
      packet["epoch"] != row["epoch"] || packet["track"] != row["track"] ||
      packet["inputVersion"].toInteger() != inputVersion ||
      !prefs.value("axEnabled").toBool())
    return;
  const auto query = packet["query"].toInteger();
  if (query <= 0)
    return;
  J request = packet.value("request").toObject();
  auto action = request["action"].toString();
  bool change = writes(action);
  if ((change && !prefs.value("axInput").toBool()) ||
      (!change && action != "tree" && action != "caret"))
    return;
  for (auto key : {"epoch", "id", "geometry"})
    request[key] = row[key];
  automationCall(
      "AX:" + QString::number(id), request,
      [this, app, id, row, action, query, version = inputVersion,
       generation = viewerGeneration,
       owner = QPointer<QProcess>(&a.process)](J value) {
        auto it = agents.find(app);
        auto actual = sources.value(id);
        // A replacement agent can start its local query counter at 1 for
        // the very same window, geometry and session. Bind to its lifetime.
        if (!owner || it == agents.end() || generation != viewerGeneration ||
            !visibleSource(actual) || actual["app"] != row["app"] ||
            &it->second->process != owner.data() || version != inputVersion ||
            actual["geometry"] != row["geometry"] ||
            actual["track"] != row["track"] || actual["epoch"] != row["epoch"])
          return;
        if (automationPaused || !(rights & zeph::Inspect) ||
            !prefs.value("axEnabled").toBool())
          value = denied("revoked");
        write(*it->second, QJsonDocument(J{{"type", "accessibility"},
                                           {"id", id},
                                           {"geometry", row["geometry"]},
                                           {"track", row["track"]},
                                           {"epoch", row["epoch"]},
                                           {"action", action},
                                           {"query", query},
                                           {"result", value}})
                               .toJson(QJsonDocument::Compact));
      });
}
