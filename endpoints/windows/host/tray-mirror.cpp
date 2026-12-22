#include "tray-mirror.h"
#include "catalog.h"
#include <windows.h>
#include <ole2.h>
#include <UIAutomation.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QImage>
#include <QString>
#include <algorithm>
#include <thread>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Program {
  HWND window{};
  DWORD pid{};
  QString name;
  std::wstring file;
  bool hidden{};
};
using Programs = std::vector<Program>;
BOOL CALLBACK collect(HWND w, LPARAM data) {
  auto &out = *reinterpret_cast<Programs *>(data);
  if (out.size() >= 128)
    return FALSE;
  auto style = GetWindowLongPtrW(w, GWL_STYLE);
  auto ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
  DWORD pid{};
  RECT r{};
  if (!GetWindowThreadProcessId(w, &pid) || pid == GetCurrentProcessId() ||
      (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || GetWindow(w, GW_OWNER) ||
      !(style & WS_SYSMENU) || GetWindowTextLengthW(w) == 0 ||
      !GetWindowRect(w, &r) || r.right - r.left < 140 || r.bottom - r.top < 75)
    return TRUE;
  HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!p)
    return TRUE;
  wchar_t path[2048]{};
  DWORD length = DWORD(std::size(path));
  const bool valid = QueryFullProcessImageNameW(p, 0, path, &length);
  CloseHandle(p);
  if (!valid || path[1] != L':' || GetDriveTypeW(std::wstring(path, 3).c_str()) != DRIVE_FIXED)
    return TRUE;
  const auto file = lower(path);
  const auto name = QFileInfo(QString::fromWCharArray(path)).completeBaseName();
  if (name.size() < 2 || file.find(L"\\windows\\") != std::wstring::npos ||
      name.contains("zephpane", Qt::CaseInsensitive) || name.contains("crash", Qt::CaseInsensitive))
    return TRUE;
  const bool hidden = !IsWindowVisible(w) && !(style & WS_CHILD) &&
                      ((style & WS_CAPTION) == WS_CAPTION || (ex & WS_EX_APPWINDOW));
  out.push_back({w, pid, name, file, hidden});
  return TRUE;
}
std::wstring stableKey(const QString &key) {
  return QString::fromLatin1(QCryptographicHash::hash(
      key.toCaseFolded().toUtf8(), QCryptographicHash::Sha256).toHex().left(32)).toStdWString();
}
std::wstring encode(QImage image) {
  if (image.isNull())
    return {};
  auto pixels = image.scaled(32, 32, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                    .convertToFormat(QImage::Format_ARGB32_Premultiplied);
  if (pixels.sizeInBytes() != 4096)
    return {};
  return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(pixels.constBits()),
                                       4096).toBase64()).toStdWString();
}
std::wstring programIcon(const Program &app) {
  SHFILEINFOW info{};
  if (!SHGetFileInfoW(app.file.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) ||
      !info.hIcon)
    return {};
  auto image = QImage::fromHICON(info.hIcon);
  DestroyIcon(info.hIcon);
  return encode(image);
}
// Read just the visible shell button's icon when UIA cannot identify an exe.
// Never sample an obscuring window, hidden overflow flyout or the desktop.
std::wstring shellIcon(HWND root, IUIAutomationElement *element) {
  RECT area{}, outer{};
  if (!IsWindowVisible(root) || !GetWindowRect(root, &outer) ||
      FAILED(element->get_CurrentBoundingRectangle(&area)) || !PtInRect(&outer, {area.left, area.top}) ||
      area.right > outer.right || area.bottom > outer.bottom)
    return {};
  int size = std::min<int>({area.right - area.left, area.bottom - area.top,
                            MulDiv(18, int(GetDpiForWindow(root)), 96)});
  if (size < 12 || size > 72)
    return {};
  const int x = (area.right + area.left - size) / 2;
  const int y = (area.bottom + area.top - size) / 2;
  if (GetAncestor(WindowFromPoint({x + size / 2, y + size / 2}), GA_ROOT) != root)
    return {};
  HDC source = GetWindowDC(root);
  if (!source)
    return {};
  HDC dc = CreateCompatibleDC(source);
  HBITMAP bitmap = CreateCompatibleBitmap(source, size, size);
  HGDIOBJ prior = SelectObject(dc, bitmap);
  bool ok = prior && BitBlt(dc, 0, 0, size, size, source, x - outer.left, y - outer.top, SRCCOPY);
  if (prior)
    SelectObject(dc, prior);
  QImage icon = ok ? QImage::fromHBITMAP(bitmap).convertToFormat(QImage::Format_RGB32) : QImage{};
  DeleteObject(bitmap);
  DeleteDC(dc);
  ReleaseDC(root, source);
  return encode(icon);
}
QString text(IUIAutomationElement *item, PROPERTYID property) {
  VARIANT v{};
  QString value;
  if (SUCCEEDED(item->GetCachedPropertyValue(property, &v)) && v.vt == VT_BSTR && v.bstrVal)
    value = QString::fromWCharArray(v.bstrVal).simplified().left(128);
  VariantClear(&v);
  return value;
}
bool invoke(IUIAutomationElement *item) {
  ComPtr<IUIAutomationInvokePattern> action;
  if (SUCCEEDED(item->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&action))) && action)
    return SUCCEEDED(action->Invoke());
  ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
  return SUCCEEDED(item->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId, IID_PPV_ARGS(&legacy))) &&
         legacy && SUCCEEDED(legacy->DoDefaultAction());
}
bool reveal(const Program &app) {
  DWORD pid{};
  if (!GetWindowThreadProcessId(app.window, &pid) || app.pid != pid)
    return false;
  if (IsIconic(app.window) || !IsWindowVisible(app.window))
    if (!ShowWindowAsync(app.window, SW_RESTORE))
      return false;
  SetForegroundWindow(app.window);
  return true;
}
TrayMirror::Snapshot scan(std::wstring requested, const std::set<std::wstring> &excluded,
                          const std::shared_ptr<std::atomic_bool> &live,
                          Clock::time_point expiry) {
  TrayMirror::Snapshot out;
  out.requested = std::move(requested);
  Programs programs;
  EnumWindows(collect, reinterpret_cast<LPARAM>(&programs));
  auto accepts = [&](const std::wstring &id) {
    return !out.opened && !out.requested.empty() && id == out.requested &&
           live->load() && Clock::now() <= expiry && interactiveDesktop();
  };
  auto hiddenByPolicy = [&](const Program &app) {
    const auto name = app.file.find_last_of(L"\\");
    return excluded.contains(app.file) ||
           (name != std::wstring::npos && excluded.contains(app.file.substr(name + 1)));
  };
  std::set<std::wstring> mapped;
  ComPtr<IUIAutomation> api;
  ComPtr<IUIAutomationCacheRequest> cache;
  ComPtr<IUIAutomationCondition> any;
  if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&api))) && api &&
      SUCCEEDED(api->CreateCacheRequest(&cache)) && SUCCEEDED(api->CreateTrueCondition(&any))) {
    ComPtr<IUIAutomation2> limits;
    if (SUCCEEDED(api.As(&limits))) {
      limits->put_ConnectionTimeout(750);
      limits->put_TransactionTimeout(700);
    }
    for (auto key : {UIA_NamePropertyId, UIA_AutomationIdPropertyId, UIA_ClassNamePropertyId,
                     UIA_HelpTextPropertyId, UIA_ControlTypePropertyId})
      cache->AddProperty(key);
    DWORD shellPid{};
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    for (auto cls : {L"Shell_TrayWnd", L"TopLevelWindowForOverflowXamlIsland", L"NotifyIconOverflowWindow"}) {
      HWND root = FindWindowW(cls, nullptr);
      DWORD pid{};
      if (!root || !GetWindowThreadProcessId(root, &pid) || !shellPid || pid != shellPid)
        continue;
      auto area = FindWindowExW(root, nullptr, L"TrayNotifyWnd", nullptr);
      ComPtr<IUIAutomationElement> base;
      ComPtr<IUIAutomationElementArray> entries;
      int count{};
      if (FAILED(api->ElementFromHandle(area ? area : root, &base)) || !base ||
          FAILED(base->FindAllBuildCache(TreeScope_Descendants, any.Get(), cache.Get(), &entries)) ||
          !entries || FAILED(entries->get_Length(&count)))
        continue;
      for (int i = 0; i < std::min(count, 320) && out.items.size() < 36; ++i) {
        ComPtr<IUIAutomationElement> item;
        if (FAILED(entries->GetElement(i, &item)) || !item)
          continue;
        const auto type = text(item.Get(), UIA_ClassNamePropertyId).toLower();
        const auto aid = text(item.Get(), UIA_AutomationIdPropertyId);
        CONTROLTYPEID control{};
        item->get_CachedControlType(&control);
        const bool trayButton = type.contains("normaliconview") || type.contains("notifyicon") ||
              aid.contains("SystemTrayIcon", Qt::CaseInsensitive) ||
              (control == UIA_ButtonControlTypeId &&
               (area || wcscmp(cls, L"Shell_TrayWnd") != 0 || type == "systemtray.iconview"));
        if (!trayButton || type.contains("chevron") || aid.contains("Chevron") ||
            type.contains("controlcenter") || type.contains("clock") ||
            type.contains("notificationcenter") || type.contains("inputindicator") ||
            aid.contains("ShowDesktop") || aid.contains("ControlCenterButton"))
          continue;
        auto label = text(item.Get(), UIA_NamePropertyId);
        if (label.isEmpty())
          label = text(item.Get(), UIA_HelpTextPropertyId);
        if (label.isEmpty() || label.contains("Zephpane", Qt::CaseInsensitive))
          continue;
        auto app = std::find_if(programs.begin(), programs.end(), [&](const Program &p) {
          return label.startsWith(p.name, Qt::CaseInsensitive);
        });
        if (!excluded.empty() && (app == programs.end() || hiddenByPolicy(*app)))
          continue;
        auto identity = app != programs.end() ? QString::fromStdWString(app->file)
            : (aid.size() > 4 && !aid.startsWith("SystemTray") ? aid : label.section(' ', 0, 0));
        auto id = stableKey(identity);
        if (out.items.contains(id))
          id = stableKey(identity + "/" + label);
        if (app != programs.end())
          mapped.insert(app->file);
        auto icon = shellIcon(root, item.Get());
        if (icon.empty() && app != programs.end())
          icon = programIcon(*app);
        out.items[id] = {label.toStdWString(), std::move(icon), false};
        if (accepts(id))
          out.opened = invoke(item.Get()) || (app != programs.end() && reveal(*app));
      }
    }
  }
  // Closed overflow panels can have no accessible tree. Offer only existing
  // top-level application windows as a separate group; never start an exe.
  for (const auto &app : programs) {
    if (!app.hidden || mapped.contains(app.file) || hiddenByPolicy(app) ||
        out.items.size() >= 48)
      continue;
    auto id = stableKey(QString::fromStdWString(app.file));
    if (!out.items.emplace(id, TrayMirror::Icon{app.name.toStdWString(), programIcon(app), true}).second)
      continue;
    if (accepts(id))
      out.opened = reveal(app);
  }
  return out;
}
} // namespace

void TrayMirror::reset() {
  if (active)
    *active = false;
  active.reset();
  job = {};
  next.clear();
  due = {};
  published.clear();
}
bool TrayMirror::open(const std::wstring &key) {
  if (!published.contains(key) || !next.empty())
    return false;
  next = key;
  expiry = Clock::now() + 2s;
  refresh();
  return true;
}
bool TrayMirror::poll(bool canAct, const std::set<std::wstring> &excluded, Snapshot &snapshot) {
  if (!canAct) {
    next.clear();
    if (active)
      *active = false;
  }
  if (job.valid()) {
    if (job.wait_for(0s) != std::future_status::ready)
      return false;
    try {
      snapshot = job.get();
      return true;
    } catch (...) {
      return false;
    }
  }
  if (Clock::now() < due)
    return false;
  due = Clock::now() + 4s;
  try {
    active = std::make_shared<std::atomic_bool>(canAct);
    std::packaged_task<Snapshot()> work(
        [requested = std::move(next), excluded, live = active, deadline = expiry] {
          if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            return Snapshot{};
          struct Cleanup { ~Cleanup() { CoUninitialize(); } } cleanup;
          return scan(requested, excluded, live, deadline);
        });
    next.clear();
    auto result = work.get_future();
    std::thread(std::move(work)).detach();
    job = std::move(result);
  } catch (...) {
    next.clear();
  }
  return false;
}
