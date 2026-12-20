#include "start-menu.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/base.h>

namespace {
constexpr int maxBytes = 512 * 1024;
constexpr int maxPins = 256;

QString known(REFKNOWNFOLDERID folder) {
  PWSTR name{};
  if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_DONT_VERIFY, nullptr, &name)))
    return {};
  const auto directory = QDir::fromNativeSeparators(QString::fromWCharArray(name));
  CoTaskMemFree(name);
  return directory;
}

// Don't resolve link targets, fetch icon paths, contact network shares, or
// expand arbitrary variables from the export. Read only ordinary shortcuts
// in one of the two Start folders. A shortcut with arguments is not an
// unambiguous match for the host executable (browsers, cmd, Explorer, etc).
QString shortcut(QString path, const QString &common, const QString &user) {
  if (path.isEmpty() || path.size() > 1024 || path.contains(QChar::Null))
    return {};
  path = QDir::fromNativeSeparators(path);
  if (!path.endsWith(".lnk", Qt::CaseInsensitive) || path.contains("/../") ||
      path.contains("/./") || path.contains("//"))
    return {};
  for (const auto &root : {common, user}) {
    if (root.size() < 4 || root[1] != ':' ||
        GetDriveTypeW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(root.left(3)).utf16())) != DRIVE_FIXED)
      continue;
    const auto prefix = root == common ? "%ALLUSERSPROFILE%/" : "%APPDATA%/";
    if (path.startsWith(prefix, Qt::CaseInsensitive) ||
        (root == common && path.startsWith("%PROGRAMDATA%/", Qt::CaseInsensitive)))
      path = root + path.mid(path.indexOf('/'));
    const auto directory = root + "/Microsoft/Windows/Start Menu/Programs/";
    if (!path.startsWith(directory, Qt::CaseInsensitive) || path.indexOf(':', 2) >= 0)
      continue;
    // Reject reparse points on the entire path below the known root.
    for (int pos = int(root.size()); pos < path.size();) {
      pos = int(path.indexOf('/', pos + 1));
      const auto component = QDir::toNativeSeparators(pos < 0 ? path : path.left(pos));
      const auto flags = GetFileAttributesW(reinterpret_cast<LPCWSTR>(component.utf16()));
      if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT))
        return {};
      if (pos < 0)
        break;
    }
    const auto native = QDir::toNativeSeparators(path);
    winrt::com_ptr<IShellLinkW> link;
    winrt::com_ptr<IPersistFile> file;
    wchar_t target[2048]{}, args[2048]{};
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(link.put()))) ||
        FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) ||
        FAILED(file->Load(reinterpret_cast<LPCWSTR>(native.utf16()), STGM_READ)) ||
        FAILED(link->GetArguments(args, int(std::size(args)))) || *args ||
        link->GetPath(target, int(std::size(target)), nullptr, SLGP_RAWPATH) != S_OK)
      return {};
    auto exe = QString::fromWCharArray(target);
    if (exe.size() > 3 && exe[1] == ':' && exe[2] == '\\' &&
        exe.endsWith(".exe", Qt::CaseInsensitive))
      return exe;
  }
  return {};
}
} // namespace

StartPins StartPins::parse(const QByteArray &data, const Resolve &resolve) {
  StartPins result;
  if (data.isEmpty() || data.size() > maxBytes)
    return result;
  const auto list = QJsonDocument::fromJson(data).object()["pinnedList"].toArray();
  int seen = 0, order = 0;
  auto visit = [&](auto &&self, const QJsonArray &items, int depth) -> void {
    for (const auto &entry : items) {
      if (++seen > 512 || order >= maxPins)
        return;
      const auto item = entry.toObject();
      if (depth == 0 && item["items"].isArray()) {
        self(self, item["items"].toArray(), depth + 1);
        continue;
      }
      const QString packaged = item["packagedAppId"].toString();
      const QString desktop = item["desktopAppId"].toString();
      const QString link = item["desktopAppLink"].toString();
      if (int(!packaged.isEmpty()) + int(!desktop.isEmpty()) + int(!link.isEmpty()) != 1)
        continue;
      const auto id = !link.isEmpty() ? resolve(link) : !desktop.isEmpty() ? desktop : packaged;
      if (id.isEmpty() || id.size() > 1024 || id.contains(QChar::Null))
        continue;
      auto &index = link.isEmpty() ? result.ids : result.executables;
      const auto key = id.toCaseFolded();
      if (!index.contains(key))
        index.insert(key, ++order);
    }
  };
  visit(visit, list, 0);
  return result;
}

int StartPins::rank(const App &app) const {
  if (ids.isEmpty() && executables.isEmpty())
    return 0;
  auto fromId = ids.value(QString::fromStdWString(app.launch).toCaseFolded());
  auto fromExe = executables.value(QString::fromStdWString(app.exe).toCaseFolded());
  return fromId && fromExe ? std::min(fromId, fromExe) : fromId + fromExe;
}

StartPins StartPins::read(std::stop_token stop) {
  // StartLayout is a Windows component, not a module from the user's PATH.
  // This worker never runs for assistance or for a noninteractive service.
  DWORD session{};
  wchar_t sys[MAX_PATH]{};
  const auto length = GetSystemDirectoryW(sys, MAX_PATH);
  if (stop.stop_requested() || !ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
      !session || !length || length >= MAX_PATH)
    return {};
  const QString dir = QString::fromWCharArray(sys) + "\\WindowsPowerShell\\v1.0";
  QTemporaryDir temp(QDir::tempPath() + "/Zephpane-Start-XXXXXX");
  if (!temp.isValid())
    return {};
  const auto path = temp.filePath("layout.json");
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert("ZP_START_EXPORT", QDir::toNativeSeparators(path));
  env.insert("PSModulePath", dir + "\\Modules");
  QProcess child;
  child.setProcessEnvironment(env);
  child.setWorkingDirectory(dir);
  child.setStandardInputFile(QProcess::nullDevice());
  child.setStandardOutputFile(QProcess::nullDevice());
  child.setStandardErrorFile(QProcess::nullDevice());
  child.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
    args->flags |= CREATE_NO_WINDOW;
  });
  child.start(dir + "\\powershell.exe", {"-NoLogo", "-NoProfile", "-NonInteractive",
              "-Command", "$ErrorActionPreference='Stop';"
              "Import-Module ($PSHOME+'\\Modules\\StartLayout\\StartLayout.psd1');"
              "StartLayout\\Export-StartLayout -Path $env:ZP_START_EXPORT"});
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  if (!child.waitForStarted(1000))
    return {};
  while (!child.waitForFinished(80)) {
    if (child.state() == QProcess::NotRunning)
      break;
    if (stop.stop_requested() || std::chrono::steady_clock::now() >= deadline) {
      child.kill();
      child.waitForFinished(600);
      return {};
    }
  }
  QFile output(path);
  if (stop.stop_requested() || child.exitStatus() != QProcess::NormalExit ||
      child.exitCode() != 0 || !output.open(QIODevice::ReadOnly) ||
      output.size() <= 0 || output.size() > maxBytes)
    return {};
  const auto data = output.read(maxBytes + 1);
  output.close();
  output.remove();
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  struct ComScope {
    ~ComScope() { winrt::uninit_apartment(); }
  } apartment;
  const auto common = known(FOLDERID_ProgramData), user = known(FOLDERID_RoamingAppData);
  return parse(data, [&](const QString &link) {
    return stop.stop_requested() ? QString{} : shortcut(link, common, user);
  });
}

StartMenu::~StartMenu() { stop.request_stop(); }

void StartMenu::poll() {
  if (!requested) {
    requested = true;
    try {
      pending = std::async(std::launch::async, StartPins::read, stop.get_token());
    } catch (const std::system_error &) {
      // Ranking is optional. Do not delay streaming to retry.
    }
  }
  if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    try {
      pins = pending.get();
    } catch (...) {
      pins = {};
    }
}
void StartMenu::cancel() {
  stop.request_stop();
  pins = {};
  recent.clear();
}
void StartMenu::foreground(const std::wstring &app) {
  if (app.empty() || (!recent.empty() && recent.front() == app))
    return;
  std::erase(recent, app);
  recent.push_front(app);
  if (recent.size() > 12)
    recent.pop_back();
}
int StartMenu::recency(const std::wstring &id) const {
  const auto it = std::find(recent.begin(), recent.end(), id);
  return it == recent.end() ? 0 : int(1 + std::distance(recent.begin(), it));
}
