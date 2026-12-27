#include "quick-scope.h"
#include "../../ui/CatalogArtwork.h"
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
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
  // Pins are local display preferences, independent of the permissions
  // transaction. Reading the list cannot restore or create any grants.
  try {
    const auto raw = home.state.empty() ? std::string{} : readPrivate(home.state / L"app-pins.dat");
    const auto saved = QJsonDocument::fromJson(QByteArray::fromStdString(raw)).array();
    for (const auto &entry : saved) {
      const auto key = entry.toString();
      if (!key.isEmpty() && key.size() <= 512 && !pins.contains(key))
        pins.append(key);
      if (pins.size() == 128)
        break;
    }
  } catch (...) {
    pins.clear();
  }
  // Test and smoke runs can never inspect a real desktop.
  shellIcons = !scan && QGuiApplication::platformName() == "windows";
  if (shellIcons)
    scan = scopeApplications;
  // Reuse the session catalog's asynchronous extractor. Deliver just the
  // artwork, never replace a card under a pressed pointer or edit a grant.
  artworkTimer.setInterval(125);
  connect(&artworkTimer, &QTimer::timeout, this, [this] {
    if (!images || browsing.valid() || ++polls > 80) {
      artworkTimer.stop();
      return;
    }
    images->icons.collect(images->apps);
    bool changed = false;
    for (auto &[key, app] : images->apps) {
      if (app.icon.empty())
        continue;
      const auto url = zeph::artwork::dataUrl(QString::fromStdWString(app.icon));
      app.icon.clear();
      if (!url.isEmpty()) {
        artwork.insert(QString::fromStdWString(key), url);
        changed = true;
      }
    }
    if (changed)
      Q_EMIT artworkChanged();
  });
  timer.setInterval(40);
  connect(&timer, &QTimer::timeout, this, &QuickScope::complete);
  browser.setInterval(80);
  connect(&browser, &QTimer::timeout, this, [this] {
    if (!browsing.valid() || browsing.wait_for(0s) != std::future_status::ready)
      return;
    browser.stop();
    libraryRows.clear();
    try {
      const auto applications = browsing.get();
      artwork.clear();
      for (const auto &app : applications) {
        const auto access = app.access(home.prefs);
        const bool canAdmin = images && images->apps.contains(app.key) &&
                              adminCandidate(images->apps.at(app.key));
        libraryRows << QVariantMap{{"label", QString::fromStdWString(app.label)},
             {"adminLaunch", canAdmin},
             {"iconKey", QString::fromStdWString(app.key)},
             {"live", app.live}, {"installed", app.installed}, {"configured", app.configured},
             {"hidden", access.flags[ScopeApplication::Hidden].checked},
             {"noLaunch", access.flags[ScopeApplication::NoLaunch].checked},
             {"inspect", access.flags[ScopeApplication::Inspect].checked},
             {"capture", access.flags[ScopeApplication::Capture].checked}};
      }
      if (images) {
        polls = 0;
        artworkTimer.start();
      }
    } catch (...) {
      libraryRows.clear();
    }
    Q_EMIT libraryChanged();
  });
}
QStringList QuickScope::recent() const {
  std::scoped_lock lock(home.libraryMutex);
  QStringList result;
  for (const auto &app : home.openedApps)
    result.append(QString::fromStdWString(app.key));
  return result;
}
QVariantList QuickScope::recentApps() const {
  std::scoped_lock lock(home.libraryMutex);
  QVariantList rows;
  for (const auto &app : home.openedApps) {
    if (app.label.empty())
      continue;
    const auto key = QString::fromStdWString(app.key);
    rows << QVariantMap{{"key", key}, {"title", QString::fromStdWString(app.label)},
                        {"icon", libraryIcon(key)}};
    if (rows.size() == 6)
      break;
  }
  return rows;
}
void QuickScope::publishRecent() {
  if (home.libraryDirty.exchange(false))
    Q_EMIT recentChanged();
}
void QuickScope::runAsAdministrator(const QString &key) {
  // Only local tiles from a completed Shell scan. A shared session must
  // use the remote action with its own current launch and control grants.
  if (home.access != ShareAccess::Idle || !images || scanning() || editing ||
      key.isEmpty() || !images->apps.contains(key.toStdWString()))
    return Q_EMIT adminNotice("unavailable");
  if (adminRequest)
    return Q_EMIT adminNotice("busy");
  adminRequest = requestAdminLaunch(images->apps.at(key.toStdWString()));
  if (!adminRequest)
    return Q_EMIT adminNotice("failed");
  checkAdminLaunch();
}
void QuickScope::checkAdminLaunch() {
  const auto result = adminRequest->load();
  if (result == AdminResult::Waiting)
    return QTimer::singleShot(120, this, &QuickScope::checkAdminLaunch);
  adminRequest.reset();
  if (result != AdminResult::Submitted)
    Q_EMIT adminNotice(result == AdminResult::Cancelled ? "cancelled" : "failed");
}
bool QuickScope::togglePin(const QString &key) {
  if (home.state.empty() || key.isEmpty() || key.size() > 512 ||
      std::none_of(libraryRows.cbegin(), libraryRows.cend(), [&](const QVariant &item) {
        return item.toMap().value("iconKey") == key;
      }))
    return false;
  auto next = pins;
  if (!next.removeAll(key)) {
    if (next.size() == 128)
      return false;
    next.prepend(key);
  }
  const QJsonDocument doc(QJsonArray::fromStringList(next));
  if (!writePrivate(home.state / L"app-pins.dat", doc.toJson(QJsonDocument::Compact).toStdString()))
    return false;
  pins = std::move(next);
  Q_EMIT pinsChanged();
  return true;
}
void QuickScope::browse() {
  if (scanning() || editing || !scan)
    return;
  try {
    artworkTimer.stop();
    auto previous = std::move(images);
    if (shellIcons)
      images = std::make_shared<ScopeArtwork>();
    browsing = std::async(std::launch::async,
        [read = scan, options = home.prefs, next = images, old = std::move(previous)]() mutable {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
      struct Apartment {
        ~Apartment() { winrt::uninit_apartment(); }
      } apartment;
      old.reset();
      return next ? scopeLibrary(options, next.get()) : read(options);
    });
    browser.start();
  } catch (...) {
    libraryRows.clear();
  }
  Q_EMIT libraryChanged();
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
