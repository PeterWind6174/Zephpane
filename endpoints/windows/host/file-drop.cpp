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
    fs::path path;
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
    ComPtr<IPersistFolder2> location;
    HWND pane{};
    if (FAILED(windows->Item(index, &dispatch)) || !dispatch ||
        // The browser HWND can belong to a tab rather than the frame. Only
        // the visible shell pane's real root identifies the requested view.
        FAILED(dispatch.As(&services)) ||
        FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell))) || !shell ||
        FAILED(shell->QueryActiveShellView(&view)) || !view ||
        FAILED(view->GetWindow(&pane)) || !pane || !IsWindowVisible(pane) ||
        GetAncestor(pane, GA_ROOT) != window || FAILED(view.As(&current)) ||
        FAILED(current->GetFolder(IID_PPV_ARGS(&location))) || !location)
      continue;
    PIDLIST_ABSOLUTE pidl{};
    if (FAILED(location->GetCurFolder(&pidl)) || !pidl)
      continue;
    wchar_t buffer[32768]{};
    const auto found = SHGetPathFromIDListEx(pidl, buffer, DWORD(std::size(buffer)), GPFIDL_DEFAULT);
    CoTaskMemFree(pidl);
    if (found && folder(buffer))
      entries.push_back({pane, shellTabAncestor(window, pane), current, buffer});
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
  const int chosen = pickActiveTab(candidates, foremostShellTab(window), hasPoint);
  if (chosen < 0)
    return {};
  content = entries[chosen].pane;
  if (selected)
    *selected = entries[chosen].view;
  return entries[chosen].path;
}
std::wstring itemAt(HWND view, POINT point, RECT *area = nullptr) {
  RECT rect{};
  if (!GetWindowRect(view, &rect) || !PtInRect(&rect, point))
    return {};
  ComPtr<IUIAutomation> automation;
  ComPtr<IUIAutomationElement> item;
  ComPtr<IUIAutomationTreeWalker> walker;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&automation))) ||
      FAILED(automation->ElementFromPoint(point, &item)) ||
      FAILED(automation->get_ControlViewWalker(&walker)) || !walker)
    return {};
  for (int i = 0; i < 16 && item; ++i) {
    CONTROLTYPEID type{};
    item->get_CurrentControlType(&type);
    if (type == UIA_ListItemControlTypeId || type == UIA_DataItemControlTypeId) {
      BSTR value{};
      if (FAILED(item->get_CurrentName(&value)) || !value)
        break;
      std::wstring label(value, SysStringLen(value));
      SysFreeString(value);
      if (!RowHit::valid(label))
        break;
      RECT itemRect{};
      if (area && SUCCEEDED(item->get_CurrentBoundingRectangle(&itemRect)) &&
          PtInRect(&itemRect, point))
        *area = itemRect;
      return label;
    }
    if (type == UIA_ListControlTypeId || type == UIA_WindowControlTypeId)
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
RowHit rowUnderPoint(HWND pane, POINT point, bool selectedOnly) {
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
  if (selectedOnly) {
    value.vt = VT_BOOL;
    value.boolVal = VARIANT_TRUE;
    if (FAILED(automation->CreatePropertyCondition(UIA_SelectionItemIsSelectedPropertyId,
                                                    value, &filter)))
      return {};
  } else {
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
      !rows || FAILED(rows->get_Length(&count)) || count > (selectedOnly ? 32 : 256))
    return {};
  RowHit hit{point};
  for (int i = 0; i < count; ++i) {
    ComPtr<IUIAutomationElement> element;
    CONTROLTYPEID type{};
    RECT rect{};
    BSTR name{};
    if (FAILED(rows->GetElement(i, &element)) || !element ||
        FAILED(element->get_CachedControlType(&type)) ||
        (type != UIA_ListItemControlTypeId && type != UIA_DataItemControlTypeId) ||
        FAILED(element->get_CachedBoundingRectangle(&rect)) || !PtInRect(&rect, point) ||
        FAILED(element->get_CachedName(&name)) || !name)
      continue;
    hit.consider(rect, std::wstring(name, SysStringLen(name)));
    SysFreeString(name);
  }
  return hit;
}
fs::path subfolderAt(HWND pane, IFolderView2 *view, POINT point, const fs::path &parent,
                     RECT &row) {
  auto label = itemAt(pane, point, &row);
  int count{};
  if (label.empty() && view && SUCCEEDED(view->ItemCount(SVGIO_ALLVIEW, &count)) &&
      count > 0 && count <= 256) {
    auto hit = rowUnderPoint(pane, point, false);
    if (hit.ambiguous)
      return {};
    label = std::move(hit.label);
    row = hit.area;
  }
  if (label.empty())
    return parent;
  auto candidate = parent / label;
  if (folder(candidate))
    return candidate;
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
          return candidate;
        const auto attrs = GetFileAttributesW(candidate.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES ||
            (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
          return {};
      }
    }
  }
  return parent;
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

std::future<std::vector<fs::path>> selection(HWND window, DWORD pid, POINT origin, Active active) {
  // A stalled Shell extension must not create an unbounded queue of workers
  // on rapid clicks. A fresh drag is still possible with a previous query in flight.
  static std::counting_semaphore<3> slots{3};
  if (!slots.try_acquire()) {
    std::promise<std::vector<fs::path>> skip;
    skip.set_value({});
    return skip.get_future();
  }
  auto lease = std::shared_ptr<void>(nullptr, [](void *) { slots.release(); });
  return onShellThread<std::vector<fs::path>>([=]() -> std::vector<fs::path> {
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
    auto label = itemAt(pane, origin);
    if (label.empty() && current())
      label = rowUnderPoint(pane, origin, false).label;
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
        if (path.filename().native() == label || path.stem().native() == label)
          pressedItem = true;
        else if (!pressedItem) {
          value = nullptr;
          if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &value)) && value) {
            pressedItem = label == value;
            CoTaskMemFree(value);
          }
        }
        paths.push_back(std::move(path));
      }
      if (!current() || !IsWindowVisible(pane) || GetAncestor(pane, GA_ROOT) != window)
        return {};
      if (pressedItem)
        return paths;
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
  return onShellThread<Target>([=]() -> Target {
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
        target = subfolderAt(pane, view.Get(), point, parent, hit);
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

LRESULT refineCaption(HWND window, DWORD pid, POINT point) {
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
    return HTCAPTION;
  struct Probe {
    std::mutex mu;
    std::condition_variable cv, done;
    uint64_t seq{}, completed{};
    HWND win{};
    DWORD pid{};
    POINT pt{};
    LRESULT answer{HTCAPTION};
    Probe() {
      std::thread([this] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
          return;
        ComPtr<IUIAutomation> uia;
        ComPtr<IUIAutomationTreeWalker> walker;
        ComPtr<IUIAutomationCacheRequest> cache;
        if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation8, nullptr,
                                       CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) &&
            uia) {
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
          LRESULT res = HTCAPTION;
          if (uia && walker && cache && IsWindow(w)) {
            ComPtr<IUIAutomationElement> cur;
            if (SUCCEEDED(uia->ElementFromPointBuildCache(ptLocal, cache.Get(), &cur)) && cur) {
              for (int depth = 0; depth < 5 && cur; ++depth) {
                int elemPid{};
                CONTROLTYPEID type{};
                if (FAILED(cur->get_CachedProcessId(&elemPid)) || DWORD(elemPid) != p ||
                    FAILED(cur->get_CachedControlType(&type)))
                  break;
                if (type == UIA_WindowControlTypeId || type == UIA_TitleBarControlTypeId)
                  break;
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
                if (type == UIA_PaneControlTypeId)
                  break;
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
    LRESULT query(HWND w, DWORD p, POINT point) {
      std::unique_lock<std::mutex> lk(mu);
      if (seq != completed)
        return HTCAPTION; // previous probe still hung; never block host input
      const uint64_t job = ++seq;
      win = w;
      pid = p;
      pt = point;
      answer = HTCAPTION;
      cv.notify_one();
      if (!done.wait_for(lk, 45ms, [&] { return completed == job; }))
        return HTCAPTION;
      return answer;
    }
  };
  static Probe *probe = new Probe();
  return probe->query(window, pid, point);
}
} // namespace windowdrop
