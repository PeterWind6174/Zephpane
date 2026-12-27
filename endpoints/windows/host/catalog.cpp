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
static bool chooserProcess(std::wstring_view image) {
  return image == L"openwith.exe" || image == L"pickerhost.exe";
}
static bool shellPicker(std::wstring_view cls) {
  return cls == L"shell_dialog" || cls == L"openwith" || cls == L"openwithwndclass";
}
bool shellChrome(std::wstring_view cls, std::wstring_view image) {
  return cls == L"shell_traywnd" || cls == L"shell_secondarytraywnd" ||
         cls == L"workerw" || cls == L"progman" || cls == L"tooltips_class32" ||
         cls == L"ime" || cls == L"msctfime ui" || cls == L"cicerouiwndframe" ||
         cls.starts_with(L"imecandidate") || cls.starts_with(L"sysshadow") ||
         cls.find(L"toast") != cls.npos || cls == L"notifyiconoverflowwindow" ||
         cls == L"windows.ui.input.inputsite.windowclass" ||
         cls == L"xamlexplorerhostislandwindow" ||
         cls == L"toplevelwindowforoverflowxamlisland" ||
         cls == L"multitaskingviewframe" ||
         cls == L"shell_inputswitchtoplevelwindow" ||
         cls == L"shell_inputswitchdismissoverlaywindow" ||
         cls == L"tasklistthumbnailwnd" || cls == L"foregroundstaging" ||
         (image == L"explorer.exe" &&
          (cls == L"windows.ui.core.corewindow" ||
           cls == L"winuidesktopwin32windowclass" ||
           cls == L"windows.ui.composition.desktopwindowcontentbridge" ||
           cls == L"microsoft.ui.content.desktopchildsitebridge")) ||
         image == L"textinputhost.exe" || image == L"inputapp.exe" ||
         image == L"shellexperiencehost.exe" || image == L"shellexperiencehostbroker.exe" ||
         image == L"startmenuexperiencehost.exe" ||
         image == L"searchhost.exe" || image == L"searchapp.exe" ||
         image == L"searchui.exe" || image == L"widgets.exe" ||
         image == L"widgetservice.exe" || image == L"tabtip.exe" ||
         image == L"lockapp.exe" || image == L"screenclippinghost.exe" ||
         image == L"peopleexperiencehost.exe" || image == L"cortana.exe" ||
         (image == L"shellhost.exe" && !shellPicker(cls)) ||
         image == L"ctfmon.exe" || image == L"chxsmartscreen.exe";
}
bool systemSelector(std::wstring_view cls, std::wstring_view image,
                    LONG_PTR style, LONG_PTR extra, int width, int height,
                    bool enabled, bool foreground, bool hiddenOwner) {
  if (width < 120 || height < 80 || !enabled || (style & (WS_CHILD | WS_DISABLED)) ||
      (extra & WS_EX_TRANSPARENT) || shellChrome(cls, image))
    return false;
  // Some packaged selectors use a nonactivating host. Only accept it when
  // Windows itself has already put this specific picker in the foreground.
  const bool selector = chooserProcess(image) || shellPicker(cls);
  if ((extra & WS_EX_NOACTIVATE) && !(foreground && selector))
    return false;
  if (selector || cls == L"#32770")
    return true;
  // A XAML island alone also describes many regular application windows.
  // Require a transient surface, not just a framework or a blank title.
  const bool xaml = cls == L"windows.ui.core.corewindow" ||
                    cls == L"winuidesktopwin32windowclass" ||
                    cls == L"windows.ui.composition.desktopwindowcontentbridge" ||
                    cls == L"microsoft.ui.content.desktopchildsitebridge";
  return (xaml || (extra & WS_EX_DLGMODALFRAME)) &&
         (hiddenOwner || (extra & WS_EX_TOOLWINDOW) ||
          ((style & WS_POPUP) && !(extra & WS_EX_APPWINDOW))) &&
         (foreground || hiddenOwner || (extra & WS_EX_DLGMODALFRAME));
}
static std::wstring windowImage(DWORD pid) {
  winrt::handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
  wchar_t path[32768];
  DWORD n = DWORD(std::size(path));
  return process && QueryFullProcessImageNameW(process.get(), 0, path, &n)
             ? lower(std::wstring(path, n)) : std::wstring{};
}
struct Directory {
  std::map<std::wstring, App> &apps;
  const std::set<std::wstring> &rules;
  AppIcons *icons;
  std::vector<Source> rows;
  HWND foreground{};
  bool sawForeground{}, supplement{};
  std::set<HWND> editorModals;
};
static bool cloakedWindow(HWND h) {
  DWORD cloaked{};
  return SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
         cloaked;
}
static bool desktopOwner(HWND h) {
  return h && (h == GetShellWindow() || h == GetDesktopWindow() ||
               zeph::uia::hasClass(h, L"Progman") || zeph::uia::hasClass(h, L"WorkerW"));
}
static bool invisibleOwner(HWND h) {
  return h && (!IsWindowVisible(h) || desktopOwner(h) || cloakedWindow(h));
}
static BOOL CALLBACK includeWindow(HWND h, LPARAM data) {
  auto &d = *reinterpret_cast<Directory *>(data);
  const bool front = h == d.foreground;
  d.sawForeground |= front;
  if (!IsWindowVisible(h) || IsIconic(h) || h == GetShellWindow() ||
      h == GetDesktopWindow() || cloakedWindow(h))
    return TRUE;
  wchar_t cls[256]{};
  GetClassNameW(h, cls, 256);
  const auto name = lower(cls);
  if (h == GetConsoleWindow() || shellChrome(name, {}))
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
  const auto extra = GetWindowLongPtrW(h, GWL_EXSTYLE);
  const auto style = GetWindowLongPtrW(h, GWL_STYLE);
  const bool hiddenOwner = invisibleOwner(s.owner);
  wchar_t title[1024]{};
  GetWindowTextW(h, title, 1024);
  s.title = title;
  if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &s.rect,
                                   sizeof(s.rect))))
    GetWindowRect(h, &s.rect);
  if (IsRectEmpty(&s.rect))
    return TRUE;
  // A desktop HWND has no shareable application identity. Never query
  // its process as the owner of a picker, or grant this exception to
  // ordinary windows. Other owners keep their original exclusion rules.
  HWND root = GetAncestor(s.owner ? s.owner : h, GA_ROOTOWNER);
  const bool desktopOwned = desktopOwner(s.owner) || desktopOwner(root);
  if (desktopOwned)
    root = h;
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
  // Do not assign an out-of-process dialog to its invisible owner's
  // executable when classifying UI or applying process exclusions.
  const auto actual = pid == s.pid ? lower(exe) : windowImage(s.pid);
  auto basename = [](const std::wstring &value) {
    return std::wstring_view(value).substr(value.find_last_of(L"\\/") + 1);
  };
  auto image = basename(actual);
  if (actual.empty() || shellChrome(name, image) || excludedImage(actual, d.rules))
    return TRUE;
  // Never capture a transient popup/host owned by Windows shell chrome
  // (e.g. taskbar, Start menu, Search, quick settings or notification hosts).
  if (s.owner && !desktopOwned) {
    wchar_t ownerCls[256]{};
    GetClassNameW(s.owner, ownerCls, 256);
    DWORD ownerPid{};
    GetWindowThreadProcessId(s.owner, &ownerPid);
    const auto ownerPath = ownerPid == s.pid ? actual : windowImage(ownerPid);
    if (shellChrome(lower(ownerCls), basename(ownerPath)))
      return TRUE;
  }
  // ApplicationFrameHost can contain the selector. Only inspect the single
  // visible CoreWindow child. Keep the frame as capture and input target.
  std::wstring contentPath;
  if (name == L"applicationframewindow") {
    auto content = zeph::uia::framedContent(h);
    if (content.pid && content.pid != s.pid) {
      contentPath = windowImage(content.pid);
      if (excludedImage(contentPath, d.rules) || shellChrome(name, basename(contentPath)))
        return TRUE;
      if (chooserProcess(basename(contentPath)))
        image = basename(contentPath);
    } else if (!content.pid && !chooserProcess(image)) {
      // An empty ApplicationFrameWindow with no resolved UWP content (e.g.
      // Start/shell backdrop) renders as a black box in Fusion.
      return TRUE;
    }
  }
  const bool picker = !s.menu && systemSelector(name, image, style, extra,
      s.rect.right - s.rect.left, s.rect.bottom - s.rect.top,
      IsWindowEnabled(h), front, hiddenOwner);
  const bool modal = s.owner && !IsWindowEnabled(s.owner) && front;
  s.systemDialog = picker && (!s.owner || hiddenOwner || chooserProcess(image) ||
                              shellPicker(name) || modal);
  if ((d.supplement || desktopOwned || image == L"shellhost.exe") && !s.systemDialog)
    return TRUE;
  if (!s.systemDialog && !s.owner && ((extra & WS_EX_TOOLWINDOW) || s.title.empty()))
    return TRUE;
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
  if (s.title.empty() && s.systemDialog)
    s.title = image == L"openwith.exe" ? L"打开方式" :
              i->second.name.empty() ? L"Windows 选择器" : i->second.name;
  s.dpi = GetDpiForWindow(h);
  if (s.systemDialog && name == L"#32770") {
    if (modal && !hiddenOwner && !desktopOwned && !chooserProcess(image))
      d.editorModals.insert(h);
    POINT client{};
    if (ClientToScreen(h, &client))
      s.dialogCaptionPixels = nativeDialogTitle(name, style, s.dpi, client.y, s.rect);
  }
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
  d.foreground = GetForegroundWindow();
  EnumWindows(includeWindow, reinterpret_cast<LPARAM>(&d));
  // EnumWindows covers desktop apps only. A foreground CoreWindow may
  // have no ApplicationFrameWindow at all. Submit it once to all the same
  // checks and admit only an actual selector, never an arbitrary new app.
  if (!d.sawForeground && d.foreground && d.foreground == GetForegroundWindow() &&
      GetAncestor(d.foreground, GA_ROOT) == d.foreground) {
    d.supplement = true;
    includeWindow(d.foreground, reinterpret_cast<LPARAM>(&d));
  }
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
    if (!s.owner || allowed.contains(GetAncestor(s.owner, GA_ROOTOWNER)))
      return false;
    // A disabled or excluded visible owner is never an orphan exception.
    return !s.systemDialog || !IsWindow(s.owner) || !invisibleOwner(s.owner);
  });
  // Keep normal dialogs such as Word's Font in the editor's window group.
  // Only attach after *both* HWNDs survived the app and image filters.
  // Otherwise leave the standalone selector path untouched.
  for (auto &s : d.rows) {
    if (d.editorModals.contains(s.window) &&
        std::any_of(d.rows.begin(), d.rows.end(),
                    [&](const Source &owner) { return nativeAppModal(s, owner); })) {
      s.systemDialog = false;
      s.dialogCaptionPixels = 0;
    }
  }
  return d.rows;
}
// A non-activating popup must not be made foreground. It can receive a
// pointer only if it is still attached to the same foreground process.
bool ownsForegroundPopup(HWND window, HWND owner, DWORD pid) {
  DWORD windowPid{};
  if (!window || !owner || !pid ||
      !GetWindowThreadProcessId(window, &windowPid) || windowPid != pid ||
      !IsWindowVisible(window) || IsIconic(window) ||
      GetWindow(window, GW_OWNER) != owner ||
      GetForegroundWindow() != owner || !IsWindowEnabled(owner) ||
      !IsWindowEnabled(window) || !IsWindowVisible(owner) ||
      IsIconic(owner))
    return false;
  DWORD ownerPid{};
  return GetWindowThreadProcessId(owner, &ownerPid) && ownerPid == pid &&
         passivePopupStyle(GetWindowLongPtrW(window, GWL_STYLE),
                           GetWindowLongPtrW(window, GWL_EXSTYLE));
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

bool adminCandidate(const App &a) {
  if (a.launch.empty() || a.id.empty() || !a.legacyId.empty() ||
      !a.deniedImage.empty())
    return false;
  // A running window, a URL or a document shortcut is not a program.
  if (!a.exe.empty()) {
    const auto &p = a.exe;
    return p.size() > 7 && ((p[0] >= L'a' && p[0] <= L'z') ||
                            (p[0] >= L'A' && p[0] <= L'Z')) &&
           p[1] == L':' && p[2] == L'\\' && p.find_first_of(L":\"/", 2) == p.npos &&
           p.find(L"\\..\\") == p.npos && a.id.ends_with(L".exe") &&
           !a.id.ends_with(L"\\explorer.exe") && a.id == lower(p);
  }
  // Packaged apps (e.g. Terminal and Notepad) have a family!application ID.
  const auto split = a.launch.find(L'!');
  return split != a.launch.npos && split && split + 1 < a.launch.size() &&
         a.launch.find_first_of(L"\\/:\"") == a.launch.npos &&
         a.launch.find(L'!', split + 1) == a.launch.npos && a.id == lower(a.launch);
}

namespace {
AdminResult invokeAdmin(const std::wstring &exe, const std::wstring &appId) {
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
    return AdminResult::Failed;
  struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
  SHELLEXECUTEINFOW request{sizeof(request)};
  request.lpVerb = L"runas";
  request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  request.nShow = SW_SHOWNORMAL;
  std::unique_ptr<std::remove_pointer_t<PIDLIST_ABSOLUTE>, decltype(&CoTaskMemFree)>
      pidl(nullptr, CoTaskMemFree);
  if (exe.empty()) {
    com_ptr<IShellItem2> item;
    const auto name = L"shell:AppsFolder\\" + appId;
    PIDLIST_ABSOLUTE raw{};
    if (FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(item.put()))) ||
        itemString(item.get(), PKEY_AppUserModel_ID) != appId ||
        FAILED(SHGetIDListFromObject(item.get(), &raw)) || !raw)
      return AdminResult::Unsupported;
    pidl.reset(raw);
    request.fMask |= SEE_MASK_INVOKEIDLIST;
    request.lpIDList = pidl.get();
  } else {
    const auto root = exe.substr(0, 3);
    if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED)
      return AdminResult::Unsupported;
    const auto attr = GetFileAttributesW(exe.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
      return AdminResult::Failed;
    request.lpFile = exe.c_str();
  }
  if (!interactiveDesktop())
    return AdminResult::Failed;
  // No command line, service token, retry or fallback to ordinary Open.
  if (ShellExecuteExW(&request))
    return AdminResult::Submitted;
  switch (GetLastError()) {
  case ERROR_CANCELLED: return AdminResult::Cancelled;
  case ERROR_NO_ASSOCIATION:
  case ERROR_NOT_SUPPORTED: return AdminResult::Unsupported;
  default: return AdminResult::Failed;
  }
}
} // namespace

AdminRequest requestAdminLaunch(const App &a) {
  static std::atomic_flag pending;
  if (!adminCandidate(a) || pending.test_and_set())
    return {};
  try {
    auto outcome = std::make_shared<std::atomic<AdminResult>>(AdminResult::Waiting);
    // An outstanding UAC prompt must not block the capture loop, the local
    // workspace or session teardown. No HWND or session pointer is retained.
    std::thread([exe = a.exe, id = a.launch, outcome] {
      auto result = AdminResult::Failed;
      try { result = invokeAdmin(exe, id); } catch (...) {}
      outcome->store(result);
      pending.clear();
    }).detach();
    return outcome;
  } catch (...) {
    pending.clear();
    return {};
  }
}
