#include "catalog.h"
#include "uia/frame.h"
#include <algorithm>
#include <appmodel.h>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <dwmapi.h>
#include <filesystem>
#include <future>
#include <mutex>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stop_token>
#include <system_error>
#include <thread>
#include <type_traits>

#include <propkey.h>
#include <wincrypt.h>
#include <winrt/base.h>
#ifdef ZP_WINDOWS_QUICK
#include "../../ui/CatalogArtwork.h"
#endif
using winrt::com_ptr;
std::wstring lower(std::wstring s) {
  if (!s.empty())
    CharLowerBuffW(s.data(), DWORD(s.size()));
  return s;
}
#ifdef ZP_WINDOWS_QUICK
// Resolve artwork only on the existing Shell worker. Request the icon, never
// a document thumbnail, and don't enlarge a 16/32px resource on the sender.
static std::wstring shellArtwork(PCIDLIST_ABSOLUTE id) {
  com_ptr<IShellItemImageFactory> images;
  if (!id || FAILED(SHCreateItemFromIDList(id, IID_PPV_ARGS(images.put()))))
    return {};
  HBITMAP raw{};
  if (FAILED(images->GetImage({64, 64}, SIIGBF_ICONONLY, &raw)) || !raw)
    return {};
  std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)>
      owner(raw, DeleteObject);
  BITMAP bitmap{};
  if (!GetObjectW(raw, sizeof(bitmap), &bitmap) || bitmap.bmBitsPixel != 32 ||
      bitmap.bmWidth < 48 || bitmap.bmWidth > 64 || bitmap.bmHeight != bitmap.bmWidth)
    return {};
  const int size = bitmap.bmWidth;
  QImage pixels(size, size, QImage::Format_ARGB32_Premultiplied);
  if (pixels.isNull())
    return {};
  HDC dc = CreateCompatibleDC(nullptr);
  if (!dc)
    return {};
  BITMAPINFO info{};
  info.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
  const int lines = GetDIBits(dc, raw, 0, size, pixels.bits(), &info, DIB_RGB_COLORS);
  DeleteDC(dc);
  if (lines != size)
    return {};
  // Older Shell providers return no alpha. Keep their original HICON mask.
  auto *first = reinterpret_cast<const QRgb *>(pixels.constBits());
  if (std::none_of(first, first + size * size, [](QRgb p) { return qAlpha(p) != 0; }))
    return {};
  return zeph::artwork::highResolution(pixels).toStdWString();
}
#endif

static std::wstring iconData(HICON icon) {
  if (!icon)
    return {};
  BITMAPINFO bi{};
  bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 32, -32, 1, 32, BI_RGB};
  HDC dc = CreateCompatibleDC(nullptr);
  void *pixels = nullptr;
  HBITMAP bitmap =
      CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
  std::wstring result;
  if (bitmap && pixels) {
    auto old = SelectObject(dc, bitmap);
    ZeroMemory(pixels, 32 * 32 * 4);
    DrawIconEx(dc, 0, 0, icon, 32, 32, 0, nullptr, DI_NORMAL);
    DWORD n = 0;
    auto bytes = static_cast<BYTE *>(pixels);
    CryptBinaryToStringW(bytes, 4096, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                         nullptr, &n);
    result.resize(n);
    CryptBinaryToStringW(bytes, 4096, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                         result.data(), &n);
    result.resize(n);
    SelectObject(dc, old);
  }
  DeleteObject(bitmap);
  DeleteDC(dc);
  return result;
}
struct AppIcons::Queue {
  struct Request {
    App identity;
    std::unique_ptr<std::remove_pointer_t<PIDLIST_ABSOLUTE>,
                    decltype(&CoTaskMemFree)>
        pidl{nullptr, CoTaskMemFree};
  };
  std::mutex mutex;
  std::condition_variable_any wake;
  std::deque<Request> pending;
  std::vector<App> ready;
  bool finish{};
  // Declared last so cancellation and join precede destruction of the queue.
  std::jthread worker{[this](std::stop_token stop) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
      return;
    try {
      load(stop);
    } catch (...) {
      // The catalogue remains usable without optional artwork.
    }
    CoUninitialize();
  }};
  void load(std::stop_token stop) {
    while (!stop.stop_requested()) {
      Request job;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, stop, [&] { return finish || !pending.empty(); });
        if (stop.stop_requested() || pending.empty())
          break;
        job = std::move(pending.front());
        pending.pop_front();
      }
#ifdef ZP_WINDOWS_QUICK
      if (job.pidl) {
        job.identity.icon = shellArtwork(job.pidl.get());
        if (!job.identity.icon.empty()) {
          std::lock_guard lock(mutex);
          ready.push_back(std::move(job.identity));
          continue;
        }
      }
#endif
      SHFILEINFOW info{};
      auto resource = job.pidl ? reinterpret_cast<LPCWSTR>(job.pidl.get())
                               : job.identity.exe.c_str();
      if (SHGetFileInfoW(resource, 0, &info, sizeof(info),
                         SHGFI_ICON | (job.pidl ? SHGFI_PIDL : 0))) {
        std::unique_ptr<std::remove_pointer_t<HICON>, decltype(&DestroyIcon)>
            icon(info.hIcon, DestroyIcon);
        job.identity.icon = iconData(icon.get());
        std::lock_guard lock(mutex);
        ready.push_back(std::move(job.identity));
      }
    }
  }
};
AppIcons::AppIcons() : queue(std::make_unique<Queue>()) {}
AppIcons::~AppIcons() = default;
void AppIcons::request(const App &app, IShellItem *item) {
  Queue::Request job;
  job.identity = app;
  if (item) {
    PIDLIST_ABSOLUTE pidl{};
    if (FAILED(SHGetIDListFromObject(item, &pidl)) || !pidl)
      return;
    job.pidl.reset(pidl);
  } else if (app.exe.empty())
    return;
  {
    std::lock_guard lock(queue->mutex);
    if (queue->finish)
      return;
    // A new window needs its icon before the rest of the start menu.
    if (item)
      queue->pending.push_back(std::move(job));
    else
      queue->pending.push_front(std::move(job));
  }
  queue->wake.notify_one();
}
void AppIcons::collect(std::map<std::wstring, App> &apps) {
  std::vector<App> icons;
  {
    std::lock_guard lock(queue->mutex);
    icons.swap(queue->ready);
  }
  for (auto &result : icons) {
    auto i = apps.find(result.id);
    if (i != apps.end() && i->second.id == result.id &&
        i->second.exe == result.exe && i->second.launch == result.launch &&
        i->second.name == result.name)
      i->second.icon = std::move(result.icon);
  }
}
void AppIcons::finish() {
  {
    std::lock_guard lock(queue->mutex);
    queue->finish = true;
  }
  queue->wake.notify_one();
  if (queue->worker.joinable())
    queue->worker.join();
}
static std::wstring itemString(IShellItem2 *item, PROPERTYKEY key) {
  PWSTR value = nullptr;
  if (FAILED(item->GetString(key, &value)) || !value)
    return {};
  std::wstring s(value);
  CoTaskMemFree(value);
  return s;
}
static const std::wstring &explorerImage() {
  static const std::wstring path = []() -> std::wstring {
    wchar_t dir[MAX_PATH]{};
    auto n = GetWindowsDirectoryW(dir, MAX_PATH);
    if (!n || n >= MAX_PATH)
      return {};
    return lower(std::wstring(dir, n) + L"\\explorer.exe");
  }();
  return path;
}
// Shell shortcuts such as the Windows SDK folder can also point at
// explorer.exe. Only the File Explorer namespace owns CabinetWClass.
void matchExplorer(std::map<std::wstring, App> &apps, const std::wstring &exe) {
  if (exe.empty())
    return;
  for (auto &[id, app] : apps)
    if (lower(app.launch) == L"microsoft.windows.explorer") {
      app.legacyId = lower(exe);
      return;
    }
}
static bool scanApps(std::map<std::wstring, App> &out, AppIcons *icons,
                     std::stop_token stop) {
  com_ptr<IShellItem> folder;
  com_ptr<IEnumShellItems> items;
  if (stop.stop_requested() ||
      FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr,
                                  IID_PPV_ARGS(folder.put()))) ||
      stop.stop_requested() ||
      FAILED(folder->BindToHandler(nullptr, BHID_EnumItems,
                                   IID_PPV_ARGS(items.put()))))
    return false;
  com_ptr<IShellItem> item;
  HRESULT status = S_OK;
  while (!stop.stop_requested() &&
         (status = items->Next(1, item.put(), nullptr)) == S_OK) {
    auto i = item.as<IShellItem2>();
    auto launch = itemString(i.get(), PKEY_AppUserModel_ID);
    PWSTR display = nullptr;
    if (!launch.empty() &&
        SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display))) {
      auto exe = itemString(i.get(), PKEY_Link_TargetParsingPath);
      auto id = lower(exe.empty() ? launch : exe);
      auto &app = out[id];
      app = {id, display, exe, launch, {}};
      if (icons)
        icons->request(app, item.get());
      CoTaskMemFree(display);
    }
    item = nullptr;
  }
  if (stop.stop_requested() || status != S_FALSE)
    return false;
  matchExplorer(out, explorerImage());
  return true;
}
std::map<std::wstring, App> applications(AppIcons *icons) {
  std::map<std::wstring, App> out;
  scanApps(out, icons, {});
  return out;
}
struct SessionCatalog::Pending {
  // No session, HWND, policy or COM interface crosses threads. The async
  // result owns both the new identities and the associated icon queue.
  struct Result {
    std::map<std::wstring, App> apps;
    std::unique_ptr<AppIcons> icons;
  };
  std::stop_source stop;
  static Result read(std::stop_token token) {
    if (token.stop_requested())
      return {};
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    struct Apartment {
      ~Apartment() { winrt::uninit_apartment(); }
    } apartment;
    Result result;
    result.icons = std::make_unique<AppIcons>();
    if (!scanApps(result.apps, result.icons.get(), token))
      return {};
    return result;
  }
  std::future<Result> task =
      std::async(std::launch::async, read, stop.get_token());
  ~Pending() { stop.request_stop(); } // The future joins before the source dies.
};
SessionCatalog::SessionCatalog() = default;
SessionCatalog::~SessionCatalog() = default;
void SessionCatalog::cancelPending() {
  // A Shell extension may take time to return. Don't hold up the desktop
  // pause or wait for the scan before releasing the active captures.
  if (pending)
    pending->stop.request_stop();
}
bool SessionCatalog::prepare(bool needWindows, bool allowFusion) {
  if (!allowFusion) {
    cancelPending();
    if (!needWindows)
      return false;
  }
  if (loaded)
    return true;
  if (std::chrono::steady_clock::now() < retryAt)
    return false;
  if (pending && !needWindows &&
      pending->task.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return false;
  if (pending && pending->stop.stop_requested())
    pending.reset();
  if (!pending && !needWindows) {
    try {
      pending = std::make_unique<Pending>();
      return false;
    } catch (const std::system_error &) {
      // No worker available. Use the existing synchronous path below.
    }
  }
  if (pending) {
    auto job = std::move(pending);
    try {
      auto result = job->task.get();
      if (result.icons) {
        apps = std::move(result.apps);
        icons = std::move(result.icons);
        loaded = true;
        return true;
      }
    } catch (...) {
      // Shell preparation failed. Never mix partially resolved entries
      // with live window IDs. Retry on the session thread as before.
    }
  }
  // The synchronous fallback must also publish the list atomically. An
  // incomplete enumeration might omit an alias used by a local exclusion.
  Pending::Result result;
  if (allowFusion)
    result.icons = std::make_unique<AppIcons>();
  try {
    if (scanApps(result.apps, result.icons.get(), {})) {
      apps = std::move(result.apps);
      icons = std::move(result.icons);
      loaded = true;
      return true;
    }
  } catch (const winrt::hresult_error &) {
    // A disappearing Shell item can invalidate this pass.
  }
  retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  return false;
}
static bool excludedImage(const std::wstring &image,
                          const std::set<std::wstring> &rules) {
  return !image.empty() &&
         (rules.contains(image) ||
          rules.contains(std::filesystem::path(image).filename().wstring()));
}
void checkWindowImage(App &app, const std::wstring &image,
                      const std::set<std::wstring> &rules) {
  if (rules.empty())
    return;
  auto path = lower(image);
  if (excludedImage(path, rules))
    app.deniedImage = std::move(path);
}
bool blocked(const App &app, const std::set<std::wstring> &rules) {
  if (rules.empty())
    return false;
  return app.listedIn(rules) || rules.contains(lower(app.id)) ||
         rules.contains(lower(app.launch)) ||
         excludedImage(app.legacyId, rules) ||
         excludedImage(lower(app.exe), rules) ||
         excludedImage(app.deniedImage, rules);
}
std::vector<Source> displays() {
  std::vector<Source> out;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR m, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(m, &info)) {
          Source s;
          s.monitor = m;
          // DEVICE_SCALE_FACTOR is quantized (150% can be reported as
          // 140%). Ask a per-monitor-aware window on this screen instead.
          const auto r = info.rcMonitor;
          if (HWND probe = CreateWindowExW(
                  WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                  r.left + 1, r.top + 1, 1, 1, nullptr, nullptr,
                  GetModuleHandleW(nullptr), nullptr)) {
            if (auto dpi = GetDpiForWindow(probe))
              s.dpi = dpi;
            DestroyWindow(probe);
          }
          s.rect = info.rcMonitor;
          s.display = info.szDevice;
          s.title = info.szDevice;
          s.primary = info.dwFlags & MONITORINFOF_PRIMARY;
          reinterpret_cast<std::vector<Source> *>(data)->push_back(s);
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&out));
  std::stable_sort(
      out.begin(), out.end(),
      [](const Source &a, const Source &b) { return a.primary > b.primary; });
  return out;
}
struct Directory {
  std::map<std::wstring, App> &apps;
  const std::set<std::wstring> &rules;
  AppIcons *icons;
  std::vector<Source> rows;
};
static BOOL CALLBACK includeWindow(HWND h, LPARAM data) {
  auto &d = *reinterpret_cast<Directory *>(data);
  if (!IsWindowVisible(h) || IsIconic(h) || h == GetShellWindow() ||
      h == GetDesktopWindow())
    return TRUE;
  DWORD cloaked = 0;
  if (SUCCEEDED(
          DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
      cloaked)
    return TRUE;
  wchar_t cls[256]{};
  GetClassNameW(h, cls, 256);
  if (wcscmp(cls, L"Shell_TrayWnd") == 0 ||
      wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
      wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Progman") == 0 ||
      h == GetConsoleWindow())
    return TRUE;
  Source s;
  s.window = h;
  s.owner = GetWindow(h, GW_OWNER);
  DWORD thread = GetWindowThreadProcessId(h, &s.pid);
  s.menu = wcscmp(cls, L"#32768") == 0;
  if (s.menu && !s.owner) {
    GUITHREADINFO info{sizeof(info)};
    if (!GetGUIThreadInfo(thread, &info) || !info.hwndMenuOwner)
      return TRUE;
    s.owner = GetAncestor(info.hwndMenuOwner, GA_ROOT);
  }
  if (s.pid == GetCurrentProcessId())
    return TRUE;
  if (!s.owner && ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) ||
                   GetWindowTextLengthW(h) == 0))
    return TRUE;
  // Owned windows inherit their root owner's identity, including out-of-process
  // dialogs.
  HWND root = GetAncestor(s.owner ? s.owner : h, GA_ROOTOWNER);
  DWORD pid = 0;
  GetWindowThreadProcessId(root, &pid);
  if (pid == GetCurrentProcessId())
    return TRUE;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process)
    return TRUE;
  wchar_t path[32768]{}, appId[2048]{};
  DWORD n = 32768;
  UINT32 a = 2048;
  if (!QueryFullProcessImageNameW(process, 0, path, &n)) {
    CloseHandle(process);
    return TRUE;
  }
  bool packaged =
      GetApplicationUserModelId(process, &a, appId) == ERROR_SUCCESS;
  CloseHandle(process);
  std::wstring exe = path;
  s.app = lower(packaged ? appId : path);
  com_ptr<IPropertyStore> properties;
  if (SUCCEEDED(
          SHGetPropertyStoreForWindow(root, IID_PPV_ARGS(properties.put())))) {
    PROPVARIANT pv{};
    if (SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID, &pv)) &&
        pv.vt == VT_LPWSTR && pv.pwszVal && *pv.pwszVal) {
      s.app = lower(pv.pwszVal);
      packaged = true;
    }
    PropVariantClear(&pv);
  }
  if (!packaged && !s.app.empty() && s.app == explorerImage()) {
    wchar_t rootClass[256]{};
    if (GetClassNameW(root, rootClass, 256) &&
        wcscmp(rootClass, L"CabinetWClass") == 0) {
      for (const auto &[id, app] : d.apps)
        if (app.legacyId == s.app) {
          s.app = id;
          break;
        }
    }
  }
  auto i = d.apps.find(s.app);
  if (i == d.apps.end() && packaged) {
    i = std::find_if(d.apps.begin(), d.apps.end(), [&](const auto &e) {
      return lower(e.second.launch) == s.app;
    });
    if (i != d.apps.end())
      s.app = i->first;
  }
  if (i == d.apps.end()) {
    auto file = std::filesystem::path(exe);
    App app{s.app, file.stem().wstring(), exe, {}, {}};
    i = d.apps.emplace(s.app, std::move(app)).first;
    if (d.icons)
      d.icons->request(i->second);
  }
  // The shell often resolves Terminal and Notepad to a package without
  // an executable. Enforce filename rules against the real process too.
  checkWindowImage(i->second, exe, d.rules);
  if (!d.rules.empty() &&
      zeph::uia::hasClass(root, L"ApplicationFrameWindow")) {
    auto content = zeph::uia::framedContent(root);
    if (content.pid && content.pid != pid) {
      winrt::handle child(
          OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, content.pid));
      n = DWORD(std::size(path));
      if (!child || !QueryFullProcessImageNameW(child.get(), 0, path, &n))
        return TRUE;
      checkWindowImage(i->second, std::wstring(path, n), d.rules);
    }
  }
  if (blocked(i->second, d.rules))
    return TRUE;
  wchar_t title[1024]{};
  GetWindowTextW(h, title, 1024);
  s.title = title;
  if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &s.rect,
                                   sizeof(s.rect))))
    GetWindowRect(h, &s.rect);
  if (IsRectEmpty(&s.rect))
    return TRUE;
  s.dpi = GetDpiForWindow(h);
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
  s.display = mi.szDevice;
  d.rows.push_back(std::move(s));
  return TRUE;
}
std::vector<Source> windows(std::map<std::wstring, App> &apps,
                            const std::set<std::wstring> &rules,
                            AppIcons *icons) {
  Directory d{apps, rules, icons, {}};
  EnumWindows(includeWindow, reinterpret_cast<LPARAM>(&d));
  // A later window may have identified an excluded image for a shell ID
  // that was also attached to an earlier window in this enumeration.
  if (!rules.empty())
    std::erase_if(d.rows, [&](const Source &s) {
      return excludedImage(apps.at(s.app).deniedImage, rules);
    });
  // Drop orphaned transient windows when their owner cannot be verified.
  std::set<HWND> allowed;
  for (auto &s : d.rows)
    allowed.insert(s.window);
  std::erase_if(d.rows, [&](const Source &s) {
    return s.owner && !allowed.contains(GetAncestor(s.owner, GA_ROOTOWNER));
  });
  return d.rows;
}
// A non-activating popup must not be made foreground. It can receive a
// pointer only if it is still attached to the same foreground process.
bool ownsForegroundPopup(const Source &s) {
  if (!s.window || !s.owner || !s.pid ||
      GetWindow(s.window, GW_OWNER) != s.owner ||
      GetForegroundWindow() != s.owner || !IsWindowEnabled(s.owner) ||
      !IsWindowEnabled(s.window) || !IsWindowVisible(s.owner) ||
      IsIconic(s.owner))
    return false;
  DWORD ownerPid{};
  return GetWindowThreadProcessId(s.owner, &ownerPid) && ownerPid == s.pid &&
         passivePopupStyle(GetWindowLongPtrW(s.window, GWL_STYLE),
                           GetWindowLongPtrW(s.window, GWL_EXSTYLE));
}
// A toolbar, menu or modeless inspector must not take the editor's keyboard.
// Check the direct owner, not a cached "last active" popup from another app.
bool activeOwnedDialog(const Source &s) {
  DWORD pid{};
  return !s.menu && s.window && s.owner && s.pid &&
         GetForegroundWindow() == s.window &&
         GetWindow(s.window, GW_OWNER) == s.owner &&
         GetWindowThreadProcessId(s.window, &pid) && pid == s.pid &&
         IsWindowVisible(s.owner) && !IsIconic(s.owner) &&
         !IsWindowEnabled(s.owner) && IsWindowVisible(s.window) &&
         !IsIconic(s.window) && IsWindowEnabled(s.window) &&
         !(GetWindowLongPtrW(s.window, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
}
// The caller also checks a recent click in the actual NetUI control and
// binds this window to that click. A matching style alone is insufficient.
bool activeRibbonPopup(const Source &s) {
  if (s.menu || !s.window || !s.owner || !s.pid ||
      GetForegroundWindow() != s.window ||
      GetWindow(s.window, GW_OWNER) != s.owner || !IsWindowEnabled(s.owner) ||
      !IsWindowEnabled(s.window) || !IsWindowVisible(s.owner) ||
      IsIconic(s.owner) || !IsWindowVisible(s.window) || IsIconic(s.window))
    return false;
  DWORD child{}, owner{};
  auto thread = GetWindowThreadProcessId(s.window, &child);
  return thread && child == s.pid &&
         thread == GetWindowThreadProcessId(s.owner, &owner) &&
         owner == s.pid &&
         ribbonPopupStyle(GetWindowLongPtrW(s.window, GWL_STYLE),
                          GetWindowLongPtrW(s.window, GWL_EXSTYLE));
}
bool interactiveDesktop() {
  auto h =
      OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
  if (!h)
    return false;
  wchar_t name[128]{};
  DWORD used = 0;
  bool ok = GetUserObjectInformationW(h, UOI_NAME, name, sizeof(name), &used) &&
            _wcsicmp(name, L"Default") == 0;
  CloseDesktop(h);
  return ok;
}
bool launchApp(const App &a) {
  if (a.launch.empty())
    return false;
  auto target = L"shell:AppsFolder\\" + a.launch;
  return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open",
                                                 target.c_str(), nullptr,
                                                 nullptr, SW_SHOWNORMAL)) > 32;
}
