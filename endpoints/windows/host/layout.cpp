#include "layout.h"
#include "layout-recovery.h"
#include <algorithm>
#include <array>
#include <bcrypt.h>
#include <chrono>
#include <dwmapi.h>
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
constexpr DWORD signature = 0x5a504c31, withDisplay = 0x5a504c32;
constexpr DWORD withDesktop = 0x5a504c33;
// The two flags occupy the old tail padding. Older virtual-screen journals
// never grant permission to reconfigure a primary or physical screen.
static_assert(sizeof(VirtualDisplay::Snapshot) == 812);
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
struct ReturnCheck {
  Record record;
  ULONGLONG started{};
  LayoutRecheck timing;
};
using Returns = std::vector<ReturnCheck>;
struct Journal {
  Header header;
  std::vector<Record> records;
  std::optional<VirtualDisplay::Snapshot> snapshot;
  Returns checking;
  bool active() const { return snapshot || !records.empty(); }
  bool empty() const { return !active() && checking.empty(); }
};

std::wstring pathOf(HANDLE process) {
  std::wstring s(32768, L'\0');
  DWORD n = DWORD(s.size());
  if (!QueryFullProcessImageNameW(process, 0, s.data(), &n))
    return {};
  s.resize(n);
  return lower(s);
}
bool sameApplicationProcess(HWND original, DWORD pid) {
  DWORD existing{};
  if (!pid || !GetWindowThreadProcessId(original, &existing))
    return false;
  if (existing == pid)
    return true;
  // Chromium profiles and packaged applications can create a sibling in a
  // different process. The caller already compared the full catalog app id.
  handle a{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, existing)};
  handle b{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
  if (!a || !b)
    return false;
  const auto image = pathOf(a.get());
  return !image.empty() && image == pathOf(b.get());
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
  if (journal.empty())
    return DeleteFileW(file.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
  const auto count = journal.records.size() + journal.checking.size();
  if (count > limit)
    return false;
  Header header = journal.header;
  header.count = DWORD(count);
  header.magic = !journal.snapshot ? signature :
                 journal.snapshot->desktop ? withDesktop : withDisplay;
  const auto end = sizeof(Header) + header.count * sizeof(Record);
  std::vector<BYTE> bytes(end + (journal.snapshot ? sizeof(VirtualDisplay::Snapshot) : 0));
  memcpy(bytes.data(), &header, sizeof(header));
  // Keep the same on-disk format across upgrades. A crash during the
  // last half-second must still leave the original, not an interim size.
  auto outRecord = bytes.data() + sizeof(header);
  for (const auto &r : journal.records) {
    memcpy(outRecord, &r, sizeof(r));
    outRecord += sizeof(r);
  }
  for (const auto &c : journal.checking) {
    memcpy(outRecord, &c.record, sizeof(c.record));
    outRecord += sizeof(c.record);
  }
  if (journal.snapshot)
    memcpy(bytes.data() + end, &*journal.snapshot, sizeof(VirtualDisplay::Snapshot));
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
  const bool display = header.magic == withDisplay || header.magic == withDesktop;
  const auto end = sizeof(header) + sizeof(Record) * header.count;
  if ((!display && header.magic != signature) || !header.parent ||
      (!display && !header.count) || header.count > limit ||
      clear.data.cbData != end + (display ? sizeof(VirtualDisplay::Snapshot) : 0))
    return false;
  result.header = header;
  result.records.resize(header.count);
  if (header.count)
    memcpy(result.records.data(), clear.data.pbData + sizeof(header), sizeof(Record) * header.count);
  if (display) {
    auto &snapshot = result.snapshot.emplace();
    memcpy(&snapshot, clear.data.pbData + end, sizeof(snapshot));
    if (header.magic == withDisplay)
      snapshot.desktop = snapshot.primary = false;
    if (snapshot.desktop != (header.magic == withDesktop) || !VirtualDisplay::valid(snapshot))
      return false;
  }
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

struct WindowReturn {
  Record r;
  UINT originalDpi{};
  HMONITOR originalMonitor{};
  WINDOWPLACEMENT placement{};
  bool minimized{}, hidden{}, maximized{}, normalWindow{};
  LayoutSettlement settlement{};
  std::optional<bool> result{};

  std::optional<bool> start(bool staging) {
    auto h = r.hwnd();
    if (!matches(r))
      return true;
    originalMonitor = MonitorFromRect(&r.original, MONITOR_DEFAULTTONULL);
    const bool crossing = originalMonitor &&
                          MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != originalMonitor;
    if (staging && (!crossing || !IsWindowVisible(h) || IsIconic(h)))
      return true;
    GUITHREADINFO gui{sizeof(gui)};
    if ((GetGUIThreadInfo(r.thread, &gui) && gui.hwndMoveSize) ||
        !responsive(h) || !matches(r))
      return false;
    minimized = IsIconic(h);
    hidden = !IsWindowVisible(h);
    maximized = r.placement.showCmd == SW_SHOWMAXIMIZED;
    placement = r.placement;
    if (hidden)
      placement.showCmd = SW_HIDE;
    else if (minimized)
      placement.showCmd = SW_SHOWMINNOACTIVE;
    else if (!maximized)
      placement.showCmd = SW_SHOWNOACTIVATE;
    placement.flags |= WPF_ASYNCWINDOWPLACEMENT;
    if (maximized && !hidden && !minimized && originalMonitor) {
      if (!restoreNormal(r, placement) && !matches(r))
        return true;
    }
    // Moving a 200% window to a 100% screen can post a second resize.
    // Transfer it first, let the app consume WM_DPICHANGED, then enforce the
    // saved physical bounds from the destination. Do not scale those again.
    normalWindow = !hidden && !minimized && !maximized;
    RECT atStart{};
    const bool alreadyThere = normalWindow && originalMonitor && !crossing && !IsZoomed(h) &&
                              GetWindowRect(h, &atStart) && EqualRect(&atStart, &r.original);
    if (staging && normalWindow && crossing && !IsZoomed(h)) {
      // First cross monitors WITHOUT asking Explorer to resize. Passing the
      // home rectangle to SetWindowPlacement on the 200% display lets the
      // destination DPI machinery halve an already 100% rectangle.
      RECT outer{};
      if (!GetWindowRect(h, &outer) || !matches(r))
        return false;
      const LONG x = r.original.left + ((r.original.right - r.original.left) -
                      (outer.right - outer.left)) / 2;
      if (!SetWindowPos(h, nullptr, x, r.original.top, 0, 0, positionFlags | SWP_NOSIZE))
        return false;
    } else if (!alreadyThere) {
      // Once back on the target, r.original already has the correct physical
      // units. Replaying a workspace placement here can trigger another DPI
      // conversion before Explorer finishes processing the earlier move.
      const bool atDestination = normalWindow && originalMonitor && !crossing && !IsZoomed(h);
      if (atDestination ? !position(r, r.original) : !SetWindowPlacement(h, &placement))
        return false;
    }
    return std::nullopt;
  }
  std::optional<bool> sample(unsigned i, bool staging, Returns *checking) {
    const auto h = r.hwnd();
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
        : zoom && (maximized ? normal && originalMonitor &&
                                  MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == originalMonitor
                            : EqualRect(&r.original, &now));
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
    const auto monitor = MonitorFromWindow(h, MONITOR_DEFAULTTONULL);
    const bool arrived = !originalMonitor || monitor == originalMonitor;
    const UINT dpi = GetDpiForWindow(h);
    if (staging && arrived && zoom) {
      if (!normalWindow || settlement.observe(true, dpi))
        return true; // Keep the marker until the display has also settled.
      return std::nullopt;
    }
    if (!staging && settlement.observe(correct && (hidden || minimized || arrived), dpi)) {
      if (checking && normalWindow && originalMonitor) {
        const UINT expected = originalDpi ? originalDpi : dpi;
        checking->push_back({r, GetTickCount64(), {expected, 200, dpi == expected}});
      } else {
        RemovePropW(h, property);
      }
      return true;
    }
    if (!correct && (i == 3 || i == 10 || i == 20)) {
      GUITHREADINFO gui{sizeof(gui)};
      if ((GetGUIThreadInfo(r.thread, &gui) && gui.hwndMoveSize) ||
          !matches(r) || !interactiveDesktop())
        return false;
      if (normalWindow && arrived && originalMonitor)
        position(r, r.original);
      else
        SetWindowPlacement(h, &placement);
    }
    return std::nullopt;
  }
};

void returnBatch(std::vector<WindowReturn> &batch, bool staging, Returns *checking) {
  for (auto &entry : batch) {
    if (!interactiveDesktop())
      return;
    entry.result = entry.start(staging);
  }
  settleWindowBatch(batch, [&](WindowReturn &entry, unsigned tick) {
    return entry.sample(tick, staging, checking);
  }, [](unsigned ms) { Sleep(ms); });
}

bool restored(const Record &r, Returns *checking, UINT originalDpi) {
  std::vector<WindowReturn> batch{{r, originalDpi}};
  returnBatch(batch, false, checking);
  return batch.front().result.value_or(false);
}

// The first pass ran after the display rollback. Keep checking the *same*
// normal windows on the original monitor without delaying capture or input.
// Do not fight a local move, a new desktop, a minimize or an explicit resize.
bool pollReturns(Journal &journal, HWND userResize = nullptr) {
  if (journal.checking.empty())
    return false;
  const auto now = GetTickCount64();
  bool changed = false;
  std::erase_if(journal.checking, [&](ReturnCheck &check) {
    const auto &r = check.record;
    const auto h = r.hwnd();
    const auto elapsed = now - check.started;
    if (userResize ? h != userResize : elapsed < check.timing.next)
      return false;
    if (!matches(r))
      return true;
    auto finish = [&] {
      if (matches(r))
        RemovePropW(h, property);
      return true;
    };
    const auto target = MonitorFromRect(&r.original, MONITOR_DEFAULTTONULL);
    GUITHREADINFO gui{sizeof(gui)};
    if (userResize || !target || !IsWindowVisible(h) || IsIconic(h) || IsZoomed(h) ||
        MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != target ||
        (GetGUIThreadInfo(r.thread, &gui) && gui.hwndMoveSize))
      return finish();
    RECT actual{};
    const auto dpi = interactiveDesktop() && GetWindowRect(h, &actual) ? GetDpiForWindow(h) : 0;
    // A position-only change belongs to the user.
    const bool exact = (actual.right - actual.left == r.original.right - r.original.left &&
                        actual.bottom - actual.top == r.original.bottom - r.original.top);
    using Decision = LayoutRecheck::Decision;
    switch (check.timing.observe(elapsed, exact, dpi)) {
    case Decision::Correct:
      changed |= position(r, r.original);
      std::cout << "layout=late-dpi-correction elapsed=" << elapsed
                << " dpi=" << dpi << " from=" << actual.right - actual.left
                << "x" << actual.bottom - actual.top << " to="
                << r.original.right - r.original.left << "x"
                << r.original.bottom - r.original.top << "\n";
      break;
    case Decision::Done:
      return finish();
    case Decision::RetryLater:
      // A blocked desktop or an unresponsive app is not a confirmed return.
      // Keep the marker and the durable record for the next recovery owner.
      journal.records.push_back(r);
      std::cout << "layout=late-dpi-pending\n";
      return true;
    case Decision::Wait:
      break;
    }
    return false;
  });
  return changed;
}
void finishReturns(Journal &journal) {
  while (!journal.checking.empty()) {
    pollReturns(journal);
    if (!journal.checking.empty())
      Sleep(16);
  }
}

// Some per-monitor aware apps rescale the rectangle they receive as the
// window crosses displays. Ask for the desired pixel size only once the
// window is on the target DPI. Check the actual size before reporting success.
// Keep the captured DWM rectangle proportional. During WM_DPICHANGED
// Explorer can publish its old resize margins for one composition pass.
bool refitFrame(RECT &box, const RECT &work, LayoutExtent source, UINT from, UINT to,
                const RECT &actual, const RECT &visible) {
  if (IsRectEmpty(&visible) || !source.w || !source.h ||
      visible.left < actual.left - 2 || visible.top < actual.top - 2 ||
      visible.right > actual.right + 2 || visible.bottom > actual.bottom + 2)
    return false;
  const LayoutExtent border{int(actual.right - actual.left - (visible.right - visible.left)),
                            int(actual.bottom - actual.top - (visible.bottom - visible.top))};
  if (border.w < 0 || border.h < 0 || border.w > 128 || border.h > 128)
    return false;
  const auto size = fitVisibleWindow(source, {int(work.right - work.left),
      int(work.bottom - work.top)}, border, from, to);
  if (!size.w || !size.h || (size.w == box.right - box.left && size.h == box.bottom - box.top))
    return false;
  const LONG x = std::clamp((box.left + box.right - size.w) / 2, work.left, work.right - size.w);
  const LONG y = std::clamp((box.top + box.bottom - size.h) / 2, work.top, work.bottom - size.h);
  box = {x, y, x + size.w, y + size.h};
  return true;
}

bool placeOnDisplay(const Record &r, HMONITOR monitor, RECT &box,
                    const RECT &work, UINT sourceDpi, UINT destinationDpi,
                    LayoutExtent source) {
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
  int adjusted = 0;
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
    if (dpi != destinationDpi && i < 8 &&
        GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(h)) ==
            DPI_AWARENESS_PER_MONITOR_AWARE)
      continue;
    bool refitted = false;
    if (!zoom && source.w && adjusted < 2 && (!adjusted || EqualRect(&box, &actual))) {
      RECT visible{};
      if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &visible,
                                          sizeof(visible))))
        refitted = refitFrame(box, work, source, sourceDpi, destinationDpi, actual, visible);
    }
    // The temporary (source-DPI) rectangle can sit inside the work area
    // for several frames. A stable position alone does not mean arrival.
    const bool staging = !zoom && layoutScaleDrift(
        actual.right - actual.left, actual.bottom - actual.top,
        box.right - box.left, box.bottom - box.top, sourceDpi, destinationDpi);
    if (!EqualRect(&actual, &box) && (!adjusted || refitted || (staging && adjusted < 3 &&
          i >= adjusted * 8))) {
      if (!position(r, box))
        return false;
      ++adjusted;
      stable = 0;
      continue;
    }
    if (staging)
      continue;
    if (!EqualRect(&actual, &prior)) {
      prior = actual;
      stable = 0;
    }
    if (++stable < 2)
      continue;
    if (!zoom) {
      // A normal XAML window can finish WM_DPICHANGED between the last
      // SetWindowPos and the first DWM sample. Refit to the real borders,
      // not to the one-frame staging rectangle. Avoid moving a window just
      // because it picked a slightly different position.
      if (source.w && adjusted < 3) {
        RECT visible{}, corrected = actual;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS,
                                             &visible, sizeof(visible))) &&
            refitFrame(corrected, work, source, sourceDpi, destinationDpi, actual, visible) &&
            !EqualRect(&corrected, &box) && position(r, corrected)) {
          box = corrected;
          ++adjusted;
          stable = 0;
          continue;
        }
      }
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

// Keep the original window records and markers until after the display
// switch. An early correct rectangle can still be overwritten by a delayed
// per-monitor resize. All exits, including the crash guard, use this order.
bool returnDisplay(Journal &journal) {
  if (!journal.snapshot)
    return true;
  std::vector<WindowReturn> staging;
  for (auto it = journal.records.rbegin(); it != journal.records.rend(); ++it)
    staging.push_back({*it});
  returnBatch(staging, true, nullptr);
  if (!interactiveDesktop() || !VirtualDisplay::restore(*journal.snapshot))
    return false;
  journal.snapshot.reset();
  return true;
}

template <class Restore>
bool restoreDisplayAndWindows(Journal &journal, Restore restore) {
  const bool changed = journal.snapshot.has_value();
  const bool displayOk = returnDisplay(journal);
  const bool windowsOk = settleDisplayReturn(
      changed && displayOk, [&] { return interactiveDesktop() && restore(); },
      [] { return GetTickCount64(); }, [](unsigned ms) { Sleep(ms); });
  return displayOk && windowsOk;
}

bool recoverJournal(const fs::path &file, DWORD expected = 0) {
  Journal journal;
  if (!loadJournal(file, journal))
    return false;
  if (journal.empty() ||
      (expected && expected != journal.header.parent))
    return true;
  if (!interactiveDesktop())
    return false;
  restoreDisplayAndWindows(journal, [&] {
    std::vector<WindowReturn> batch;
    for (auto it = journal.records.rbegin(); it != journal.records.rend(); ++it)
      batch.push_back({*it});
    returnBatch(batch, false, &journal.checking);
    std::set<HWND> done;
    for (const auto &entry : batch)
      if (entry.result.value_or(false))
        done.insert(entry.r.hwnd());
    std::erase_if(journal.records, [&](const Record &r) { return done.contains(r.hwnd()); });
    return journal.records.empty();
  });
  finishReturns(journal);
  journal.header.deadline = 0;
  const bool saved = storeJournal(file, journal);
  return saved && journal.empty();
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
  return VirtualDisplay::adapter(screen);
}
bool WindowLayout::ordinary(const Source &s) {
  HWND h = s.window;
  return h && !s.owner && !s.menu && !s.systemDialog && s.pid != GetCurrentProcessId() &&
         IsWindowVisible(h) && !IsIconic(h) && GetAncestor(h, GA_ROOT) == h &&
         !GetWindow(h, GW_OWNER) &&
         GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(h)) !=
             DPI_AWARENESS_INVALID &&
         !(GetWindowLongPtrW(h, GWL_EXSTYLE) &
           (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) &&
         (GetWindowLongPtrW(h, GWL_STYLE) & (WS_THICKFRAME | WS_CAPTION));
}
bool WindowLayout::eligible(const Source &s) {
  return VirtualDisplay::eligible(s);
}
void WindowLayout::recoverOnStart(const fs::path &directory,
                                  LayoutRecovery &recovery) {
  // The workspace already holds the per-session host mutex. An earlier
  // instance's guard will now defer to us, even if no new peer ever calls.
  const auto file = fs::absolute(directory / L"layout-state.dpapi");
  Journal journal;
  if (!loadJournal(file, journal) || journal.empty())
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
  // The workspace outlives a session. A normal release has no journal.
  // If recovery was deferred (e.g. a display went away), the next session
  // may finish it while this parent PID is still alive. Keep crash coverage
  // until then, without opening the file or blocking an atomic replacement.
  const HANDLE pending[]{completed.get(), other.get()};
  const DWORD result = WaitForMultipleObjects(2, pending, FALSE, INFINITE);
  if (result == WAIT_OBJECT_0) {
    for (;;) {
      if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
          return 0;
      }
      const auto wait = WaitForSingleObject(other.get(), 1000);
      if (wait == WAIT_OBJECT_0)
        break;
      if (wait != WAIT_TIMEOUT)
        return 3;
    }
  } else if (result != WAIT_OBJECT_0 + 1) {
    return 3;
  }
  Journal journal;
  if (!loadJournal(file, journal))
    return 4;
  if (journal.empty() || journal.header.parent != parent)
    return 0;
  const auto until =
      std::min<ULONGLONG>(GetTickCount64() + 120000, journal.header.deadline);
  while (until > GetTickCount64()) {
    Sleep(150);
    Journal status;
    if (!loadJournal(file, status) || status.empty() ||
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
    UINT originalDpi{}, targetDpi{};
    RECT settled{}, work{};
    LayoutExtent source{};
    LayoutArrival arrival{};
    UINT fromDpi{};
  };
  fs::path file;
  Journal journal;
  std::map<HWND, Entry> entries;
  std::set<std::wstring> scopes;
  struct Retry {
    DWORD pid{};
    HWND owner{};
    LayoutFollowRetry timing;
  };
  std::map<HWND, Retry> failed;
  std::map<HWND, DWORD> preexisting;
  std::wstring display, identity;
  HWND previousFront{};
  ULONGLONG frontAt{};
  bool matched{};
  handle done, guard;
  bool available = false, deferred = false, returning = false;

  explicit State(const fs::path &dir)
      : file(fs::absolute(dir / L"layout-state.dpapi")) {
    journal.header.parent = GetCurrentProcessId();
  }
  ~State() {
    if (done)
      SetEvent(done.get()); // A pending journal still protects its contents.
  }
  void retireIdleGuard() {
    if (!done || !journal.empty())
      return;
    SetEvent(done.get());
    done.close();
    guard.close();
  }
  void recoverPrevious() {
    available = recoverJournal(file);
    if (!available)
      std::cout << "layout=previous-journal-pending\n";
  }
  bool save() {
    const bool stored = storeJournal(file, journal);
    retireIdleGuard();
    if (stored)
      return true;
    available = false;
    std::cout << "layout=journal-unavailable\n";
    return false;
  }
  bool checkReturns(HWND userResize = nullptr) {
    const auto size = journal.checking.size();
    const bool changed = ::pollReturns(journal, userResize);
    // A timed-out recheck may already be back in the durable list. Never
    // undo a later explicit resize on disconnect. Active HD originals stay.
    const bool cancelled = userResize && !entries.contains(userResize) &&
        std::erase_if(journal.records, [userResize](const Record &r) {
          if (r.hwnd() != userResize)
            return false;
          if (matches(r))
            RemovePropW(userResize, property);
          return true;
        });
    if (journal.checking.size() != size || cancelled)
      save();
    return changed;
  }
  void drain() {
    if (journal.checking.empty())
      return;
    finishReturns(journal);
    save();
  }
  bool start() {
    return (guard && WaitForSingleObject(guard.get(), 0) == WAIT_TIMEOUT) ||
           startGuard(file, done, guard);
  }
  // A display change can leave XAML unable to answer WM_NULL even
  // though the move has reached the original monitor. Keep the durable
  // record and queue a physical-size correction instead of leaving a
  // half-sized window indefinitely until the next manual Restore All.
  bool resumeHomeReturn(const Record &r, const Entry &entry) {
    HWND h = r.hwnd();
    if (!matches(r) || !entry.originalDpi || IsIconic(h) || IsZoomed(h) ||
        !IsWindowVisible(h) || r.placement.showCmd == SW_SHOWMAXIMIZED ||
        !interactiveDesktop())
      return false;
    const auto home = MonitorFromRect(&r.original, MONITOR_DEFAULTTONULL);
    GUITHREADINFO gui{sizeof(gui)};
    RECT now{};
    if (!home || MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != home ||
        (GetGUIThreadInfo(r.thread, &gui) && gui.hwndMoveSize) ||
        !GetWindowRect(h, &now))
      return false;
    const auto dpi = GetDpiForWindow(h);
    if (!EqualRect(&now, &r.original) && !homeSizeDrift(
            {int(now.right - now.left), int(now.bottom - now.top)},
            {int(r.original.right - r.original.left), int(r.original.bottom - r.original.top)},
            entry.targetDpi, entry.originalDpi))
      return false;
    if (dpi == entry.originalDpi && !EqualRect(&now, &r.original) && !position(r, r.original))
      return false;
    journal.checking.push_back({r, GetTickCount64(),
                                {entry.originalDpi, 60, dpi == entry.originalDpi}});
    return true;
  }
  bool restoreWindows(const std::wstring &app) {
    bool all = true;
    auto &v = journal.records;
    // Owned popups must move first, while the owner still exists.
    for (int child = 1; child >= 0; --child) {
      std::vector<WindowReturn> batch;
      std::set<HWND> done;
      for (const auto &r : v) {
        auto it = entries.find(r.hwnd());
        if (it == entries.end()) {
          if (!matches(r))
            done.insert(r.hwnd());
          else if (!child && app.empty())
            batch.push_back({r});
        } else if ((app.empty() || app == it->second.app) && it->second.child == bool(child))
          batch.push_back({r, it->second.originalDpi});
      }
      returnBatch(batch, false, &journal.checking);
      for (const auto &entry : batch) {
        auto it = entries.find(entry.r.hwnd());
        if (!entry.result.value_or(false) &&
            (it == entries.end() || !resumeHomeReturn(entry.r, it->second))) {
          all = false;
          continue;
        }
        if (it != entries.end())
          entries.erase(it);
        done.insert(entry.r.hwnd());
      }
      std::erase_if(v, [&](const Record &r) { return done.contains(r.hwnd()); });
    }
    return all;
  }
  bool restore(const std::wstring &app) {
    if (!interactiveDesktop())
      return false;
    if (app.empty()) {
      returning = !journal.snapshot || !journal.snapshot->desktop;
      scopes.clear();
    } else
      scopes.erase(app);
    const bool all = app.empty()
        ? restoreDisplayAndWindows(journal, [&] { return restoreWindows(app); })
        : restoreWindows(app);
    if (entries.empty() && !journal.snapshot) {
      display.clear();
      identity.clear();
      failed.clear();
      preexisting.clear();
      matched = false;
      previousFront = nullptr;
    }
    if (save() && all) {
      available = true;
      return true;
    }
    return false;
  }
  void rememberExisting() {
    preexisting.clear();
    EnumWindows([](HWND h, LPARAM data) -> BOOL {
      auto &saved = *reinterpret_cast<std::map<HWND, DWORD> *>(data);
      DWORD pid{};
      if (IsWindowVisible(h) && GetWindowThreadProcessId(h, &pid))
        saved[h] = pid;
      return TRUE;
    }, LPARAM(&preexisting));
  }
  bool existing(const Source &s) const {
    const auto it = preexisting.find(s.window);
    return it != preexisting.end() && it->second == s.pid;
  }
  bool prepare(Source screen, const VirtualDisplay::Request &request, bool desktop = false) {
    auto key = desktop ? VirtualDisplay::desktopIdentity : VirtualDisplay::identity;
    if (!available || !interactiveDesktop() || request.identity.empty() ||
        key(screen) != request.identity)
      return false;
    if (journal.active()) {
      if (desktop)
        return false; // An explicitly retained HD layout owns the snapshot.
      if (!restore({}))
        return false;
      const auto all = displays();
      auto fresh = std::find_if(all.begin(), all.end(), [&](const Source &s) {
        return s.display == screen.display && key(s) == request.identity;
      });
      if (fresh == all.end())
        return false;
      screen = *fresh;
    }
    // Only a second, immediate display mutation needs to wait. Capture and
    // normal standard-mode input continue while the two checks are pending.
    drain();
    if (!available || !journal.empty())
      return false;
    // Remember windows already on the user's virtual screen. Only new
    // descendants of migrated apps should come back with their parent.
    if (!desktop)
      rememberExisting();
    const auto plan = VirtualDisplay::plan(screen, request, desktop);
    if (desktop && !plan)
      return false;
    returning = false;
    identity = request.identity;
    display = screen.display;
    matched = false;
    if (!plan)
      return true; // Identified secondary, driver does not support safe tuning.
    if (!start()) {
      display.clear();
      identity.clear();
      return false;
    }
    journal.snapshot = plan->original;
    if (!save()) {
      journal.snapshot.reset();
      retireIdleGuard();
      identity.clear();
      display.clear();
      return false;
    }
    if (VirtualDisplay::apply(screen, *plan)) {
      matched = desktop || !request.scale || request.scale == plan->percent;
      std::cout << (desktop ? "layout=desktop-matched" : "layout=virtual-configured")
                << " width=" << plan->mode.dmPelsWidth
                << " height=" << plan->mode.dmPelsHeight << " scale=" << plan->percent << "\n";
      return true;
    }
    if (!VirtualDisplay::restore(*journal.snapshot)) {
      available = false;
      return false;
    }
    journal.snapshot.reset();
    if (desktop) {
      identity.clear();
      display.clear();
      save();
      return false;
    }
    return save();
  }
  bool move(const Source &s, const Source &screen, Entry scope, HWND parent = nullptr) {
    auto h = s.window;
    const bool alreadyThere = MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == screen.monitor;
    const bool owned = scope.child;
    if (!available || !h || s.pid == GetCurrentProcessId() || s.menu ||
        !IsWindowVisible(h) || IsIconic(h) || entries.contains(h) ||
        GetAncestor(h, GA_ROOT) != h || GetPropW(h, property) ||
        !responsive(h) || journal.records.size() + journal.checking.size() >= limit ||
        GetWindow(h, GW_OWNER) != s.owner ||
        (!owned && (s.owner || GetAwarenessFromDpiAwarenessContext(
                                   GetWindowDpiAwarenessContext(h)) ==
                                   DPI_AWARENESS_INVALID)) ||
        (!owned && (GetWindowLongPtrW(h, GWL_EXSTYLE) &
                    (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) ||
        (!display.empty() && screen.display != display) ||
        (alreadyThere && (!parent || existing(s))) ||
        (!identity.empty() && identity != VirtualDisplay::identity(screen)))
      return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(screen.monitor, &mi) ||
        (mi.dwFlags & MONITORINFOF_PRIMARY) || IsRectEmpty(&mi.rcWork) || !screen.dpi)
      return false;
    Record r{};
    r.window = ULONG_PTR(h);
    r.thread = GetWindowThreadProcessId(h, &r.pid);
    if (!r.thread || r.pid != s.pid || !GetWindowPlacement(h, &r.placement) ||
        !GetWindowRect(h, &r.original) || IsRectEmpty(&r.original))
      return false;
    GUITHREADINFO gui{sizeof(gui)};
    if (GetGUIThreadInfo(r.thread, &gui) && gui.hwndMoveSize)
      return false;
    scope.originalDpi = GetDpiForWindow(h);
    scope.targetDpi = screen.dpi;
    if (!scope.originalDpi ||
        (scope.originalDpi != s.dpi &&
         GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(h)) ==
             DPI_AWARENESS_PER_MONITOR_AWARE))
      return false;
    // New windows can be born directly on the virtual screen. Give those a
    // normal location on their parent's original display for the return trip.
    if (alreadyThere) {
      auto source = std::find_if(journal.records.begin(), journal.records.end(),
                                [parent](const Record &other) { return other.hwnd() == parent; });
      if (source == journal.records.end() || !matches(*source))
        return false;
      auto dest = MonitorFromRect(&source->original, MONITOR_DEFAULTTOPRIMARY);
      MONITORINFO info{sizeof(info)};
      if (dest == screen.monitor || !GetMonitorInfoW(dest, &info) || IsRectEmpty(&info.rcWork))
        return false;
      const auto &work = info.rcWork;
      const auto from = r.placement.showCmd == SW_SHOWMAXIMIZED && !IsRectEmpty(&r.placement.rcNormalPosition)
                      ? r.placement.rcNormalPosition : r.original;
      UINT dpi = 96;
      for (const auto &m : displays())
        if (m.monitor == dest)
          dpi = m.dpi;
      if (GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(h)) ==
          DPI_AWARENESS_PER_MONITOR_AWARE)
        scope.originalDpi = dpi;
      const auto w = std::clamp<LONG>(MulDiv(from.right - from.left, dpi, screen.dpi),
                                      1, work.right - work.left);
      const auto height = std::clamp<LONG>(MulDiv(from.bottom - from.top, dpi, screen.dpi),
                                           1, work.bottom - work.top);
      const auto &anchor = source->original;
      const LONG x = std::clamp((anchor.left + anchor.right - w) / 2, work.left, work.right - w);
      const LONG y = std::clamp((anchor.top + anchor.bottom - height) / 2, work.top, work.bottom - height);
      r.original = {x, y, x + w, y + height};
      r.placement.rcNormalPosition = r.original;
      r.placement.ptMaxPosition = {-1, -1};
      if (!(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        OffsetRect(&r.placement.rcNormalPosition, info.rcMonitor.left - work.left,
                   info.rcMonitor.top - work.top);
    }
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
    if (!start()) {
      std::cout << "layout=guard-not-ready\n";
      return false;
    }
    if (!SetPropW(h, property, HANDLE(r.marker))) {
      retireIdleGuard();
      std::cout << "layout=marker-denied\n";
      return false;
    }
    journal.records.push_back(r);
    const bool saved = save();
    if (!saved || !matches(r)) {
      if (matches(r))
        RemovePropW(h, property);
      journal.records.pop_back();
      if (saved)
        save(); // The window vanished while the original was being persisted.
      else
        retireIdleGuard();
      return false;
    }
    if (alreadyThere) {
      entries[h] = std::move(scope);
      return true;
    }
    auto original = r.original, target = mi.rcWork;
    if (r.placement.showCmd == SW_SHOWMAXIMIZED &&
        !IsRectEmpty(&r.placement.rcNormalPosition))
      original = r.placement.rcNormalPosition; // extents only, not position
    auto dpi = std::clamp<unsigned>(s.dpi, 48, 960);
    const LayoutExtent area{int(target.right - target.left), int(target.bottom - target.top)};
    const LayoutExtent outer{int(original.right - original.left), int(original.bottom - original.top)};
    auto [w, height] = fitVisibleWindow(outer, area, {}, dpi, screen.dpi);
    LayoutExtent source{int(s.rect.right - s.rect.left), int(s.rect.bottom - s.rect.top)};
    if (owned || source.w > outer.w || source.h > outer.h ||
        outer.w - source.w > 128 || outer.h - source.h > 128)
      source = {};
    int shift = owned ? 0 : int(entries.size() % 5) * 24;
    int x = std::clamp<int>((target.left + target.right - w) / 2 + shift,
                            target.left, target.right - w);
    int y = std::clamp<int>((target.top + target.bottom - height) / 2 + shift,
                            target.top, target.bottom - height);
    if (owned) {
      RECT anchor{};
      if (GetWindowRect(parent ? parent : s.owner, &anchor)) {
        x = std::clamp<int>((anchor.left + anchor.right - w) / 2, target.left,
                            target.right - w);
        y = std::clamp<int>((anchor.top + anchor.bottom - height) / 2,
                            target.top, target.bottom - height);
      }
    }
    RECT destination{x, y, x + w, y + height};
    const bool moved = placeOnDisplay(r, screen.monitor, destination, target,
                                      dpi, screen.dpi, source);
    if (!moved && restored(r, &journal.checking, scope.originalDpi)) {
      journal.records.pop_back();
      save();
      return false;
    }
    if (moved && !IsZoomed(h)) {
      scope.settled = destination;
      scope.source = source;
      scope.work = target;
      scope.arrival.began = GetTickCount64();
      scope.fromDpi = dpi;
    }
    if (moved && GetForegroundWindow() == h) {
      previousFront = h;
      frontAt = GetTickCount64();
    }
    entries[h] = std::move(scope);
    returning = false;
    display = screen.display;
    std::cout << "layout=" << (moved ? "moved" : "restore-pending")
              << " child=" << owned << " fromDpi=" << dpi
              << " toDpi=" << GetDpiForWindow(h) << "\n";
    return moved;
  }
};

// All observers use this immutable snapshot until the worker hands the
// journal back. No HWND or app name is added to the wire protocol.
struct WindowLayout::Change {
  std::wstring display;
  std::set<HWND> windows;
  std::map<std::wstring, std::wstring> apps;
  bool matched{};
  LayoutOperation work;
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
  if (pending) {
    pending->work.finish();
    pending.reset();
  }
  if (state->journal.empty())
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
            pending->drain();
            std::cout << "layout=delayed-recovery ok=" << ok << "\n";
          } catch (...) {
            std::cout << "layout=delayed-recovery failed\n";
          }
        }))
      return;
  }
  try {
    restore();
    if (state->journal.checking.empty())
      return;
    if (recovery && recovery->schedule(std::chrono::milliseconds(0), [pending = state] {
          try {
            pending->drain();
          } catch (...) {
            std::cout << "layout=recheck-pending\n";
          }
        }))
      return;
    state->drain();
  } catch (...) {
  }
}
std::unique_ptr<WindowLayout::Change> WindowLayout::snapshotChange() const {
  auto change = std::make_unique<Change>();
  change->display = state->display;
  for (const auto &[hwnd, entry] : state->entries) {
    change->windows.insert(hwnd);
    change->apps.try_emplace(entry.app, entry.name);
  }
  return change;
}
bool WindowLayout::startChange(const Source *screen, VirtualDisplay::Request request) {
  if (pending || desktopMode() || (screen && !eligible(*screen)))
    return false;
  auto change = snapshotChange();
  auto target = screen ? std::optional<Source>(*screen) : std::nullopt;
  if (!change->work.start([owner = state, target = std::move(target), request = std::move(request)] {
        if (!interactiveDesktop())
          return false;
        return target ? owner->prepare(*target, request) : owner->restore({});
      }))
    return false;
  pending = std::move(change);
  return true;
}
std::optional<bool> WindowLayout::pollChange() {
  if (!pending || !pending->work.ready())
    return std::nullopt;
  const bool result = pending->work.finish();
  pending.reset();
  return result;
}
bool WindowLayout::returnPending() const {
  return !pending && state->returning && state->journal.active();
}
unsigned WindowLayout::remaining() const {
  return static_cast<unsigned>(pending ? pending->windows.size() : state->journal.records.size());
}
bool WindowLayout::matchDesktop(const Source &screen, const VirtualDisplay::Request &request) {
  return !active() && state->prepare(screen, request, true);
}
bool WindowLayout::desktopMode() const {
  return !pending && state->journal.snapshot && state->journal.snapshot->desktop;
}
bool WindowLayout::matchedDisplay() const {
  return pending ? pending->matched : state->matched && !returnPending();
}
bool WindowLayout::startWindow(const Source &s, const Source *screen,
                               const std::wstring &name) {
  if (pending || desktopMode() || s.app.empty() || !s.window ||
      (screen ? (returnPending() || !eligible(*screen) || s.owner) : !contains(s.window)))
    return false;
  auto change = snapshotChange();
  change->matched = matchedDisplay();
  auto target = screen ? std::optional<Source>(*screen) : std::nullopt;
  if (!change->work.start([owner = state, s, target = std::move(target), name] {
        DWORD pid = 0;
        if (!interactiveDesktop() || !GetWindowThreadProcessId(s.window, &pid) || pid != s.pid)
          return false;
        if (!target)
          return owner->restore(s.app);
        if (!owner->journal.active() && owner->display.empty())
          owner->rememberExisting();
        if (!owner->move(s, *target, {s.app, name, false}))
          return false;
        owner->scopes.insert(s.app);
        return true;
      }))
    return false;
  pending = std::move(change);
  return true;
}
bool WindowLayout::follow(const std::vector<Source> &rows,
                          const std::vector<Source> &screens,
                          const std::set<std::wstring> &excluded,
                          bool allowMoves) {
  if (pending || !active())
    return false;
  auto it = std::find_if(screens.begin(), screens.end(), [&](const auto &s) {
    return s.display == state->display;
  });
  const bool desktop = desktopMode();
  if (it == screens.end() || (state->identity.empty() ? !eligible(*it) :
       state->identity != (desktop ? VirtualDisplay::desktopIdentity(*it) : VirtualDisplay::identity(*it)))) {
    // A disconnected device is not permission to modify the screen that
    // inherited its GDI number. Keep the snapshot for reattach/startup.
    const bool changed = !state->entries.empty() || !state->display.empty();
    if (changed) {
      restore();
      return true;
    }
    return state->journal.snapshot && VirtualDisplay::locate(*state->journal.snapshot) &&
           restore();
  }
  if (desktop)
    return false;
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
      if (!state->journal.snapshot)
        state->display.clear();
      return true;
    }
  }
  for (auto &key : excluded)
    if (state->scopes.contains(key)) {
      restore(key);
      return true;
    }
  const auto front = GetForegroundWindow();
  const auto now = GetTickCount64();
  if (state->entries.contains(front)) {
    state->previousFront = front;
    state->frontAt = now;
  } else if (front && front != state->previousFront &&
             std::none_of(rows.begin(), rows.end(), [front](const Source &s) {
               return s.window == front && (s.systemDialog || s.owner || s.menu);
             })) {
    state->previousFront = nullptr;
  }
  if (!allowMoves || !interactiveDesktop())
    return false;
  std::erase_if(state->failed, [](const auto &p) { return !IsWindow(p.first); });
  std::erase_if(state->preexisting, [](const auto &p) { return !IsWindow(p.first); });
  for (const auto &s : rows) {
    if (!s.window || s.menu || excluded.contains(s.app))
      continue;
    if (auto placed = state->entries.find(s.window); placed != state->entries.end()) {
      auto &item = placed->second;
      if (!item.arrival.began || item.arrival.finished ||
          now - item.arrival.began > 1600 || !state->scopes.contains(item.app))
        continue;
      // Recheck only the initial move. A manual resize always takes priority.
      auto record = std::find_if(v.begin(), v.end(), [&](const Record &r) {
        return r.hwnd() == s.window && r.pid == s.pid;
      });
      GUITHREADINFO gui{sizeof(gui)};
      RECT actual{};
      if (record == v.end() || IsIconic(s.window) || IsZoomed(s.window) ||
          (GetGUIThreadInfo(record->thread, &gui) && gui.hwndMoveSize) ||
          !GetWindowRect(s.window, &actual)) {
        item.arrival.finished = true;
        continue;
      }
      auto &box = item.settled;
      const bool leftTarget = s.display != it->display;
      if (!leftTarget && !item.child && item.source.w && now - item.arrival.began >= 160 &&
          s.dpi == it->dpi &&
          placementNearby({int(actual.right - actual.left), int(actual.bottom - actual.top)},
                          {int(box.right - box.left), int(box.bottom - box.top)})) {
        RECT visible{}, corrected = actual;
        if (SUCCEEDED(DwmGetWindowAttribute(s.window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                             &visible, sizeof(visible))) &&
            EqualRect(&visible, &s.rect) &&
            refitFrame(corrected, item.work, item.source, item.fromDpi, it->dpi, actual, visible)) {
          // Move once for late invisible frame margins. Keep the current
          // centre, and never override a manual resize or application limit.
          item.source = {};
          if (position(*record, corrected)) {
            box = corrected;
            return true;
          }
        }
      }
      const bool drift = !leftTarget && layoutScaleDrift(
          actual.right - actual.left, actual.bottom - actual.top,
          box.right - box.left, box.bottom - box.top, item.fromDpi, it->dpi);
      if ((leftTarget && item.child) || item.arrival.correct(now, drift)) {
        if (leftTarget)
          item.arrival.finished = true;
        if (position(*record, box))
          return true;
      }
      continue;
    }
    if (auto failed = state->failed.find(s.window); failed != state->failed.end()) {
      if (failed->second.pid != s.pid || failed->second.owner != s.owner)
        state->failed.erase(failed);
      else if (!failed->second.timing.allowed(now))
        continue;
    }
    if (s.display == it->display && state->existing(s))
      continue;
    auto owner = state->entries.find(s.owner);
    if (owner == state->entries.end() && s.owner && GetWindow(s.window, GW_OWNER) == s.owner)
      owner = state->entries.find(GetAncestor(s.owner, GA_ROOTOWNER));
    // System choosers can have an invisible Shell owner. Relate just the
    // foreground chooser which replaced a recently focused migrated window.
    if (owner == state->entries.end() && s.systemDialog && front == s.window &&
        !state->existing(s) && now - state->frontAt < 4000)
      owner = state->entries.find(state->previousFront);
    if (owner == state->entries.end() && !s.owner && !s.systemDialog &&
        !state->existing(s) && ordinary(s)) {
      owner = std::find_if(state->entries.begin(), state->entries.end(), [&](const auto &pair) {
        return !pair.second.child && pair.second.app == s.app &&
               sameApplicationProcess(pair.first, s.pid);
      });
    }
    if (owner == state->entries.end() || !state->scopes.contains(owner->second.app) ||
        (owner->second.app != s.app && !s.systemDialog && !activeOwnedDialog(s)))
      continue;
    if (state->move(s, *it, {owner->second.app, owner->second.name, bool(s.owner) || s.systemDialog},
                    owner->first)) {
      state->failed.erase(s.window);
      return true;
    }
    auto &failure = state->failed[s.window];
    failure.pid = s.pid;
    failure.owner = s.owner;
    failure.timing.failed(GetTickCount64());
  }
  return false;
}
bool WindowLayout::restore(std::wstring app) {
  return !pending && ((!active() && state->display.empty()) || state->restore(app));
}
bool WindowLayout::pollReturns() {
  if (pending)
    return false;
  const bool before = returnPending();
  const bool changed = state->checkReturns();
  return changed || before != returnPending();
}
void WindowLayout::userResized(HWND h) {
  if (pending)
    return;
  if (auto it = state->entries.find(h); it != state->entries.end())
    it->second.arrival.finished = true;
  if (h)
    state->checkReturns(h);
}
void WindowLayout::onTransportLoss(unsigned seconds) {
  if (pending || !active() || !seconds || desktopMode() || returnPending())
    return;
  state->journal.header.deadline =
      GetTickCount64() + std::min(seconds, 120u) * 1000;
  state->deferred = state->save();
}
bool WindowLayout::resize(HWND h, int width, int height) const {
  if (pending)
    return false;
  auto record = std::find_if(state->journal.records.begin(), state->journal.records.end(),
                             [h](const Record &r) { return r.hwnd() == h; });
  if (record == state->journal.records.end() || !matches(*record))
    return false;
  if (IsZoomed(h)) {
    if (!ShowWindowAsync(h, SW_SHOWNOACTIVATE))
      return false;
    for (int i = 0; i < 12 && IsZoomed(h); ++i)
      Sleep(10);
  }
  RECT outer{}, visible{};
  if (!matches(*record) || IsZoomed(h) || !GetWindowRect(h, &outer) ||
      FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))))
    return false;
  for (const auto &s : displays()) {
    if (s.display != state->display ||
        MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != s.monitor ||
        (state->identity.empty() ? !eligible(s) : state->identity != VirtualDisplay::identity(s)))
      continue;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(s.monitor, &mi) || IsRectEmpty(&mi.rcWork))
      return false;
    const auto &work = mi.rcWork;
    const LONG w = std::clamp<LONG>(width + (outer.right - outer.left) -
        (visible.right - visible.left), 1, work.right - work.left);
    const LONG tall = std::clamp<LONG>(height + (outer.bottom - outer.top) -
        (visible.bottom - visible.top), 1, work.bottom - work.top);
    const LONG x = std::clamp(outer.left, work.left, work.right - w);
    const LONG y = std::clamp(outer.top, work.top, work.bottom - tall);
    if (auto entry = state->entries.find(h); entry != state->entries.end())
      entry->second.arrival.finished = true;
    return position(*record, {x, y, x + w, y + tall});
  }
  return false;
}
bool WindowLayout::contains(HWND h) const {
  return pending ? pending->windows.contains(h) : state->entries.contains(h);
}
bool WindowLayout::active() const { return pending || state->journal.active(); }
std::map<std::wstring, std::wstring> WindowLayout::movedApps() const {
  if (pending)
    return pending->apps;
  std::map<std::wstring, std::wstring> result;
  for (const auto &[_, entry] : state->entries)
    result.try_emplace(entry.app, entry.name);
  return result;
}
std::wstring WindowLayout::display() const {
  if (pending)
    return pending->display;
  return desktopMode() ? std::wstring{} : state->display;
}
