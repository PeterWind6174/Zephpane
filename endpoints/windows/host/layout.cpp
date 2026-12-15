#include "layout.h"
#include "layout-recovery.h"
#include <algorithm>
#include <array>
#include <bcrypt.h>
#include <chrono>
#include <iostream>
#include <iterator>
#include <limits>
#include <objbase.h>
#include <thread>
#include <wincrypt.h>
#include <winrt/base.h>

namespace {
namespace fs = std::filesystem;
using winrt::handle;
constexpr wchar_t property[] = L"Zephpane.Layout.1";
constexpr DWORD signature = 0x5a504c31;
constexpr size_t limit = 64;
struct Record {
  ULONG_PTR window{}, marker{};
  DWORD pid{}, thread{};
  FILETIME birth{};
  WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
  RECT original{};
  HWND hwnd() const { return reinterpret_cast<HWND>(window); }
};
struct Header {
  DWORD magic = signature;
  DWORD count{}, parent{};
  ULONGLONG deadline{};
};
struct Journal {
  Header header;
  std::vector<Record> records;
};

std::wstring pathOf(HANDLE process) {
  std::wstring s(32768, L'\0');
  DWORD n = DWORD(s.size());
  if (!QueryFullProcessImageNameW(process, 0, s.data(), &n))
    return {};
  s.resize(n);
  return lower(s);
}
bool matches(const Record &r) {
  auto h = r.hwnd();
  DWORD actual{};
  if (!h || !r.thread || !r.pid || !r.marker ||
      GetWindowThreadProcessId(h, &actual) != r.thread || actual != r.pid ||
      GetAncestor(h, GA_ROOT) != h ||
      ULONG_PTR(GetPropW(h, property)) != r.marker)
    return false;
  handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, r.pid)};
  FILETIME birth{}, end{}, kernel{}, user{};
  return process &&
         GetProcessTimes(process.get(), &birth, &end, &kernel, &user) &&
         CompareFileTime(&r.birth, &birth) == 0;
}
bool responsive(HWND h) {
  DWORD_PTR ignored{};
  return SendMessageTimeoutW(h, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                             110, &ignored) != 0;
}
struct LocalData {
  DATA_BLOB data{};
  ~LocalData() {
    if (data.pbData)
      LocalFree(data.pbData);
  }
};
bool storeJournal(const fs::path &file, const Journal &journal) {
  if (journal.records.empty())
    return DeleteFileW(file.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
  if (journal.records.size() > limit)
    return false;
  Header header = journal.header;
  header.count = DWORD(journal.records.size());
  std::vector<BYTE> bytes(sizeof(Header) + header.count * sizeof(Record));
  memcpy(bytes.data(), &header, sizeof(header));
  memcpy(bytes.data() + sizeof(header), journal.records.data(),
         header.count * sizeof(Record));
  DATA_BLOB raw{DWORD(bytes.size()), bytes.data()};
  LocalData encrypted;
  if (!CryptProtectData(&raw, L"Zephpane window placement", nullptr, nullptr,
                        nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted.data))
    return false;
  auto temp =
      file.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".part";
  HANDLE fileHandle =
      CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
  if (fileHandle == INVALID_HANDLE_VALUE)
    return false;
  handle out{fileHandle};
  DWORD n{};
  bool ok = WriteFile(out.get(), encrypted.data.pbData, encrypted.data.cbData,
                      &n, nullptr) &&
            n == encrypted.data.cbData && FlushFileBuffers(out.get());
  out.close();
  if (ok && MoveFileExW(temp.c_str(), file.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return true;
  DeleteFileW(temp.c_str());
  return false;
}
bool loadJournal(const fs::path &file, Journal &result) {
  HANDLE fileHandle = CreateFileW(
      file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (fileHandle == INVALID_HANDLE_VALUE)
    return GetLastError() == ERROR_FILE_NOT_FOUND;
  handle in{fileHandle};
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(in.get(), &info) ||
      info.dwFileAttributes &
          (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) ||
      info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > 64 * 1024)
    return false;
  std::vector<BYTE> bytes(info.nFileSizeLow);
  DWORD n{};
  if (!ReadFile(in.get(), bytes.data(), DWORD(bytes.size()), &n, nullptr) ||
      n != bytes.size())
    return false;
  LocalData clear;
  DATA_BLOB enc{n, bytes.data()};
  if (!CryptUnprotectData(&enc, nullptr, nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &clear.data) ||
      clear.data.cbData < sizeof(Header))
    return false;
  Header header{};
  memcpy(&header, clear.data.pbData, sizeof(header));
  if (header.magic != signature || !header.parent || !header.count ||
      header.count > limit ||
      clear.data.cbData != sizeof(header) + sizeof(Record) * header.count)
    return false;
  result.header = header;
  result.records.resize(header.count);
  memcpy(result.records.data(), clear.data.pbData + sizeof(header),
         sizeof(Record) * header.count);
  return true;
}
constexpr UINT positionFlags = SWP_NOZORDER | SWP_NOOWNERZORDER |
                               SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
bool position(const Record &r, const RECT &box) {
  return matches(r) && !IsRectEmpty(&box) &&
         SetWindowPos(r.hwnd(), nullptr, box.left, box.top, box.right - box.left,
                      box.bottom - box.top, positionFlags);
}

// A maximized window stays maximized on its current monitor if all we
// restore is its maximized placement. First restore the *normal* placement.
// Keep workspace coordinates in WINDOWPLACEMENT, never in SetWindowPos.
bool restoreNormal(const Record &r, WINDOWPLACEMENT placement) {
  const auto h = r.hwnd();
  placement.showCmd = SW_SHOWNOACTIVATE;
  placement.flags &= ~WPF_RESTORETOMAXIMIZED;
  if (!SetWindowPlacement(h, &placement))
    return false;
  int stable = 0;
  for (int i = 0; i < 28; ++i) {
    if (!matches(r))
      return false;
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (!IsZoomed(h) && GetWindowPlacement(h, &wp) &&
        EqualRect(&wp.rcNormalPosition, &placement.rcNormalPosition)) {
      if (++stable == 2)
        return true;
    } else {
      stable = 0;
      // WM_DPICHANGED can apply a suggested position after the first move.
      if (i == 4 || i == 14)
        SetWindowPlacement(h, &placement);
    }
    Sleep(12);
  }
  return false;
}

bool restored(const Record &r) {
  auto h = r.hwnd();
  if (!matches(r))
    return true;
  if (!responsive(h) || !matches(r))
    return false;
  const bool minimized = IsIconic(h);
  const bool hidden = !IsWindowVisible(h);
  const bool maximized = r.placement.showCmd == SW_SHOWMAXIMIZED;
  auto placement = r.placement;
  if (hidden)
    placement.showCmd = SW_HIDE;
  else if (minimized)
    placement.showCmd = SW_SHOWMINNOACTIVE;
  else if (!maximized)
    placement.showCmd = SW_SHOWNOACTIVATE;
  placement.flags |= WPF_ASYNCWINDOWPLACEMENT;
  const auto originalMonitor = MonitorFromRect(&r.original, MONITOR_DEFAULTTONULL);
  if (maximized && !hidden && !minimized && originalMonitor) {
    if (!restoreNormal(r, placement) && !matches(r))
      return true;
  }
  if (!SetWindowPlacement(h, &placement))
    return false;
  int stable = 0;
  for (int i = 0; i < 28; ++i) {
    if (!matches(r))
      return true;
    RECT now{};
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (!GetWindowPlacement(h, &wp) || !GetWindowRect(h, &now))
      return false;
    const bool normal = EqualRect(&wp.rcNormalPosition, &r.placement.rcNormalPosition);
    const bool zoom = bool(IsZoomed(h)) == maximized;
    bool correct = hidden || minimized
        ? normal
        : zoom && EqualRect(&r.original, &now) && (!maximized || normal);
    // SetWindowPlacement adjusts an entirely disconnected location to a
    // usable display. Do not push it off-screen again or leave a stale
    // journal that repositions the user's window on every subsequent login.
    if (!originalMonitor && !correct && !hidden && !minimized && zoom) {
      MONITORINFO info{sizeof(info)};
      auto screen = MonitorFromWindow(h, MONITOR_DEFAULTTONULL);
      RECT visible{};
      if (screen && GetMonitorInfoW(screen, &info) &&
          IntersectRect(&visible, &now, &info.rcWork))
        correct = visible.right - visible.left >= std::min<LONG>(96, now.right - now.left) &&
                  visible.bottom - visible.top >= std::min<LONG>(32, now.bottom - now.top) &&
                  now.top >= info.rcWork.top - 32;
    }
    if (correct) {
      if (++stable == 2) {
        RemovePropW(h, property);
        return true;
      }
    } else {
      stable = 0;
      if (i == 4 || i == 14) {
        if (!hidden && !minimized && !maximized && originalMonitor)
          position(r, r.original);
        else
          SetWindowPlacement(h, &placement);
      }
    }
    Sleep(12);
  }
  std::cout << "layout=restore-pending maximized=" << maximized
            << " zoom=" << !!IsZoomed(h)
            << " monitor=" << (MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == originalMonitor)
            << "\n";
  return false;
}

// Some per-monitor aware apps rescale the rectangle they receive as the
// window crosses displays. Ask for the desired pixel size only once the
// window is on the target DPI. Check the actual size before reporting success.
bool placeOnDisplay(const Record &r, HMONITOR monitor, const RECT &box,
                    const RECT &work, UINT sourceDpi, UINT destinationDpi) {
  const auto h = r.hwnd();
  const bool zoom = r.placement.showCmd == SW_SHOWMAXIMIZED;
  if (zoom) {
    if (!matches(r) || !ShowWindowAsync(h, SW_SHOWNOACTIVATE))
      return false;
    for (int i = 0; i < 18 && matches(r) && IsZoomed(h); ++i)
      Sleep(10);
    if (!matches(r) || IsZoomed(h))
      return false;
  }
  RECT initial = box;
  if (destinationDpi > sourceDpi) {
    initial.right = initial.left + MulDiv(box.right - box.left, sourceDpi, destinationDpi);
    initial.bottom = initial.top + MulDiv(box.bottom - box.top, sourceDpi, destinationDpi);
  }
  if (!position(r, initial))
    return false;
  int stable = 0;
  bool adjusted = false;
  RECT prior{};
  for (int i = 0; i < 32; ++i) {
    Sleep(12);
    if (!matches(r) || !IsWindowVisible(h) || IsIconic(h))
      return false;
    RECT actual{};
    if (!GetWindowRect(h, &actual) ||
        MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != monitor) {
      stable = 0;
      continue;
    }
    const auto dpi = GetDpiForWindow(h);
    if (dpi != destinationDpi && i < 8)
      continue;
    if (!EqualRect(&actual, &box) && (!adjusted || i == 8)) {
      if (!position(r, box))
        return false;
      adjusted = true;
      stable = 0;
      continue;
    }
    if (!EqualRect(&actual, &prior)) {
      prior = actual;
      stable = 0;
    }
    if (++stable < 2)
      continue;
    if (!zoom) {
      // Allow applications to round to a content grid or enforce their own
      // minimum size. Never accept an inaccessible title or an oversized
      // window caused by two consecutive DPI conversions.
      if (actual.left >= work.left - 2 && actual.top >= work.top - 2 &&
          actual.right <= work.right + 2 && actual.bottom <= work.bottom + 2)
        return true;
      continue;
    }
    if (!ShowWindowAsync(h, SW_SHOWMAXIMIZED))
      return false;
    for (int attempt = 0; attempt < 22; ++attempt) {
      Sleep(12);
      if (!matches(r))
        return false;
      if (IsZoomed(h) && MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == monitor)
        return true;
    }
    return false;
  }
  return false;
}

bool recoverJournal(const fs::path &file, DWORD expected = 0) {
  Journal journal;
  if (!loadJournal(file, journal))
    return false;
  if (journal.records.empty() ||
      (expected && expected != journal.header.parent))
    return true;
  if (!interactiveDesktop())
    return false;
  std::reverse(journal.records.begin(), journal.records.end());
  std::erase_if(journal.records, restored);
  std::reverse(journal.records.begin(), journal.records.end());
  journal.header.deadline = 0;
  const bool saved = storeJournal(file, journal);
  return saved && journal.records.empty();
}
bool startGuard(const fs::path &file, handle &done, handle &process) {
  GUID g{};
  wchar_t token[40]{};
  if (FAILED(CoCreateGuid(&g)) || !StringFromGUID2(g, token, 40))
    return false;
  auto name = std::wstring(L"Local\\Zephpane.Layout.") + token;
  handle ready{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
  if (!ready || GetLastError() == ERROR_ALREADY_EXISTS)
    return false;
  const auto end = name + L".done";
  handle completed{CreateEventW(nullptr, TRUE, FALSE, end.c_str())};
  if (!completed || GetLastError() == ERROR_ALREADY_EXISTS)
    return false;
  auto exe = pathOf(GetCurrentProcess());
  if (exe.empty())
    return false;
  std::wstring cmd = L"\"" + exe + L"\" --layout-guard \"" + file.wstring() +
                     L"\" " + std::to_wstring(GetCurrentProcessId()) + L" " +
                     name;
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    return false;
  handle proc{pi.hProcess}, thread{pi.hThread};
  const HANDLE pending[]{ready.get(), proc.get()};
  if (WaitForMultipleObjects(2, pending, FALSE, 3000) != WAIT_OBJECT_0) {
    SetEvent(completed.get());
    return false;
  }
  done = std::move(completed);
  process = std::move(proc);
  return true;
}
} // namespace

std::wstring WindowLayout::adapter(const Source &screen) {
  DISPLAY_DEVICEW dd{sizeof(dd)};
  for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
    if (screen.display == dd.DeviceName &&
        (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
        !(dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER))
      return dd.DeviceString;
    dd = {sizeof(dd)};
  }
  return {};
}
bool WindowLayout::ordinary(const Source &s) {
  HWND h = s.window;
  return h && !s.owner && !s.menu && s.pid != GetCurrentProcessId() &&
         IsWindowVisible(h) && !IsIconic(h) && GetAncestor(h, GA_ROOT) == h &&
         !GetWindow(h, GW_OWNER) &&
         GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(h)) ==
             DPI_AWARENESS_PER_MONITOR_AWARE &&
         !(GetWindowLongPtrW(h, GWL_EXSTYLE) &
           (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) &&
         (GetWindowLongPtrW(h, GWL_STYLE) & WS_THICKFRAME);
}
bool WindowLayout::eligible(const Source &s) {
  if (!s.monitor || s.primary || s.window)
    return false;
  // Some installed indirect displays advertise HDMI. Do not guess from
  // coordinates, DPI, a user-editable monitor caption or connector type.
  auto name = lower(adapter(s));
  return name == L"zako display adapter" ||
         name == L"gameviewer virtual display adapter";
}
void WindowLayout::recoverOnStart(const fs::path &directory,
                                  LayoutRecovery &recovery) {
  // The workspace already holds the per-session host mutex. An earlier
  // instance's guard will now defer to us, even if no new peer ever calls.
  const auto file = fs::absolute(directory / L"layout-state.dpapi");
  Journal journal;
  if (!loadJournal(file, journal) || journal.records.empty())
    return;
  const auto now = GetTickCount64();
  const auto until = std::min<ULONGLONG>(now + 120000, journal.header.deadline);
  const auto delay = std::chrono::milliseconds(until > now ? until - now : 0);
  auto resume = [file, owner = journal.header.parent] {
    try {
      const bool ok = recoverJournal(file, owner);
      std::cout << "layout=startup-recovery ok=" << ok << "\n";
    } catch (...) {
      std::cout << "layout=startup-recovery failed\n";
    }
  };
  if (!recovery.schedule(delay, resume))
    resume();
}
int WindowLayout::guard(const wchar_t *file, DWORD parent,
                        const wchar_t *ready) {
  if (!parent ||
      !std::wstring_view(ready).starts_with(L"Local\\Zephpane.Layout.") ||
      fs::path(file).filename() != L"layout-state.dpapi")
    return 2;
  handle other{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, parent)};
  handle notify{OpenEventW(EVENT_MODIFY_STATE, FALSE, ready)};
  auto own = pathOf(GetCurrentProcess());
  auto end = std::wstring(ready) + L".done";
  handle completed{OpenEventW(SYNCHRONIZE, FALSE, end.c_str())};
  if (!notify || !completed || !other || own.empty() ||
      pathOf(other.get()) != own || !SetEvent(notify.get()))
    return 2;
  // A GUI host can serve many sessions before the process exits. Once
  // this session's journal has been cleared, this guard has no further job.
  const HANDLE pending[]{completed.get(), other.get()};
  const DWORD result = WaitForMultipleObjects(2, pending, FALSE, INFINITE);
  if (result == WAIT_OBJECT_0)
    return 0;
  if (result != WAIT_OBJECT_0 + 1)
    return 3;
  Journal journal;
  if (!loadJournal(file, journal))
    return 4;
  if (journal.records.empty() || journal.header.parent != parent)
    return 0;
  const auto until =
      std::min<ULONGLONG>(GetTickCount64() + 120000, journal.header.deadline);
  while (until > GetTickCount64()) {
    Sleep(150);
    Journal status;
    if (!loadJournal(file, status) || status.records.empty() ||
        status.header.parent != parent)
      return 0;
  }
  // A subsequent host recovers this journal under the same session mutex.
  handle exclusive{
      CreateMutexW(nullptr, FALSE, L"Local\\ZephpanePhaseOneHost")};
  if (!exclusive || GetLastError() == ERROR_ALREADY_EXISTS)
    return 0;
  for (int n = 0; n < 6; ++n) {
    if (recoverJournal(file, parent))
      return 0;
    Sleep(500);
  }
  return 5;
}

struct WindowLayout::State {
  struct Entry {
    std::wstring app, name;
    bool child{};
  };
  fs::path file;
  Journal journal;
  std::map<HWND, Entry> entries;
  std::set<std::wstring> scopes;
  std::set<HWND> failed;
  std::wstring display;
  handle done, guard;
  bool available = false, deferred = false;

  explicit State(const fs::path &dir)
      : file(fs::absolute(dir / L"layout-state.dpapi")) {
    journal.header.parent = GetCurrentProcessId();
  }
  ~State() {
    if (done && journal.records.empty())
      SetEvent(done.get());
  }
  void recoverPrevious() {
    available = recoverJournal(file);
    if (!available)
      std::cout << "layout=previous-journal-pending\n";
  }
  bool save() {
    if (storeJournal(file, journal))
      return true;
    available = false;
    std::cout << "layout=journal-unavailable\n";
    return false;
  }
  bool restore(const std::wstring &app) {
    if (!interactiveDesktop())
      return false;
    if (app.empty())
      scopes.clear();
    else
      scopes.erase(app);
    bool all = true;
    auto &v = journal.records;
    // Owned popups must move first, while the owner still exists.
    for (int child = 1; child >= 0; --child) {
      std::erase_if(v, [&](const Record &r) {
        auto it = entries.find(r.hwnd());
        if (it == entries.end())
          return !matches(r);
        if ((!app.empty() && app != it->second.app) ||
            it->second.child != bool(child))
          return false;
        if (!restored(r)) {
          all = false;
          return false;
        }
        entries.erase(it);
        std::cout << "layout=restored child=" << child << "\n";
        return true;
      });
    }
    if (entries.empty()) {
      display.clear();
      failed.clear();
    }
    return save() && all;
  }
  bool move(const Source &s, const Source &screen, Entry scope) {
    auto h = s.window;
    const bool owned = scope.child;
    if (!available || !h || s.pid == GetCurrentProcessId() || s.menu ||
        !IsWindowVisible(h) || IsIconic(h) || entries.contains(h) ||
        GetAncestor(h, GA_ROOT) != h || GetPropW(h, property) ||
        !responsive(h) || journal.records.size() >= limit ||
        GetWindow(h, GW_OWNER) != s.owner ||
        (!owned && (s.owner || GetAwarenessFromDpiAwarenessContext(
                                   GetWindowDpiAwarenessContext(h)) !=
                                   DPI_AWARENESS_PER_MONITOR_AWARE)) ||
        (!owned && (GetWindowLongPtrW(h, GWL_EXSTYLE) &
                    (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) ||
        (!display.empty() && screen.display != display) ||
        MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == screen.monitor)
      return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(screen.monitor, &mi) ||
        (mi.dwFlags & MONITORINFOF_PRIMARY))
      return false;
    Record r{};
    r.window = ULONG_PTR(h);
    r.thread = GetWindowThreadProcessId(h, &r.pid);
    if (!r.thread || r.pid != s.pid || !GetWindowPlacement(h, &r.placement) ||
        !GetWindowRect(h, &r.original) || IsRectEmpty(&r.original))
      return false;
    handle p{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, r.pid)};
    FILETIME end{}, kernel{}, user{};
    DWORD sid = 0, ours = 0;
    if (!p || !GetProcessTimes(p.get(), &r.birth, &end, &kernel, &user) ||
        !ProcessIdToSessionId(r.pid, &sid) ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &ours) || ours != sid ||
        BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&r.marker),
                        sizeof(r.marker),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
        !r.marker)
      return false;
    if ((!guard || WaitForSingleObject(guard.get(), 0) != WAIT_TIMEOUT) &&
        !startGuard(file, done, guard)) {
      std::cout << "layout=guard-not-ready\n";
      return false;
    }
    if (!SetPropW(h, property, HANDLE(r.marker))) {
      std::cout << "layout=marker-denied\n";
      return false;
    }
    journal.records.push_back(r);
    if (!save() || !matches(r)) {
      if (matches(r))
        RemovePropW(h, property);
      journal.records.pop_back();
      return false;
    }
    auto original = r.original, target = mi.rcWork;
    if (r.placement.showCmd == SW_SHOWMAXIMIZED &&
        !IsRectEmpty(&r.placement.rcNormalPosition))
      original = r.placement.rcNormalPosition; // extents only, not position
    auto dpi = std::clamp<unsigned>(s.dpi, 48, 960);
    int w =
        std::min<int>(target.right - target.left,
                      MulDiv(original.right - original.left, screen.dpi, dpi));
    int height =
        std::min<int>(target.bottom - target.top,
                      MulDiv(original.bottom - original.top, screen.dpi, dpi));
    int shift = owned ? 0 : int(entries.size() % 5) * 24;
    int x = std::clamp<int>((target.left + target.right - w) / 2 + shift,
                            target.left, target.right - w);
    int y = std::clamp<int>((target.top + target.bottom - height) / 2 + shift,
                            target.top, target.bottom - height);
    if (owned) {
      RECT parent{};
      if (GetWindowRect(s.owner, &parent)) {
        x = std::clamp<int>((parent.left + parent.right - w) / 2, target.left,
                            target.right - w);
        y = std::clamp<int>((parent.top + parent.bottom - height) / 2,
                            target.top, target.bottom - height);
      }
    }
    const RECT destination{x, y, x + w, y + height};
    const bool moved = placeOnDisplay(r, screen.monitor, destination, target,
                                      dpi, screen.dpi);
    if (!moved && restored(r)) {
      journal.records.pop_back();
      save();
      return false;
    }
    entries[h] = std::move(scope);
    display = screen.display;
    std::cout << "layout=" << (moved ? "moved" : "restore-pending")
              << " child=" << owned << " fromDpi=" << dpi
              << " toDpi=" << GetDpiForWindow(h) << "\n";
    return moved;
  }
};

WindowLayout::WindowLayout(const fs::path &directory, LayoutRecovery *owner)
    : state(std::make_shared<State>(directory)), recovery(owner) {
  if (!recovery || !recovery->pending())
    state->recoverPrevious();
}
void WindowLayout::prepareShare() {
  if (!recovery)
    return;
  const bool previous = recovery->pending();
  recovery->finish();
  if (previous || !state->available)
    state->recoverPrevious();
}
WindowLayout::~WindowLayout() {
  if (!active())
    return;
  if (state->deferred) {
    if (!recovery)
      return; // The one-shot CLI exits; the child observes its deadline.
    const auto now = GetTickCount64();
    const auto until = state->journal.header.deadline;
    const auto delay = std::chrono::milliseconds(until > now ? until - now : 0);
    if (recovery->schedule(delay, [pending = state] {
          try {
            const bool ok = pending->restore({});
            std::cout << "layout=delayed-recovery ok=" << ok << "\n";
          } catch (...) {
            std::cout << "layout=delayed-recovery failed\n";
          }
        }))
      return;
  }
  try {
    restore();
  } catch (...) {
  }
}
bool WindowLayout::begin(const Source &s, const Source &screen,
                         const std::wstring &name) {
  if (!eligible(screen) || s.app.empty() || s.owner || !interactiveDesktop())
    return false;
  if (!state->move(s, screen, {s.app, name, false}))
    return false;
  state->scopes.insert(s.app);
  return true;
}
bool WindowLayout::follow(const std::vector<Source> &rows,
                          const std::vector<Source> &screens,
                          const std::set<std::wstring> &excluded,
                          bool allowMoves) {
  if (!active())
    return false;
  auto it = std::find_if(screens.begin(), screens.end(), [&](const auto &s) {
    return s.display == state->display;
  });
  if (it == screens.end() || !eligible(*it)) {
    restore();
    return true;
  }
  auto &v = state->journal.records;
  if (std::erase_if(v, [&](const Record &r) {
        if (matches(r))
          return false;
        state->entries.erase(r.hwnd());
        return true;
      })) {
    state->save();
    if (v.empty()) {
      state->scopes.clear();
      state->failed.clear();
      state->display.clear();
      return true;
    }
  }
  for (auto &key : excluded)
    if (state->scopes.contains(key)) {
      restore(key);
      return true;
    }
  if (!allowMoves || !interactiveDesktop())
    return false;
  for (auto &s : rows) {
    if (!s.window || s.menu || s.display == it->display ||
        state->entries.contains(s.window) || state->failed.contains(s.window) ||
        !state->scopes.contains(s.app))
      continue;
    auto owner = state->entries.find(s.owner);
    if (!s.owner) {
      // A new top-level window must share both the application and a live
      // process with a migrated root. Packaged app IDs alone are not trusted.
      owner = std::find_if(
          state->entries.begin(), state->entries.end(), [&](const auto &pair) {
            DWORD pid{};
            return !pair.second.child && pair.second.app == s.app &&
                   GetWindowThreadProcessId(pair.first, &pid) && pid == s.pid;
          });
    }
    if (owner == state->entries.end() || owner->second.app != s.app)
      continue;
    if (state->move(s, *it, {s.app, owner->second.name, bool(s.owner)}))
      return true;
    state->failed.insert(s.window);
  }
  return false;
}
bool WindowLayout::restore(std::wstring app) {
  return !active() || state->restore(app);
}
void WindowLayout::onTransportLoss(unsigned seconds) {
  if (!active() || !seconds)
    return;
  state->journal.header.deadline =
      GetTickCount64() + std::min(seconds, 120u) * 1000;
  state->deferred = state->save();
}
bool WindowLayout::contains(HWND h) const { return state->entries.contains(h); }
bool WindowLayout::active() const { return !state->entries.empty(); }
std::wstring WindowLayout::summary() const {
  std::set<std::wstring> names;
  for (const auto &[_, entry] : state->entries)
    names.insert(entry.name);
  std::wstring result;
  for (const auto &name : names) {
    if (!result.empty())
      result += L"、";
    result += name;
  }
  return result;
}
std::wstring WindowLayout::display() const { return state->display; }
