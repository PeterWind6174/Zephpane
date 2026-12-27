#include "file-drop.h"
#include <ole2.h>
#include <UIAutomation.h>
#include <exdisp.h>
#include <shlobj.h>
#include <shlguid.h>
#include <wrl/client.h>
#include "catalog.h"
#include "documents.h"
#include "mouse-input.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <thread>

namespace windowdrop {
namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

template<typename T, typename F>
std::future<T> onShellThread(F work) {
  std::packaged_task<T()> task([work = std::move(work)]() mutable -> T {
    if (FAILED(OleInitialize(nullptr)))
      return {};
    struct Leave { ~Leave() { OleUninitialize(); } } leave;
    return work();
  });
  auto result = task.get_future();
  std::thread(std::move(task)).detach();
  return result;
}
bool sameWindow(HWND window, DWORD expected) {
  DWORD pid{};
  return window && GetWindowThreadProcessId(window, &pid) && pid == expected &&
         IsWindowVisible(window) && IsWindowEnabled(window) && !IsIconic(window) &&
         interactiveDesktop();
}
bool folder(const fs::path &path) {
  if (!path.is_absolute() || path.root_name().native().size() != 2 ||
      GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
    return false;
  auto attrs = GetFileAttributesW(path.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
         !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}
// Locate the direct ShellTabWindowClass container inside a CabinetWClass frame.
HWND shellTabAncestor(HWND root, HWND child) {
  for (HWND cur = child; cur && cur != root; cur = GetParent(cur)) {
    wchar_t cls[64]{};
    if (GetClassNameW(cur, cls, int(std::size(cls))) &&
        !_wcsicmp(cls, L"ShellTabWindowClass") && GetParent(cur) == root)
      return cur;
  }
  return nullptr;
}
// Windows 11 keeps multiple ShellTabWindowClass children under one
// CabinetWClass frame and raises the active tab to the top of the child
// Z-order. Find the foremost visible tab with a non-empty rect.
HWND foremostShellTab(HWND root) {
  for (HWND tab = FindWindowExW(root, nullptr, L"ShellTabWindowClass", nullptr);
       tab; tab = FindWindowExW(root, tab, L"ShellTabWindowClass", nullptr)) {
    RECT r{};
    if (IsWindowVisible(tab) && GetWindowRect(tab, &r) &&
        r.right > r.left && r.bottom > r.top)
      return tab;
  }
  return nullptr;
}
// Explorer on Windows 11 can publish several IWebBrowser2 objects with the
// same HWND, and inactive tabs may still report IsWindowVisible(pane) == TRUE.
// Match by hit-tested pane/tab ancestor plus Z-order foremost ShellTabWindowClass.
fs::path activeFolder(HWND window, HWND &content, ComPtr<IFolderView2> *selected = nullptr,
                      std::optional<POINT> at = std::nullopt) {
  ComPtr<IShellWindows> windows;
  long count{};
  if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL,
                               IID_PPV_ARGS(&windows))) || !windows ||
      FAILED(windows->get_Count(&count)))
    return {};
  struct Entry {
    HWND pane{};
    HWND tab{};
    ComPtr<IFolderView2> view;
  };
  std::vector<Entry> entries;
  for (long i = 0; i < count && i < 128; ++i) {
    VARIANT index{};
    index.vt = VT_I4;
    index.lVal = i;
    ComPtr<IDispatch> dispatch;
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> shell;
    ComPtr<IShellView> view;
    ComPtr<IFolderView2> current;
    HWND pane{};
    if (FAILED(windows->Item(index, &dispatch)) || !dispatch ||
        // The browser HWND can belong to a tab rather than the frame. Only
        // the visible shell pane's real root identifies the requested view.
        FAILED(dispatch.As(&services)) ||
        FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell))) || !shell ||
        FAILED(shell->QueryActiveShellView(&view)) || !view ||
        FAILED(view->GetWindow(&pane)) || !pane || !IsWindowVisible(pane) ||
        GetAncestor(pane, GA_ROOT) != window || FAILED(view.As(&current)) || !current)
      continue;
    // Keep non-filesystem tabs in the hit test. Filtering them first could
    // turn a background folder into the sole remaining candidate.
    entries.push_back({pane, shellTabAncestor(window, pane), current});
  }
  if (entries.empty())
    return {};
  HWND hit{};
  HWND hitTab{};
  bool hasPoint = false;
  if (at && MonitorFromPoint(*at, MONITOR_DEFAULTTONULL)) {
    hit = WindowFromPoint(*at);
    if (hit && GetAncestor(hit, GA_ROOT) == window) {
      hasPoint = true;
      hitTab = shellTabAncestor(window, hit);
    }
  }
  std::vector<TabCandidate> candidates;
  candidates.reserve(entries.size());
  for (const auto &e : entries) {
    const bool matchesPane = hasPoint && (hit == e.pane || IsChild(e.pane, hit));
    const bool matchesTab = hasPoint && hitTab && e.tab == hitTab;
    candidates.push_back({e.pane, e.tab, matchesPane, matchesTab});
  }
  const int chosen = pickActiveTab(candidates, foremostShellTab(window), hasPoint, hitTab);
  if (chosen < 0)
    return {};
  ComPtr<IPersistFolder2> location;
  PIDLIST_ABSOLUTE pidl{};
  if (FAILED(entries[chosen].view->GetFolder(IID_PPV_ARGS(&location))) || !location ||
      FAILED(location->GetCurFolder(&pidl)) || !pidl)
    return {};
  wchar_t buffer[32768]{};
  const auto found = SHGetPathFromIDListEx(pidl, buffer, DWORD(std::size(buffer)), GPFIDL_DEFAULT);
  CoTaskMemFree(pidl);
  if (!found || !folder(buffer))
    return {};
  content = entries[chosen].pane;
  if (selected)
    *selected = entries[chosen].view;
  return buffer;
}
RowHit itemAt(HWND view, POINT point) {
  RECT rect{};
  if (!GetWindowRect(view, &rect) || !PtInRect(&rect, point) ||
      GetAncestor(WindowFromPoint(point), GA_ROOT) != GetAncestor(view, GA_ROOT))
    return {};
  ComPtr<IUIAutomation> automation;
  ComPtr<IUIAutomationElement> item;
  ComPtr<IUIAutomationTreeWalker> walker;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&automation))) || !automation ||
      FAILED(automation->ElementFromPoint(point, &item)) || !item ||
      FAILED(automation->get_ControlViewWalker(&walker)) || !walker)
    return {};
  for (int i = 0; i < 16 && item; ++i) {
    CONTROLTYPEID type{};
    if (FAILED(item->get_CurrentControlType(&type)))
      return {};
    if (type == UIA_ListItemControlTypeId || type == UIA_DataItemControlTypeId) {
      // Positive row evidence must never become an empty-space drop if
      // Explorer is still populating that row. Check the source as well.
      RowHit hit{point};
      RECT bounds{};
      BSTR value{};
      if (FAILED(item->get_CurrentBoundingRectangle(&bounds)) || !PtInRect(&bounds, point) ||
          FAILED(item->get_CurrentName(&value)) || !value)
        hit.unresolved();
      else
        hit.consider(bounds, std::wstring(value, SysStringLen(value)));
      SysFreeString(value);
      return hit;
    }
    if (type == UIA_ListControlTypeId || type == UIA_DataGridControlTypeId) {
      RowHit hit{point};
      RECT bounds{};
      hit.listBackground = SUCCEEDED(item->get_CurrentBoundingRectangle(&bounds)) &&
                           PtInRect(&bounds, point);
      return hit;
    }
    if (type == UIA_WindowControlTypeId)
      break;
    ComPtr<IUIAutomationElement> next;
    if (FAILED(walker->GetParentElement(item.Get(), &next)))
      break;
    item = std::move(next);
  }
  return {};
}
// Hit testing can see the OLE thumbnail or a XAML child above the list.
// Query a bounded set in this pane only. Fetch bounds and names together
// instead of crossing processes for every item on the capture thread.
RowHit rowUnderPoint(HWND pane, POINT point) {
  RECT bounds{};
  if (!GetWindowRect(pane, &bounds) || !PtInRect(&bounds, point))
    return {};
  ComPtr<IUIAutomation> automation;
  ComPtr<IUIAutomationElement> root;
  ComPtr<IUIAutomationCondition> filter;
  ComPtr<IUIAutomationCacheRequest> cache;
  ComPtr<IUIAutomationElementArray> rows;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&automation))) || !automation ||
      FAILED(automation->ElementFromHandle(pane, &root)) || !root)
    return {};
  VARIANT value{};
  {
    ComPtr<IUIAutomationCondition> item, data;
    value.vt = VT_I4;
    value.lVal = UIA_ListItemControlTypeId;
    if (FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, value, &item)))
      return {};
    value.lVal = UIA_DataItemControlTypeId;
    if (FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, value, &data)) ||
        !item || !data || FAILED(automation->CreateOrCondition(item.Get(), data.Get(), &filter)))
      return {};
  }
  int count{};
  if (!filter || FAILED(automation->CreateCacheRequest(&cache)) || !cache ||
      FAILED(cache->AddProperty(UIA_ControlTypePropertyId)) ||
      FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) ||
      FAILED(cache->AddProperty(UIA_NamePropertyId)) ||
      FAILED(root->FindAllBuildCache(TreeScope_Descendants, filter.Get(), cache.Get(), &rows)) ||
      !rows || FAILED(rows->get_Length(&count)) || count > 256)
    return {};
  RowHit hit{point};
  hit.inspectedRows = 0;
  for (int i = 0; i < count; ++i) {
    ComPtr<IUIAutomationElement> element;
    CONTROLTYPEID type{};
    RECT rect{};
    BSTR name{};
    if (FAILED(rows->GetElement(i, &element)) || !element ||
        FAILED(element->get_CachedControlType(&type)) ||
        (type != UIA_ListItemControlTypeId && type != UIA_DataItemControlTypeId) ||
        FAILED(element->get_CachedBoundingRectangle(&rect)) || IsRectEmpty(&rect))
      continue;
    ++hit.inspectedRows;
    if (!PtInRect(&rect, point))
      continue;
    if (FAILED(element->get_CachedName(&name)) || !name)
      hit.unresolved();
    else
      hit.consider(rect, std::wstring(name, SysStringLen(name)));
    SysFreeString(name);
    if (hit.ambiguous) break;
  }
  return hit;
}
std::optional<bool> displayedAs(IShellItem *item, const fs::path &path, const std::wstring &label) {
  if (path.filename().native() == label)
    return true;
  PWSTR name{};
  if (FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) || !name)
    return std::nullopt;
  const bool match = label == name;
  CoTaskMemFree(name);
  return match;
}
// When known extensions are hidden, two different files can both appear
// as "Report". Never infer a path from a stem or a stale Shell selection.
// Probe only immediate siblings of the displayed name, off the input thread.
bool uniqueDisplayName(const fs::path &selected, const std::wstring &label) {
  if (!RowHit::valid(label))
    return false;
  WIN32_FIND_DATAW data{};
  const auto dir = selected.parent_path();
  const auto mask = dir / (label + L".*");
  HANDLE search = FindFirstFileExW(mask.c_str(), FindExInfoBasic, &data,
                                  FindExSearchNameMatch, nullptr, 0);
  if (search == INVALID_HANDLE_VALUE)
    return GetLastError() == ERROR_FILE_NOT_FOUND && selected.filename().native() == label;
  struct Close { HANDLE h; ~Close() { FindClose(h); } } close{search};
  unsigned examined{};
  do {
    auto sibling = dir / data.cFileName;
    if (sibling == selected)
      continue;
    if (++examined > 32 || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
      return false;
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(sibling.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        !item || displayedAs(item.Get(), sibling, label).value_or(true))
      return false;
  } while (FindNextFileW(search, &data));
  return GetLastError() == ERROR_NO_MORE_FILES;
}
fs::path subfolderAt(HWND pane, IFolderView2 *view, POINT point, const fs::path &parent,
                     RECT &row, bool &ambiguous) {
  auto hit = itemAt(pane, point);
  int count = -1;
  if (!hit.ambiguous && hit.label.empty()) {
    if (!view || FAILED(view->ItemCount(SVGIO_ALLVIEW, &count)))
      count = -1;
    if (count > 0 && count <= 256) {
      auto cached = rowUnderPoint(pane, point);
      cached.listBackground = hit.listBackground;
      hit = std::move(cached);
    }
  }
  if (hit.ambiguous || (hit.label.empty() && !hit.blank(count))) {
    ambiguous = true;
    return {};
  }
  row = hit.area;
  const auto &label = hit.label;
  if (label.empty())
    return parent;
  // A file with a hidden extension can look exactly like a sibling
  // directory. Never infer a subfolder from a shared display name.
  auto verified = [&](const fs::path &path) {
    if (!PtInRect(&row, point) || !uniqueDisplayName(path, label)) {
      ambiguous = true;
      return fs::path{};
    }
    return path;
  };
  auto candidate = parent / label;
  if (folder(candidate))
    return verified(candidate);
  // A junction or an unavailable cloud folder is not its parent. In
  // particular, never leave the file in Downloads after targeting a link.
  const auto attributes = GetFileAttributesW(candidate.c_str());
  if (attributes != INVALID_FILE_ATTRIBUTES)
    return attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)
               ? fs::path{} : parent;
  // Known folders can have a localized display name. Resolve only an
  // actual immediate child, never a shortcut or a target outside parent.
  ComPtr<IShellItem> selected;
  if (SUCCEEDED(SHCreateItemFromParsingName(parent.c_str(), nullptr,
                                             IID_PPV_ARGS(&selected)))) {
    ComPtr<IShellItem> child;
    if (SUCCEEDED(SHCreateItemFromRelativeName(selected.Get(), label.c_str(), nullptr,
                                              IID_PPV_ARGS(&child))) && child) {
      PWSTR path{};
      if (SUCCEEDED(child->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
        candidate = path;
        CoTaskMemFree(path);
        if (candidate.parent_path() != parent)
          return {};
        if (folder(candidate))
          return verified(candidate);
        const auto attrs = GetFileAttributesW(candidate.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
          return {};
        return parent;
      }
    }
  }
  // A visible item that disappeared or could not be resolved to a real
  // child is not evidence that the user chose the current directory.
  ambiguous = true;
  return {};
}
fs::path staging() {
  wchar_t base[MAX_PATH + 1]{};
  auto len = GetTempPathW(DWORD(std::size(base)), base);
  if (!len || len >= std::size(base))
    return {};
  GUID unique{};
  wchar_t name[40]{};
  if (FAILED(CoCreateGuid(&unique)) || !StringFromGUID2(unique, name, int(std::size(name))))
    return {};
  auto dir = fs::path(base) / (std::wstring(L"Zephpane-Drop-") + name);
  if (CreateDirectoryW(dir.c_str(), nullptr) && folder(dir))
    return dir;
  return {};
}
bool legacyDrop(HWND window, HWND hit, POINT point, const std::vector<fs::path> &files) {
  HWND recipient = hit;
  while (recipient && !(GetWindowLongPtrW(recipient, GWL_EXSTYLE) & WS_EX_ACCEPTFILES)) {
    if (recipient == window)
      return false;
    recipient = GetParent(recipient);
  }
  if (!recipient || GetAncestor(recipient, GA_ROOT) != window)
    return false;
  std::wstring names;
  for (const auto &file : files) {
    names += file.native();
    names.push_back(L'\0');
  }
  names.push_back(L'\0');
  const auto size = names.size() * sizeof(wchar_t);
  auto data = GlobalAlloc(GHND, sizeof(DROPFILES) + size);
  if (!data)
    return false;
  auto info = static_cast<DROPFILES *>(GlobalLock(data));
  if (info) {
    info->pFiles = sizeof(*info);
    info->fWide = TRUE;
    info->pt = point;
    ScreenToClient(recipient, &info->pt);
    memcpy(info + 1, names.data(), size);
    GlobalUnlock(data);
    if (PostMessageW(recipient, WM_DROPFILES, reinterpret_cast<WPARAM>(data), 0))
      return true;
  }
  GlobalFree(data);
  return false;
}

// Let OLE negotiate with the actual drop target in another process. Nothing
// is clicked and no keyboard modifiers are synthesized. Refuse a changed hit.
class FileGesture final : public IDropSource {
  LONG references{1};
  HWND window;
  DWORD pid;
  POINT point;
  Active active;
  bool entered{};
  Clock::time_point until{Clock::now() + 1200ms};
public:
  FileGesture(HWND w, DWORD p, POINT pt, Active allowed)
      : window(w), pid(p), point(pt), active(std::move(allowed)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_IDropSource)
      return E_NOINTERFACE;
    *out = static_cast<IDropSource *>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references); }
  ULONG STDMETHODCALLTYPE Release() override {
    auto count = InterlockedDecrement(&references);
    if (!count)
      delete this;
    return count;
  }
  HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
    POINT now{};
    if (escape || !active->load() || Clock::now() > until ||
        (keys & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) ||
        !GetCursorPos(&now) || abs(now.x - point.x) > 4 || abs(now.y - point.y) > 4 ||
        GetAncestor(WindowFromPoint(now), GA_ROOT) != window || !sameWindow(window, pid))
      return DRAGDROP_S_CANCEL;
    if (entered)
      return DRAGDROP_S_DROP;
    entered = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return S_OK; }
};
bool oleDrop(HWND window, DWORD pid, POINT point, const std::vector<fs::path> &files,
             const Active &active) {
  struct Batch {
    std::vector<PCIDLIST_ABSOLUTE> ids;
    ~Batch() { for (auto p : ids) CoTaskMemFree(const_cast<PIDLIST_ABSOLUTE>(p)); }
  } batch;
  for (const auto &file : files) {
    auto id = ILCreateFromPathW(file.c_str());
    if (!id)
      return false;
    batch.ids.push_back(id);
  }
  ComPtr<IShellItemArray> array;
  ComPtr<IDataObject> data;
  if (FAILED(SHCreateShellItemArrayFromIDLists(UINT(batch.ids.size()), batch.ids.data(), &array)) ||
      !array || FAILED(array->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) || !data)
    return false;
  ComPtr<IDropSource> source;
  source.Attach(new FileGesture(window, pid, point, active));
  // Drive only the current STA's OLE message loop, even on a still mouse.
  auto timer = SetTimer(nullptr, 0, 30, [](HWND, UINT, UINT_PTR, DWORD) {
    PostThreadMessageW(GetCurrentThreadId(), WM_MOUSEMOVE, 0, 0);
  });
  if (!timer)
    return false;
  DWORD effect{};
  const auto result = DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY, &effect);
  KillTimer(nullptr, timer);
  return result == DRAGDROP_S_DROP && (effect & DROPEFFECT_COPY);
}
} // namespace

bool explorer(HWND window) {
  wchar_t cls[128]{};
  return window && GetClassNameW(window, cls, int(std::size(cls))) &&
         (!_wcsicmp(cls, L"CabinetWClass") || !_wcsicmp(cls, L"ExploreWClass"));
}

std::future<Selection> selection(HWND window, DWORD pid, POINT origin, Active active) {
  // A stalled Shell extension must not create an unbounded queue of workers
  // on rapid clicks. A fresh drag is still possible with a previous query in flight.
  static std::counting_semaphore<3> slots{3};
  if (!slots.try_acquire()) {
    std::promise<Selection> skip;
    skip.set_value({});
    return skip.get_future();
  }
  auto lease = std::shared_ptr<void>(nullptr, [](void *) { slots.release(); });
  return onShellThread<Selection>([=]() -> Selection {
    auto hold = lease;
    const auto current = [&] {
      return active->load() && sameWindow(window, pid) && GetForegroundWindow() == window;
    };
    if (!current() || !explorer(window))
      return {};
    HWND pane{};
    ComPtr<IFolderView2> view;
    auto parent = activeFolder(window, pane, &view, origin);
    if (parent.empty() || !view || !current())
      return {};
    // A press may precede Explorer updating its selection by one turn.
    // Bind the label to the pressed row, and require that very row in the
    // shell selection below. Never accept an old, unrelated selection.
    if (!active->load())
      return {};
    auto hit = itemAt(pane, origin);
    if (!hit.ambiguous && hit.label.empty() && current()) hit = rowUnderPoint(pane, origin);
    if (hit.ambiguous) return {{}, true};
    const auto &label = hit.label;
    if (label.empty() || !current())
      return {};
    // Click selection and IFolderView2 are not updated atomically. A
    // previous selection is never a fallback for the pressed row.
    const auto until = Clock::now() + 180ms;
    for (;;) {
      ComPtr<IShellItemArray> selected;
      DWORD count{};
      if (FAILED(view->GetSelection(FALSE, &selected)) ||
          (selected && FAILED(selected->GetCount(&count))) || count > 32)
        return {};
      std::vector<fs::path> paths;
      bool pressedItem = false;
      for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        if (!active->load() || FAILED(selected->GetItemAt(i, &item)) || !item)
          return {};
        PWSTR value{};
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &value)) || !value)
          return {};
        fs::path path(value);
        CoTaskMemFree(value);
        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (path.parent_path() != parent || attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
          return {};
        if (displayedAs(item.Get(), path, label).value_or(false)) {
          if (pressedItem || !uniqueDisplayName(path, label))
            return {{}, true};
          pressedItem = true;
        }
        paths.push_back(std::move(path));
      }
      if (!current() || !IsWindowVisible(pane) || GetAncestor(pane, GA_ROOT) != window)
        return {};
      if (pressedItem) {
        HWND verified{};
        if (activeFolder(window, verified, nullptr, origin) != parent ||
            verified != pane || !current())
          return {};
        return {std::move(paths)};
      }
      if (Clock::now() >= until)
        return {};
      std::this_thread::sleep_for(12ms);
      if (!current())
        return {};
    }
  });
}

std::future<bool> openText(HWND window, DWORD pid, App app, fs::path directory, std::string name,
                           std::string digest, Active active) {
  return onShellThread<bool>([=, app = std::move(app)] {
    auto authorized = [&] {
      return active->load() && sameWindow(window, pid) && GetForegroundWindow() == window;
    };
    if (!authorized())
      return false;
    auto document = verifyDocument(directory, name, digest);
    return document && activateDocument(app, document, authorized);
  });
}

std::future<Target> resolve(HWND window, DWORD pid, POINT point, Active active, Intent intent) {
  // A stuck shell provider may ignore cancellation. Keep a separate
  // allowance for the actual release so hovering cannot starve it.
  static std::counting_semaphore<2> previews{2}, drops{2};
  auto *slots = intent == Intent::Preview ? &previews : &drops;
  if (!slots->try_acquire()) {
    std::promise<Target> skipped;
    skipped.set_value({{}, true, L"busy"});
    return skipped.get_future();
  }
  auto lease = std::shared_ptr<void>(nullptr, [slots](void *) { slots->release(); });
  return onShellThread<Target>([=]() -> Target {
    auto hold = lease;
    if (!active->load() || !sameWindow(window, pid))
      return {};
    if (!explorer(window))
      return intent == Intent::Preview ? Target{} : Target{staging(), false};
    const std::optional<POINT> at =
        intent == Intent::CurrentFolder ? std::nullopt : std::optional<POINT>(point);
    HWND pane{};
    ComPtr<IFolderView2> view;
    auto parent = activeFolder(window, pane, &view, at);
    if (parent.empty())
      return {{}, true, L"folder"};
    if (!active->load() || GetForegroundWindow() != window)
      return {{}, true, L"changed"};
    // The WGC frame includes the portion extending past a monitor edge.
    // For such a point the desktop hit test cannot determine a subfolder.
    // Reject a covered visible point, but allow the *current folder* when
    // the user drops on a frame margin or the empty area off the display.
    auto target = parent;
    RECT row{};
    if (intent != Intent::CurrentFolder) {
      RECT frame{}, list{};
      if (!GetWindowRect(window, &frame) || !PtInRect(&frame, point) ||
          !GetWindowRect(pane, &list))
        return {{}, true, L"miss"};
      const bool onScreen = MonitorFromPoint(point, MONITOR_DEFAULTTONULL) != nullptr;
      if (onScreen && GetAncestor(WindowFromPoint(point), GA_ROOT) != window)
        return {{}, true, L"miss"};
      if (PtInRect(&list, point)) {
        RECT hit{}, visible{};
        bool ambiguous{};
        target = subfolderAt(pane, view.Get(), point, parent, hit, ambiguous);
        if (ambiguous) return {{}, true, L"unclearFolder"};
        if (target != parent && IntersectRect(&visible, &hit, &list))
          IntersectRect(&row, &visible, &frame);
      }
      if (target.empty())
        return {{}, true, L"folder"};
    }
    HWND currentPane{};
    if (!active->load() || !sameWindow(window, pid) || GetForegroundWindow() != window ||
        activeFolder(window, currentPane, nullptr, at) != parent || pane != currentPane)
      return {{}, true, L"changed"};
    const bool subfolder = target != parent;
    return {std::move(target), true, nullptr, subfolder, row, pane};
  });
}
std::future<bool> deliver(HWND window, DWORD pid, POINT point, std::vector<fs::path> files,
                          Active active) {
  return onShellThread<bool>([=, files = std::move(files)] {
    auto hit = WindowFromPoint(point);
    if (!hit || GetAncestor(hit, GA_ROOT) != window || !active->load() ||
        !sameWindow(window, pid) || files.empty())
      return false;
    return legacyDrop(window, hit, point, files) || oleDrop(window, pid, point, files, active);
  });
}

std::optional<LRESULT> refineCaption(HWND window, DWORD pid, POINT point) {
  static_assert(UIA_ButtonControlTypeId == 50000);
  static_assert(UIA_CheckBoxControlTypeId == 50002);
  static_assert(UIA_ComboBoxControlTypeId == 50003);
  static_assert(UIA_EditControlTypeId == 50004);
  static_assert(UIA_HyperlinkControlTypeId == 50005);
  static_assert(UIA_ListItemControlTypeId == 50007);
  static_assert(UIA_MenuItemControlTypeId == 50011);
  static_assert(UIA_RadioButtonControlTypeId == 50013);
  static_assert(UIA_TabItemControlTypeId == 50019);
  static_assert(UIA_SplitButtonControlTypeId == 50031);
  if (!window || !pid)
    return std::nullopt;
  struct Probe {
    std::mutex mu;
    std::condition_variable cv, done;
    uint64_t seq{}, completed{};
    HWND win{};
    DWORD pid{};
    POINT pt{};
    std::optional<LRESULT> answer;
    Probe() {
      std::thread([this] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
          std::lock_guard lk(mu);
          unavailable = true;
          done.notify_all();
          return;
        }
        ComPtr<IUIAutomation> uia;
        ComPtr<IUIAutomationTreeWalker> walker;
        ComPtr<IUIAutomationCacheRequest> cache;
        if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation8, nullptr,
                                       CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) &&
            uia) {
          ComPtr<IUIAutomation2> limits;
          if (SUCCEEDED(uia.As(&limits)) && limits) {
            limits->put_ConnectionTimeout(150);
            limits->put_TransactionTimeout(120);
          }
          uia->get_ControlViewWalker(&walker);
          if (SUCCEEDED(uia->CreateCacheRequest(&cache)) && cache) {
            cache->AddProperty(UIA_ControlTypePropertyId);
            cache->AddProperty(UIA_ProcessIdPropertyId);
            cache->AddProperty(UIA_AutomationIdPropertyId);
            cache->AddProperty(UIA_NamePropertyId);
          }
        }
        for (;;) {
          uint64_t job{};
          HWND w{};
          DWORD p{};
          POINT ptLocal{};
          {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] { return seq != completed; });
            job = seq;
            w = win;
            p = pid;
            ptLocal = pt;
          }
          std::optional<LRESULT> res;
          if (uia && walker && cache && GetAncestor(WindowFromPoint(ptLocal), GA_ROOT) == w) {
            ComPtr<IUIAutomationElement> cur;
            if (SUCCEEDED(uia->ElementFromPointBuildCache(ptLocal, cache.Get(), &cur)) && cur) {
              for (int depth = 0; depth < 5 && cur; ++depth) {
                int elemPid{};
                CONTROLTYPEID type{};
                if (FAILED(cur->get_CachedProcessId(&elemPid)) || DWORD(elemPid) != p ||
                    FAILED(cur->get_CachedControlType(&type)))
                  break;
                if (type == UIA_WindowControlTypeId || type == UIA_TitleBarControlTypeId) {
                  res = HTCAPTION;
                  break;
                }
                BSTR aid{}, nm{};
                cur->get_CachedAutomationId(&aid);
                cur->get_CachedName(&nm);
                std::wstring_view aidView = aid ? std::wstring_view(aid, SysStringLen(aid)) : std::wstring_view{};
                std::wstring_view nameView = nm ? std::wstring_view(nm, SysStringLen(nm)) : std::wstring_view{};
                const LRESULT classified = zeph::classifyCaptionControl(int(type), aidView, nameView);
                if (aid)
                  SysFreeString(aid);
                if (nm)
                  SysFreeString(nm);
                if (classified != HTCAPTION) {
                  res = classified;
                  break;
                }
                if (type == UIA_PaneControlTypeId) {
                  res = HTCAPTION;
                  break;
                }
                ComPtr<IUIAutomationElement> parent;
                if (FAILED(walker->GetParentElementBuildCache(cur.Get(), cache.Get(), &parent)))
                  break;
                cur = std::move(parent);
              }
            }
          }
          {
            std::lock_guard<std::mutex> lk(mu);
            answer = res;
            completed = job;
          }
          done.notify_all();
        }
      }).detach();
    }
    bool unavailable{};
    DWORD busy() {
      std::lock_guard lk(mu);
      return unavailable ? MAXDWORD : seq == completed ? 0 : pid;
    }
    std::optional<LRESULT> query(HWND w, DWORD p, POINT point) {
      std::unique_lock<std::mutex> lk(mu);
      if (unavailable || seq != completed)
        return std::nullopt;
      const uint64_t job = ++seq;
      win = w;
      pid = p;
      pt = point;
      answer.reset();
      cv.notify_one();
      if (!done.wait_for(lk, 45ms, [&] { return completed == job || unavailable; }))
        return std::nullopt;
      return answer;
    }
  };
  // One stalled provider may use at most one slot. Never queue a click
  // behind that process or start an unbounded number of COM workers.
  static auto *pool = new Probe[2];
  Probe *idle{};
  for (unsigned i = 0; i < 2; ++i) {
    const auto busy = pool[i].busy();
    if (busy == pid)
      return std::nullopt;
    if (!busy && !idle)
      idle = &pool[i];
  }
  return idle ? idle->query(window, pid, point) : std::nullopt;
}
} // namespace windowdrop
