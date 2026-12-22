#include "file-drop.h"
#include <ole2.h>
#include <UIAutomation.h>
#include <exdisp.h>
#include <shlobj.h>
#include <shlguid.h>
#include <wrl/client.h>
#include "catalog.h"
#include <algorithm>
#include <chrono>
#include <thread>
#include <string>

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
// Explorer on Windows 11 can publish several IWebBrowser2 objects with the
// same HWND. Ignore inactive tab views, including the previous tab's folder.
fs::path activeFolder(HWND window, HWND &content) {
  ComPtr<IShellWindows> windows;
  long count{};
  if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL,
                               IID_PPV_ARGS(&windows))) || !windows ||
      FAILED(windows->get_Count(&count)))
    return {};
  for (long i = 0; i < count && i < 128; ++i) {
    VARIANT index{};
    index.vt = VT_I4;
    index.lVal = i;
    ComPtr<IDispatch> dispatch;
    ComPtr<IWebBrowser2> browser;
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> shell;
    ComPtr<IShellView> view;
    ComPtr<IFolderView2> current;
    ComPtr<IPersistFolder2> location;
    SHANDLE_PTR owner{};
    HWND pane{};
    if (FAILED(windows->Item(index, &dispatch)) || !dispatch ||
        FAILED(dispatch.As(&browser)) || FAILED(browser->get_HWND(&owner)) ||
        reinterpret_cast<HWND>(owner) != window || FAILED(browser.As(&services)) ||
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
    if (found && folder(buffer)) {
      content = pane;
      return buffer;
    }
  }
  return {};
}
fs::path subfolderAt(HWND view, POINT point, const fs::path &parent) {
  RECT rect{};
  if (!GetWindowRect(view, &rect) || !PtInRect(&rect, point))
    return parent;
  ComPtr<IUIAutomation> automation;
  ComPtr<IUIAutomationElement> item;
  ComPtr<IUIAutomationTreeWalker> walker;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(&automation))) ||
      FAILED(automation->ElementFromPoint(point, &item)) ||
      FAILED(automation->get_ControlViewWalker(&walker)) || !walker)
    return parent;
  for (int i = 0; i < 10 && item; ++i) {
    CONTROLTYPEID type{};
    item->get_CurrentControlType(&type);
    if (type == UIA_ListItemControlTypeId || type == UIA_DataItemControlTypeId) {
      BSTR value{};
      if (FAILED(item->get_CurrentName(&value)) || !value)
        break;
      std::wstring label(value, SysStringLen(value));
      SysFreeString(value);
      if (label.empty() || label == L"." || label == L".." ||
          label.find_first_of(L"/\\:") != label.npos || label.find(L'\0') != label.npos ||
          label.back() == L'.' || label.back() == L' ')
        break;
      auto candidate = parent / label;
      if (folder(candidate))
        return candidate;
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
            if (candidate.parent_path() == parent && folder(candidate))
              return candidate;
          }
        }
      }
      break;
    }
    if (type == UIA_ListControlTypeId || type == UIA_WindowControlTypeId)
      break;
    ComPtr<IUIAutomationElement> next;
    if (FAILED(walker->GetParentElement(item.Get(), &next)))
      break;
    item = std::move(next);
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

std::future<Target> resolve(HWND window, DWORD pid, POINT point, Active active) {
  return onShellThread<Target>([=]() -> Target {
    if (!active->load() || !sameWindow(window, pid))
      return {};
    wchar_t cls[128]{};
    GetClassNameW(window, cls, int(std::size(cls)));
    if (_wcsicmp(cls, L"CabinetWClass") && _wcsicmp(cls, L"ExploreWClass"))
      return {staging(), false};
    HWND pane{};
    auto parent = activeFolder(window, pane);
    if (parent.empty() || !active->load() ||
        GetAncestor(WindowFromPoint(point), GA_ROOT) != window)
      return {};
    return {subfolderAt(pane, point, parent), true};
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
} // namespace windowdrop
