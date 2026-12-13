#include "quick-scope.h"
#include <QGuiApplication>
#include <QUuid>
#include <chrono>
#include <utility>
#include <winrt/base.h>

using namespace std::chrono_literals;
namespace {
constexpr std::array fields{"hidden", "noLaunch", "deny", "inspect", "capture"};
static_assert(fields.size() == ScopeApplication::Count);
QString token() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
} // namespace

QuickScope::QuickScope(Workspace &workspace, Scan provider)
    : home(workspace), scan(std::move(provider)) {
  // Test and smoke runs can never inspect a real desktop.
  if (!scan && QGuiApplication::platformName() == "windows")
    scan = scopeApplications;
  timer.setInterval(40);
  connect(&timer, &QTimer::timeout, this, &QuickScope::complete);
}
bool QuickScope::begin() {
  if (editing || !scan)
    return false;
  editing = true;
  initial = draft = home.prefs;
  issue.clear();
  filter.clear();
  if (!worker.valid())
    load(false);
  else
    Q_EMIT statusChanged(); // a cancelled scan must finish before restarting
  return true;
}
void QuickScope::load(bool saveAfter) {
  if (!editing || worker.valid() || issue == "conflict")
    return;
  submitting = saveAfter;
  issue.clear();
  try {
    worker = std::async(std::launch::async, [read = scan, options = draft] {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      struct Apartment {
        ~Apartment() { winrt::uninit_apartment(); }
      } apartment;
      return read(options);
    });
    timer.start();
  } catch (...) {
    submitting = false;
    issue = "load";
  }
  Q_EMIT statusChanged();
}
void QuickScope::complete() {
  if (!worker.valid() || worker.wait_for(0ms) != std::future_status::ready)
    return;
  timer.stop();
  bool ok = false;
  ScopeCatalog next;
  try {
    next = worker.get();
    ok = true;
  } catch (...) {
  }
  if (std::exchange(discarded, false)) {
    if (editing)
      load(false);
    return;
  }
  if (!editing)
    return;
  const bool apply = std::exchange(submitting, false);
  if (!ok) {
    issue = "load";
  } else if (apply && scopeVerified(initial, draft, next)) {
    commit();
    return;
  } else {
    if (apply)
      issue = "changed";
    catalog = std::move(next);
    list();
  }
  Q_EMIT statusChanged();
}
void QuickScope::refresh() { load(false); }
void QuickScope::search(const QString &query) {
  if (!editing)
    return;
  auto next = lower(query.trimmed().left(160).toStdWString());
  if (next != filter) {
    filter = std::move(next);
    list();
  }
}
void QuickScope::list() {
  rows.clear();
  visible.clear();
  for (size_t i = 0; i < catalog.size(); ++i) {
    const auto &app = catalog[i];
    if (!app.matches(filter))
      continue;
    visible.push_back(i);
    rows.push_back(QVariantMap{{"label", QString::fromStdWString(app.label)},
                               {"live", app.live}});
  }
  selected = visible.empty() ? -1 : 0;
  ticket = token();
  Q_EMIT listChanged();
  Q_EMIT selectionChanged();
}
bool QuickScope::choose(int row) {
  if (!editing || loading() || row < 0 || size_t(row) >= visible.size())
    return false;
  selected = row;
  ticket = token();
  Q_EMIT selectionChanged();
  return true;
}
const ScopeApplication *QuickScope::choice() const {
  if (!editing || selected < 0 || size_t(selected) >= visible.size())
    return nullptr;
  return &catalog.at(visible.at(size_t(selected)));
}
QVariantMap QuickScope::item() const {
  auto app = choice();
  if (!app)
    return {};
  auto status = app->access(draft);
  QVariantMap detail{
      {"ticket", ticket},
      {"label", QString::fromStdWString(app->label)},
      {"location",
       QString::fromStdWString(app->path.empty() ? app->key : app->path)},
      {"legacy",
       status.inherited ? QString::fromStdWString(app->legacyId) : QString()},
      {"live", app->live},
      {"framed", app->framed}};
  for (size_t i = 0; i < fields.size(); ++i) {
    const auto name = QString::fromLatin1(fields[i]);
    detail[name] = status.flags[i].checked;
    detail[name + "Editable"] = status.flags[i].editable;
  }
  return detail;
}
bool QuickScope::change(const QString &id, const QString &option,
                        bool enabled) {
  const auto *app = choice();
  if (!app || loading() || id != ticket || issue == "conflict")
    return false;
  for (unsigned i = 0; i < fields.size(); ++i) {
    if (option != QString::fromLatin1(fields[i]))
      continue;
    if (!app->set(draft, i, enabled))
      return false;
    if (issue == "changed")
      issue.clear();
    Q_EMIT selectionChanged();
    Q_EMIT statusChanged();
    return true;
  }
  return false;
}
void QuickScope::save() {
  if (!editing || loading() || !dirty() || issue == "conflict")
    return;
  if (!scopeVerified(initial, draft, {}))
    load(true);
  else
    commit();
}
void QuickScope::commit() {
  try {
    if (home.prefs != initial || home.reloadIfChanged()) {
      issue = "conflict";
    } else if (draft.store(home.state)) {
      home.prefs = std::move(draft);
      home.saved();
      close(true);
      return;
    } else {
      issue = "store";
    }
  } catch (...) {
    issue = "store";
  }
  Q_EMIT statusChanged();
}
void QuickScope::close(bool saved) {
  discarded = worker.valid();
  editing = submitting = false;
  initial = draft = {};
  catalog.clear();
  filter.clear();
  issue.clear();
  list();
  Q_EMIT statusChanged();
  Q_EMIT finished(saved);
}
void QuickScope::cancel() {
  if (editing)
    close(false);
}
