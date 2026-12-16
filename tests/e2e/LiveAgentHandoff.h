#pragma once
#include "agent-invitation.h"

// This opt-in interactive run uses the actual Viewer, command-line MCP
// client, Windows host and a separate, disposable Windows workspace. Only
// the UIA fixture is edited. Application probes log counts, never UI text.
void ViewerTests::liveAgentHandoff() {
  using J = QJsonObject;
  using A = QJsonArray;
  const auto address = qEnvironmentVariable("ZP_TEST_AGENT_ADDRESS");
  const auto token = qEnvironmentVariable("ZP_TEST_AGENT_SAMPLE");
  if (address.isEmpty())
    QSKIP("Requires a trusted Windows test workspace and live UIA fixtures");
  QVERIFY(QRegularExpression("^[a-f0-9]{6,24}$").match(token).hasMatch());
  Viewer v;
  v.setPreference("lanKey", true);
  v.setPreference("rememberDevices", true);
  v.setPreference("axInput", false);
  v.setPreference("axEnabled", false);
  v.connectHost(address);
  QVERIFY(QTest::qWaitFor([&] { return v.checkCodes() || !v.busy(); }, 35000));
  QVERIFY2(v.checkCodes(), qPrintable(v.status()));
  qInfo().noquote() << "PAIR" << v.comparison;
  v.confirmPeer();
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.busy(); }, 95000));
  QVERIFY2(v.connected() && v.trusted(), qPrintable(v.status()));
  const auto initial = v.peerKey, original = v.deviceKey();
  const auto since = v.trustSince;
  qInfo() << "initial-grants" << v.rights << "saved" << v.trustScope;
  QVERIFY((v.trustScope & zeph::agentRights) == 0);
  QVERIFY2(zeph::granted(v.rights, zeph::agentSession(true, true)),
           "Enable queries, actions, screenshots, background and One agent "
           "connection for this test only. Scroll to the last Agent row.");
  QVERIFY(QTest::qWaitFor([&] { return v.canHandOff(); }, 8000));
  auto grant = v.handOffAgent("Zephpane QA One-shot", true, true);
  QVERIFY(!grant.isEmpty() && !v.connected() && v.singleAgent());
  v.observeDevices(true);
  const bool advertised =
      QTest::qWaitFor([&] { return !v.liveEndpoint(original).isEmpty(); }, 7000);
  qInfo() << "signed-discovery" << advertised;
  McpTestClient agent;
  QVERIFY(agent.start(v.clients().first().toMap()));
  auto status = [&] { return agent.call("devices")["devices"].toArray().at(0).toObject(); };
  auto entry = status();
  QVERIFY(entry["available"].toBool() && entry["device"].toString() == grant);
  QVERIFY(!agent.call("connect", {{"device", "other"}})["ok"].toBool());
  QVERIFY(agent.call("connect", {{"device", grant}})["ok"].toBool());
  QVERIFY(QTest::qWaitFor([&] { return v.connected() || !v.singleAgent() || v.checkCodes(); },
                          30000));
  QVERIFY2(v.connected() && !v.checkCodes() && v.quickPair, qPrintable(v.status()));
  QCOMPARE(v.peerKey, initial);
  QCOMPARE(v.trustSince, since);
  QCOMPARE(v.rights, zeph::agentSession(true, true));
  QCOMPARE(status()["state"].toString(), "connected");
  QVERIFY(v.inBackground() && v.agents.empty());
  QVERIFY(!v.opening() && v.startup().contains("background"));
  QVERIFY(!agent.call("connect", {{"device", grant}})["ok"].toBool());
  qInfo() << "independent-background" << v.routeKind() << "no-surfaces" << v.agents.empty();
  QTest::qWait(3400);
  auto windows = agent.call("windows");
  QVERIFY(windows["ok"].toBool());
  auto find = [&](const QString &needle) {
    if (windows["truncated"].toBool())
      return J{};
    J result;
    for (auto item : windows["windows"].toArray()) {
      const auto row = item.toObject();
      if (!row["title"].toString().contains(needle, Qt::CaseInsensitive))
        continue;
      // A modal owner, another sample with a similar title or a second
      // fixture makes the destination ambiguous. Never pick the first row.
      if (!result.isEmpty() || !row["enabled"].toBool())
        return J{};
      result = {{"id", row["id"]}, {"epoch", row["epoch"]},
                {"geometry", row["geometry"]}};
    }
    return result;
  };
  auto call = [&](QString name, J target, J args = {}) {
    for (const auto &k : args.keys())
      target[k] = args[k];
    return agent.call(name, target);
  };
  auto clear = find("Zephpane UIA synthetic clear");
  auto masked = find("Zephpane UIA synthetic masked");
  QVERIFY(!clear.isEmpty() && !masked.isEmpty());
  auto batch = agent.call("inspect_many", {{"targets", A{clear, masked}}});
  auto rows = batch["items"].toArray();
  QCOMPARE(rows.size(), 2);
  QVERIFY(rows[0].toObject()["ok"].toBool() && rows[1].toObject()["ok"].toBool());
  QVERIFY(!QJsonDocument(batch).toJson().contains("SuppressedTestMarker"));
  QVERIFY(call("action", clear, {{"action", "activate"}})["ok"].toBool());
  auto tree = call("controls", clear, {{"action", "tree"}});
  QVERIFY(tree["ok"].toBool());
  auto element = [&](QString role) {
    for (auto item : tree["nodes"].toArray()) {
      const auto row = item.toObject();
      if (row["role"] == role && (role != "Button" || row["name"] == "Synthetic Invoke"))
        return row["element"].toString();
    }
    return QString{};
  };
  const auto edit = element("Edit"), button = element("Button");
  QVERIFY(!edit.isEmpty() && !button.isEmpty());
  QVERIFY(call("action", clear, {{"action", "invoke"}, {"element", button}})["ok"].toBool());
  QVERIFY(call("action", clear, {{"action", "focus"}, {"element", edit}})["ok"].toBool());
  auto filtered = call("controls", clear, {{"action", "find"}, {"role", "Edit"},
                                           {"focused", true}});
  QVERIFY(filtered["ok"].toBool());
  QCOMPARE(filtered["nodes"].toArray().size(), 1);
  auto focusedEdit = filtered["nodes"].toArray().first().toObject();
  QVERIFY(focusedEdit["focused"].toBool() && !focusedEdit.contains("value"));
  auto limited = call("controls", clear, {{"action", "tree"}, {"limit", 1}});
  QVERIFY(limited["truncated"].toBool() && limited["truncatedBy"] == "limit");
  qInfo() << "focus filter and limit reason verified";
  auto sample = "Zephpane-" + token;
  QVERIFY(call("action", clear, {{"action", "setValue"}, {"element", edit},
                                {"text", sample}})["ok"].toBool());
  tree = call("controls", clear, {{"action", "find"}, {"role", "Edit"}});
  const auto check = call("controls", clear, {{"action", "state"}, {"element", element("Edit")}});
  QVERIFY(check["ok"].toBool() && check["node"].toObject()["value"] == sample);
  QVERIFY(call("capture", clear)["ok"].toBool());
  const auto image = QImage::fromData(agent.image, "PNG");
  QVERIFY(!image.isNull());
  const J region{{"x", 20}, {"y", 140}, {"width", 92}, {"height", 32}};
  QVERIFY(call("capture", clear, {{"region", region}})["ok"].toBool());
  QCOMPARE(QImage::fromData(agent.image, "PNG"), image.copy(20, 140, 92, 32));
  auto shots = agent.call("capture_many", {{"targets", A{clear, masked}}})["items"].toArray();
  QCOMPARE(shots.size(), 2);
  QVERIFY(shots[0].toObject()["ok"].toBool() && !shots[1].toObject()["ok"].toBool());
  v.pauseAgents(true);
  QVERIFY(!agent.call("windows")["ok"].toBool());
  v.pauseAgents(false);
  QVERIFY(agent.call("windows")["ok"].toBool());
  qInfo() << "uia-operations readback capture crop batch protection pause verified";
  const auto apps = qEnvironmentVariable("ZP_TEST_AGENT_APPS").split(',', Qt::SkipEmptyParts);
  const QStringList office{"Note", "Code", "VS", "Word", "Excel", "PPT"};
  const bool officeTrial = apps == office;
  QSet<int> visited;
  int inspected = 0, withFocus = 0;
  if (officeTrial)
    QCOMPARE(token.size(), 16);
  for (auto name : apps) {
    QVERIFY(QRegularExpression("^[A-Za-z]{2,16}$").match(name).hasMatch());
    windows = agent.call("windows");
    QVERIFY(windows["ok"].toBool());
    auto target = find("ZP" + name + token);
    if (name == "Calculator") {
      // Opt in only on an empty test instance in Standard mode.
      for (auto item : windows["windows"].toArray()) {
        const auto row = item.toObject();
        if (row["title"] != "计算器" && row["title"] != "Calculator")
          continue;
        QVERIFY(target.isEmpty());
        target = {{"id", row["id"]}, {"geometry", row["geometry"]},
                  {"epoch", row["epoch"]}};
      }
    }
    if (target.isEmpty()) {
      qInfo() << "app-unavailable" << name;
      continue;
    }
    if (officeTrial) {
      const int id = target["id"].toInt();
      QVERIFY(id > 0 && !visited.contains(id));
      const auto filtered = agent.call("windows", {{"ids", A{id}}});
      const auto rows = filtered["windows"].toArray();
      QVERIFY(filtered["ok"].toBool() && rows.size() == 1);
      const auto row = rows.first().toObject();
      const QRegularExpression pattern("^[*●•·\\s]*ZP" + name + token + "(?:[.\\s]|$)");
      QVERIFY(row["id"] == target["id"] && row["epoch"] == target["epoch"] &&
              row["geometry"] == target["geometry"] && row["enabled"] == true &&
              row["capture"] == false && pattern.match(row["title"].toString()).hasMatch());
      visited.insert(id);
    }
    auto activated = call("action", target, {{"action", "activate"}})["ok"].toBool();
    QTest::qWait(400);
    auto ui = call("controls", target, {{"action", "tree"}, {"limit", 220}, {"depth", 20}});
    auto nodes = ui["nodes"].toArray();
    int buttons = 0, edits = 0, menus = 0, tabs = 0;
    auto lookup = [](const A &items, QString id, QString label = {}) {
      for (auto item : items) {
        auto n = item.toObject();
        if ((!id.isEmpty() && n["automationId"] == id) ||
            (!label.isEmpty() && n["name"] == label))
          return n;
      }
      return J{};
    };
    for (auto item : nodes) {
      auto role = item.toObject()["role"].toString();
      buttons += role == "Button";
      edits += role == "Edit" || role == "Document";
      menus += role.startsWith("Menu");
      tabs += role == "TabItem";
    }
    qInfo() << "app-tree" << name << ui["ok"].toBool() << nodes.size()
            << "active" << activated << "buttons edit menu tabs" << buttons << edits
            << menus << tabs << "cut" << ui["truncated"].toBool()
            << ui["truncatedBy"].toString();
    if (activated && office.contains(name)) {
      const auto result = call("controls", target,
                               {{"action", "find"}, {"focused", true}});
      const auto actual = result["nodes"].toArray();
      int editors = 0;
      for (auto entry : actual) {
        auto row = entry.toObject();
        QVERIFY(row["focused"].toBool() && !row.contains("value"));
        editors += row["role"] == "Document" || row["role"] == "Edit";
      }
      qInfo() << "app-focused" << name << result["ok"].toBool()
              << actual.size() << editors << result["truncatedBy"].toString();
      if (officeTrial) {
        const auto front = agent.call("windows", {{"ids", A{target["id"]}}, {"foreground", true}});
        const auto matches = front["windows"].toArray();
        const bool same = front["ok"].toBool() && matches.size() == 1 &&
                          matches.first().toObject()["id"] == target["id"];
        if (same && ui["ok"].toBool() && !nodes.isEmpty() && result["ok"].toBool()) {
          ++inspected;
          withFocus += !actual.isEmpty();
        }
        qInfo() << "app-front" << name << same;
      }
    }
    auto invoke = [&](J node) {
      if (!activated || !node["actions"].toArray().contains("invoke"))
        return false;
      return call("action", target, {{"action", "invoke"},
                                     {"element", node["element"]}})["ok"].toBool();
    };
    if (name == "Calculator") {
      auto matches = [&](const A &items, QString value) {
        auto result = lookup(items, "CalculatorResults");
        return result["name"].toString().simplified().section(' ', -1) == value ||
               result["value"].toString() == value;
      };
      bool ok = matches(nodes, "0");
      for (auto id : {"num7Button", "plusButton", "num2Button", "equalButton"}) {
        ok = ok && invoke(lookup(nodes, id));
        QTest::qWait(150);
      }
      const auto r = call("controls", target, {{"action", "find"},
                                                {"automationId", "CalculatorResults"}});
      qInfo() << "calculator-7+2" << ok << matches(r["nodes"].toArray(), "9");
    } else if (name == "Edge") {
      auto hit = call("controls", target, {{"action", "find"}, {"name", "ZPQA Start"}});
      bool ok = invoke(lookup(hit["nodes"].toArray(), {}, "ZPQA Start"));
      auto result = call("controls", target, {{"action", "find"}, {"name", "ZPQA Complete"}});
      qInfo() << "edge-action" << ok << !result["nodes"].toArray().isEmpty();
    } else if (name == "Folder") {
      auto list = call("controls", target, {{"action", "find"}, {"name", "ZPSubfolder"}});
      auto item = lookup(list["nodes"].toArray(), {}, "ZPSubfolder");
      if (activated && item["actions"].toArray().contains("select")) {
        auto selected = call("action", target, {{"action", "select"},
                                                {"element", item["element"]}});
        auto result = call("controls", target, {{"action", "state"},
                                                {"element", item["element"]}});
        qInfo() << "folder-select" << selected["ok"].toBool()
                << result["node"].toObject()["selected"].toBool();
      }
    }
  }
  QVERIFY(agent.call("disconnect")["ok"].toBool());
  QTRY_VERIFY_WITH_TIMEOUT(!v.connected() && !v.singleAgent(), 5000);
  QVERIFY(v.clients().isEmpty() && !QFileInfo::exists(agent.path));
  QVERIFY(v.agents.empty() && v.sources.empty());
  QVERIFY(!v.startup().contains("stopped") && !v.hasLastDiagnostics());
  qInfo() << "agent-release verified";
  if (officeTrial) {
    qInfo() << "office-agent inspected" << inspected << "with-focus" << withFocus;
    QCOMPARE(visited.size(), office.size());
    QCOMPARE(inspected, office.size());
  }
}
