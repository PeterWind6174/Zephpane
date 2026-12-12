#pragma once
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QtTest>

class McpTestClient {
  QProcess process;
  int sequence{};

public:
  using J = QJsonObject;
  using A = QJsonArray;
  QByteArray image;
  QString path;
  ~McpTestClient() { close(); }
  bool start(QVariantMap row) {
    auto config =
        QJsonDocument::fromJson(row["configuration"].toString().toUtf8())
            .object();
    auto args = config["args"].toArray();
    if (args.size() != 2 || args[0] != "--mcp")
      return false;
    path = args[1].toString();
    QFileInfo file(path);
    if (!file.isFile() ||
        file.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther))
      return false;
    process.start(QStringLiteral(ZP_VIEWER_BINARY), {"--mcp", path});
    if (!process.waitForStarted())
      return false;
    auto reply =
        rpc("initialize",
            {{"protocolVersion", "2025-11-25"},
             {"clientInfo", J{{"name", "ZephpaneQA"}, {"version", "1"}}},
             {"capabilities", J{}}});
    if (reply["result"].toObject()["protocolVersion"] != "2025-11-25")
      return false;
    process.write(
        "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
    return rpc("ping").contains("result");
  }
  J rpc(QString method, J params = {}) {
    J req{{"jsonrpc", "2.0"},
          {"id", ++sequence},
          {"method", method},
          {"params", params}};
    auto line = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    if (process.state() != QProcess::Running ||
        process.write(line) != line.size())
      return {};
    if (!QTest::qWaitFor(
            [&] {
              return process.canReadLine() ||
                     process.state() == QProcess::NotRunning;
            },
            26000))
      return {};
    if (!process.canReadLine()) {
      qInfo() << "MCP channel closed" << process.exitCode();
      return {};
    }
    auto reply = QJsonDocument::fromJson(process.readLine()).object();
    return reply["id"].toInt() == sequence ? reply : J{};
  }
  J call(QString name, J args = {}) {
    auto reply =
        rpc("tools/call", {{"name", "zephpane_" + name}, {"arguments", args}});
    auto items = reply["result"].toObject()["content"].toArray();
    image.clear();
    if (items.isEmpty())
      return {};
    if (items.size() > 1 && items[1].toObject()["type"] == "image")
      image = QByteArray::fromBase64(
          items[1].toObject()["data"].toString().toLatin1());
    auto value = QJsonDocument::fromJson(
                     items.first().toObject()["text"].toString().toUtf8())
                     .object();
    if (!value["ok"].toBool())
      qInfo() << "MCP" << name << value["error"].toString();
    return value;
  }
  void close() {
    if (process.state() != QProcess::NotRunning) {
      process.closeWriteChannel();
      if (!process.waitForFinished(1000)) {
        process.kill();
        process.waitForFinished(1000);
      }
    }
  }
};
