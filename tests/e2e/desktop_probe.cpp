// Interactive Windows companion. Only its own fixture windows are moved,
// focused, painted or destroyed. No clipboard or global input hook.
#include "DesktopMarker.h"
#include "PanelSample.h"
#include <array>
#include <filesystem>
#include <iostream>
#include <string>
#include <windows.h>
#ifdef ZP_CATALOG_PROBE
#include <shellapi.h>
#endif

static std::array<HWND, 3> windows{};
static std::array<std::string, 3> pending;
static std::wstring title, stopFile;
static RECT primary{}, secondary{}, original{};
static bool dual = false;
static bool layoutTrial = false, comparison = false;
static bool mediaTrial = false, blue = false, still = false;
static bool returnTrial = false;
static bool priorityScroll = false;
static unsigned sampleNumber{};
static int scrollSerial = -1;
// A WM_PAINT contains hundreds of GDI calls. Publish the document and its
// index together; the capture API can observe intermediate GDI batches.
struct ScrollBuffer {
  HDC dc{};
  HBITMAP bitmap{};
  HGDIOBJ prior{};
  int width{}, height{};

  void clear() {
    if (prior)
      SelectObject(dc, prior);
    if (bitmap)
      DeleteObject(bitmap);
    if (dc)
      DeleteDC(dc);
    dc = nullptr;
    bitmap = nullptr;
    prior = nullptr;
  }
  ~ScrollBuffer() { clear(); }
  HDC prepare(HDC source, int w, int h) {
    if (dc && w == width && h == height)
      return dc;
    clear();
    width = w;
    height = h;
    dc = CreateCompatibleDC(source);
    bitmap = CreateCompatibleBitmap(source, w, h);
    if (dc && bitmap)
      prior = SelectObject(dc, bitmap);
    if (!prior)
      clear();
    return dc;
  }
};
static ScrollBuffer scrollBuffer;
static constexpr wchar_t cls[] = L"ZephpaneDesktopProbe";
static BOOL CALLBACK monitor(HMONITOR m, HDC, LPRECT, LPARAM) {
  MONITORINFO info{sizeof(info)};
  if (!GetMonitorInfoW(m, &info))
    return TRUE;
  if (info.dwFlags & MONITORINFOF_PRIMARY)
    primary = info.rcMonitor;
  else if (!dual) {
    secondary = info.rcMonitor;
    dual = true;
  }
  return TRUE;
}
static void position(int i, const char *event) {
  RECT r{};
  auto h = windows[i];
  GetWindowRect(h, &r);
  std::cout << event << "=" << char('A' + i) << " rect=" << r.left << ","
            << r.top << "," << r.right << "," << r.bottom
            << " dpi=" << GetDpiForWindow(h) << "\n";
}
static HWND create(int i, RECT area, HWND parent = nullptr) {
  int x = (area.left + area.right) / 2 - 280;
  int y = (area.top + area.bottom) / 2 - 170;
  if (comparison && !i) {
    x = area.left;
    y = area.top;
  } else if (mediaTrial) {
    x -= 700;
    y -= 360;
  }
  HWND h = CreateWindowExW(0, cls, (i == 2 ? title + L" modal" : title).c_str(),
                           comparison && !i ? WS_POPUP | WS_SYSMENU
                                            : WS_OVERLAPPEDWINDOW,
                           x, y, comparison && !i ? area.right - area.left : 560,
                           comparison && !i ? area.bottom - area.top : 340,
                           parent, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  if (!h)
    return nullptr;
  windows[i] = h;
  SetWindowLongPtrW(h, GWLP_USERDATA, i + 1);
  ShowWindow(h, SW_SHOW);
  SetTimer(h, 1, 240, nullptr);
  UpdateWindow(h);
  position(i, "opened");
  return h;
}
#include "LayoutProbe.h"
static bool veto = false;
static void command(int i, std::string s) {
  // Log only the fixed marker vocabulary, never arbitrary pasted text.
  static const std::string allowed =
      " A0 A1 A5 B0 B1 B5 RET A2 B2 A3 B3 F P C1 D M R X K BAD REC END L S W V XP N O A ";
  if (s.empty() || s.size() > 3 || s.find(' ') != std::string::npos ||
      allowed.find(" " + s + " ") == std::string::npos)
    return;
  std::cout << "window=" << char('A' + i) << " marker=" << s
            << " foreground=" << (GetForegroundWindow() == windows[i])
            << " shift=" << !!(GetAsyncKeyState(VK_SHIFT) & 0x8000)
            << " tick=" << GetTickCount64() << "\n";
  if (comparison && !i && (s == "W" || s == "V")) {
    scrollSerial = s == "W" ? 0 : -1;
    InvalidateRect(windows[0], nullptr, FALSE);
    UpdateWindow(windows[0]);
  }
  if (mediaTrial && i == 0 && (s == "L" || s == "S")) {
    if (s == "L")
      blue = !blue;
    if (s == "S") {
      still = true;
      KillTimer(windows[0], 1);
    }
    InvalidateRect(windows[0], nullptr, FALSE);
    UpdateWindow(windows[0]);
  }
  if (i == 0 && s == "F" && windows[1])
    SetForegroundWindow(windows[1]);
  if (i == 0 && s == "K")
    veto = true;
  if (layoutTrial && i == 0) {
    if (s == "XP")
      layoutProbe::external();
    if (s == "O" || s == "A")
      layoutProbe::picker(s == "A");
    if (s == "N" && !windows[2] && create(2, primary))
      SetWindowTextW(windows[2], (title + L" sibling").c_str());
  }
  if (i == 0 && s == "P" && !windows[2]) {
    EnableWindow(windows[0], FALSE);
    if (!create(2, primary, windows[0]))
      EnableWindow(windows[0], TRUE);
  }
  if ((i == 2 && s == "D") || (i == 1 && s == "X"))
    PostMessageW(windows[i], WM_CLOSE, 0, 0);
  if (i == 0 && dual && (s == "M" || s == "R")) {
    const auto &r = s == "M" ? secondary : original;
    int offset = s == "M" ? 80 : 0;
    SetWindowPos(windows[0], nullptr, r.left + offset, r.top + offset,
                 original.right - original.left, original.bottom - original.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    position(0, s == "M" ? "moved" : "restored");
  }
}
// Draw a moving document plus a complemented index in two bands. Only
// synthetic fixture frames are decoded for this index on the viewer side.
static void drawScroll(HDC dc, RECT r) {
  const int width = r.right, height = r.bottom;
  RECT page{width / 3, 0, width, height};
  FillRect(dc, &page, HBRUSH(GetStockObject(WHITE_BRUSH)));
  SetTextColor(dc, RGB(32, 42, 56));
  SetBkMode(dc, TRANSPARENT);
  for (int y = -(scrollSerial * 17 % 28); y < height; y += 28) {
    auto n = (scrollSerial * 17 + y) / 28;
    auto line = std::to_wstring(1001 + n) +
                L"    Zephpane   Sample document   QA   0123456789   AaBbCcDd";
    for (int x = page.left + 12; x < width - 270; x += 520)
      TextOutW(dc, x, y, line.c_str(), int(line.size()));
  }
  int code = 0x100 | scrollSerial;
  for (int j = 0; j < 10; ++j) {
    int x = width * (16 + j) / 32;
    for (int k = 0; k < 2; ++k) {
      int y = height * (k ? 5 : 3) / 8;
      RECT bit{x - 14, y - 14, x + 14, y + 14};
      bool black = ((code >> j) & 1) != k;
      FillRect(dc, &bit, HBRUSH(GetStockObject(black ? BLACK_BRUSH : WHITE_BRUSH)));
    }
  }
}
static LRESULT CALLBACK handle(HWND h, UINT msg, WPARAM w, LPARAM l) {
  int i = int(GetWindowLongPtrW(h, GWLP_USERDATA)) - 1;
  if (i < 0 || i > 2)
    return DefWindowProcW(h, msg, w, l);
  if (msg == WM_TIMER) {
    if (layoutTrial && !i)
      layoutProbe::tick();
    RECT indicator{12, 50, 72, 110};
    InvalidateRect(h, &indicator, FALSE);
    return 0;
  }
  if (layoutTrial && msg == WM_SYSCOMMAND && !i &&
      ((w & 0xfff0) == SC_MAXIMIZE || (w & 0xfff0) == SC_RESTORE))
    std::cout << "system=" << ((w & 0xfff0) == SC_MAXIMIZE ? "maximize" : "restore")
              << " in-picker=" << !layoutProbe::dialog.empty()
              << " enabled=" << !!IsWindowEnabled(h) << "\n";
  if (msg == WM_CLOSE && i == 0 && veto) {
    veto = false;
    SetWindowTextW(h, (title + L" saved").c_str());
    std::cout << "close-veto=A\n";
    return 0;
  }
  if (msg == WM_PAINT) {
    PAINTSTRUCT p;
    auto output = BeginPaint(h, &p);
    RECT r;
    GetClientRect(h, &r);
    HDC dc = output;
    if (comparison && !i && scrollSerial >= 0) {
      dc = scrollBuffer.prepare(output, r.right, r.bottom);
      if (!dc) {
        EndPaint(h, &p);
        PostQuitMessage(5);
        return 0;
      }
    }
    auto brush =
        CreateSolidBrush(i == 0   ? (blue ? RGB(26, 66, 222) : RGB(22, 210, 52))
                         : i == 1 ? RGB(35, 55, 220)
                                  : RGB(245, 185, 35));
    FillRect(dc, &r, brush);
    DeleteObject(brush);
    RECT indicator{12, 50, 72, 110};
    FillRect(dc, &indicator,
             HBRUSH(GetStockObject(GetTickCount64() / 240 % 2 ? BLACK_BRUSH
                                                              : WHITE_BRUSH)));
    if (mediaTrial) {
      for (int x = 50; x < r.right - 190; x += 187) {
        TextOutW(dc, x, 130, L"Zephpane 12345", 14);
        TextOutW(dc, x, 167, L"ClearType Aa Ww", 15);
      }
      if (still)
        TextOutW(dc, 25, 208, L"Stopped", 7);
    }
    if (comparison && !i) {
      if (scrollSerial >= 0)
        drawScroll(dc, r);
      if (returnTrial) {
        for (int bit = 0; bit < 25; ++bit) {
          const int x = deskMarker::column(r.right, bit);
          const int y = deskMarker::row(r.bottom, bit);
          const int dx = r.right / 160, dy = r.bottom / 110;
          RECT square{x - dx, y - dy, x + dx, y + dy};
          auto ink = deskMarker::light(sampleNumber, bit, blue) ? WHITE_BRUSH : BLACK_BRUSH;
          FillRect(dc, &square, HBRUSH(GetStockObject(ink)));
        }
      }
      const std::wstring stop = L"Zephpane display test   /   Esc to close";
      TextOutW(dc, 180, 18, stop.c_str(), int(stop.size()));
    }
    std::wstring label = L"Zephpane QA  ";
    label += wchar_t('A' + i);
    TextOutW(dc, 12, 18, label.c_str(), int(label.size()));
    if (dc != output && !BitBlt(output, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY))
      PostQuitMessage(6);
    EndPaint(h, &p);
    return 0;
  }
  if (returnTrial && !i && msg == WM_LBUTTONUP) {
    RECT r{};
    GetClientRect(h, &r);
    if (GetForegroundWindow() == h &&
        abs(int(LOWORD(l)) - deskMarker::column(r.right, deskMarker::center)) <= 3 &&
        abs(int(HIWORD(l)) - deskMarker::row(r.bottom, deskMarker::center)) <= 3) {
      blue = !blue;
      std::cout << "window=A marker=CLICK foreground=1 shift="
                << !!(GetAsyncKeyState(VK_SHIFT) & 0x8000)
                << " tick=" << GetTickCount64() << "\n";
      InvalidateRect(h, nullptr, FALSE);
      UpdateWindow(h);
    }
  }
  if (priorityScroll && (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)) {
    // Count only wheel messages reaching this fixture, not global input.
    std::cout << "priority-wheel=" << char('A' + i)
              << " horizontal=" << (msg == WM_MOUSEHWHEEL)
              << " delta=" << GET_WHEEL_DELTA_WPARAM(w)
              << " ctrl=" << !!(GET_KEYSTATE_WPARAM(w) & MK_CONTROL)
              << " foreground=" << (GetForegroundWindow() == h)
              << " tick=" << GetTickCount64() << "\n";
    return 0;
  }
  if (comparison && msg == WM_MOUSEWHEEL) {
    const int delta = GET_WHEEL_DELTA_WPARAM(w);
    const bool active = GetForegroundWindow() == h;
    // Count displacement, not messages. A wheel notification can carry
    // several detents. Do not hide direction, focus or overflow errors.
    const int steps = -delta / WHEEL_DELTA;
    if (i || !active || scrollSerial < 0 || steps <= 0 ||
        delta % WHEEL_DELTA || scrollSerial + steps > 255) {
      std::cout << "unexpected-wheel window=" << char('A' + i)
                << " foreground=" << active << " delta=" << delta << "\n";
      return 0;
    }
    scrollSerial += steps;
    std::cout << "wheel=" << scrollSerial << " delta=" << delta
              << " tick=" << GetTickCount64() << "\n";
    InvalidateRect(h, nullptr, FALSE);
    UpdateWindow(h);
    return 0;
  }
  if (comparison && msg == WM_KEYDOWN && w == VK_ESCAPE) {
    PostQuitMessage(0);
    return 0;
  }
  // Only the known test modifier in this foreground window. Observe a
  // physical press interval independently of the host's priority timer.
  if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && w == VK_SHIFT &&
      GetForegroundWindow() == h &&
      (msg == WM_KEYUP || !(l & (1L << 30))))
    std::cout << "modifier=" << char('A' + i) << " held=" << (msg == WM_KEYDOWN)
              << " tick=" << GetTickCount64() << "\n";
  if (msg == WM_CHAR) {
    auto &s = pending[i];
    if (w == ';') {
      command(i, s);
      s.clear();
    } else if (s.size() < 4)
      s += w < 128 ? char(w) : '?';
    return 0;
  }
#ifdef ZP_CATALOG_PROBE
  if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
    std::cout << "sample-" << (msg == WM_SETFOCUS ? "entered" : "left")
              << "=" << char('A' + i) << " foreground=" << (GetForegroundWindow() == h)
              << " tick=" << GetTickCount64() << "\n";
#endif
  if (msg == WM_LBUTTONDOWN || msg == WM_SETFOCUS)
    std::cout << (msg == WM_SETFOCUS ? "focus=" : "down=") << char('A' + i)
              << " tick=" << GetTickCount64() << "\n";
  if (msg == WM_LBUTTONUP)
    std::cout << "up=" << char('A' + i) << " tick=" << GetTickCount64() << "\n";
  if (msg == WM_DESTROY) {
    windows[i] = nullptr;
    std::cout << "destroyed=" << char('A' + i) << "\n";
    if (i == 2 && windows[0])
      EnableWindow(windows[0], TRUE);
    if (!windows[0] && !windows[1])
      PostQuitMessage(0);
  }
  return DefWindowProcW(h, msg, w, l);
}
static int runProbe(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const bool layoutCatalog = argc == 3 && !wcscmp(argv[2], L"--layout-catalog");
  layoutTrial = layoutCatalog || (argc == 3 && !wcscmp(argv[2], L"--layout"));
  const bool popup = argc == 3 && !wcscmp(argv[2], L"--owned");
  const bool workday = argc == 3 && !wcscmp(argv[2], L"--compare-workday");
  const bool catalog = argc == 3 && !wcscmp(argv[2], L"--compare-catalog");
  const bool soak = catalog || workday || (argc == 3 && !wcscmp(argv[2], L"--compare-soak"));
  const bool longRun = soak || (argc == 3 && !wcscmp(argv[2], L"--compare-long"));
  priorityScroll = argc == 3 && !wcscmp(argv[2], L"--priority-scroll");
  returnTrial = argc == 3 && !wcscmp(argv[2], L"--compare-return");
  comparison = returnTrial || longRun || (argc == 3 && !wcscmp(argv[2], L"--compare"));
  mediaTrial = comparison || (argc == 3 && !wcscmp(argv[2], L"--media"));
  if ((argc != 2 && !popup && !layoutTrial && !mediaTrial && !priorityScroll) ||
      wcslen(argv[1]) < 6 ||
      wcslen(argv[1]) > 24 ||
      wcsspn(argv[1], L"0123456789abcdef") != wcslen(argv[1]))
    return 2;
  title = std::wstring(L"Zephpane QA ") + argv[1];
  if (returnTrial) {
    if (wcslen(argv[1]) != 6)
      return 2;
    sampleNumber = std::stoul(argv[1], nullptr, 16);
    if (!deskMarker::usable(sampleNumber))
      return 2;
  }
  stopFile = std::wstring(L"stop-") + argv[1] + L".txt";
  if (catalog || layoutCatalog) {
    // Launched like an ordinary test application from the Windows catalog.
    // Accept only the matching QA executable and create a fresh sibling
    // trace. Never accept a command, output path or redirection from a peer.
    wchar_t path[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
      return 2;
    const std::filesystem::path image(path);
    if (image.filename() != std::wstring(L"ZephpaneSample-") + argv[1] + L".exe")
      return 2;
    const auto folder = image.parent_path();
    stopFile = (folder / stopFile).wstring();
    const auto trace = folder / (std::wstring(L"probe-") + argv[1] + L".log");
    FILE *log{};
    if (GetFileAttributesW(stopFile.c_str()) != INVALID_FILE_ATTRIBUTES ||
        _wfreopen_s(&log, trace.c_str(), L"wx", stdout))
      return 2;
    std::cout.clear();
  }
  std::cout << std::unitbuf;
  if (returnTrial)
    std::cout << "return-sample=" << sampleNumber << "\n";
  if (priorityScroll)
    std::cout << "priority-scroll=armed\n";
  EnumDisplayMonitors(nullptr, nullptr, monitor, 0);
  WNDCLASSW wc{};
  wc.lpfnWndProc = handle;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = cls;
  if (!RegisterClassW(&wc) || IsRectEmpty(&primary))
    return 3;
  HWND sample{};
  HBRUSH brush{};
  if (layoutTrial) {
    brush = CreateSolidBrush(RGB(216, 31, 226));
    WNDCLASSW sw{};
    sw.hInstance = wc.hInstance;
    sw.lpszClassName = L"ZephpanePanelSample";
    sw.hbrBackground = brush;
    sw.lpfnWndProc = DefWindowProcW;
    if (!RegisterClassW(&sw))
      return 6;
    sample =
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, sw.lpszClassName,
                        L"", WS_POPUP, (primary.left + primary.right) / 2 - 195,
                        primary.top, 390, 190, nullptr, nullptr, wc.hInstance,
                        nullptr);
    if (!sample)
      return 7;
    ShowWindow(sample, SW_SHOWNOACTIVATE);
    UpdateWindow(sample);
  }
  if (popup) {
    HWND owner = layoutProbe::probeOwner();
    if (!owner || !create(2, primary, owner))
      return 8;
    SetWindowTextW(windows[2], (title + L" external").c_str());
  } else {
    if (dual && (comparison || !mediaTrial) && !create(1, secondary))
      return 4;
    if (!create(0, primary))
      return 5;
    GetWindowRect(windows[0], &original);
  }
  int priorShift = -1;
  bool covered = false;
  std::array<RECT, 3> previous{};
  // Long runs are opt-in and retain the stop file and Escape key.
  const int minutes = popup ? 1 : workday ? 495 : soak ? 190 : longRun ? 35 : 15;
  const auto deadline = GetTickCount64() + minutes * 60'000ULL;
  std::cout << "probe-minutes=" << minutes << "\n";
  while (GetTickCount64() < deadline &&
         GetFileAttributesW(stopFile.c_str()) == INVALID_FILE_ATTRIBUTES) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT)
        return 0;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    int shift = !!(GetAsyncKeyState(VK_SHIFT) & 0x8000);
    if (priorShift != shift)
      std::cout << "shift-state=" << (priorShift = shift) << "\n";
    if (layoutTrial) {
      if (!covered) {
        const auto h = FindWindowW(L"ZephpaneSharing", L"Zephpane");
        RECT bounds{};
        if (h && IsWindowVisible(h) && GetWindowRect(h, &bounds) &&
            bounds.bottom > primary.top + panelSample::rows.back()) {
          auto hits = [&](int dx, int y) {
            POINT point{(primary.left + primary.right) / 2 + dx,
                        primary.top + y};
            return GetAncestor(WindowFromPoint(point), GA_ROOT) == h;
          };
          int n = 0;
          for (int y : panelSample::rows)
            for (int dx : panelSample::offsets)
              n += hits(dx, y);
          if (n == 16 && hits(panelSample::target, panelSample::targetY)) {
            std::cout << "panel-hit=16/16 target=1 rect=" << bounds.left << ","
                      << bounds.top << "," << bounds.right << "," << bounds.bottom
                      << "\n";
            covered = true;
          }
        }
      }
      for (int i = 0; i < 3; ++i) {
        RECT rect{};
        if (windows[i] && GetWindowRect(windows[i], &rect) &&
            !EqualRect(&previous[i], &rect)) {
          previous[i] = rect;
          position(i, "observed");
        }
      }
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
  }
  for (auto h : windows)
    if (h)
      DestroyWindow(h);
  if (sample)
    DestroyWindow(sample);
  if (brush)
    DeleteObject(brush);
  return 0;
}

#ifdef ZP_CATALOG_PROBE
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv)
    return 2;
  // The layout child also checks the owning process image and test title.
  const bool catalog = argc == 3 &&
      (!wcscmp(argv[2], L"--compare-catalog") || !wcscmp(argv[2], L"--layout-catalog") ||
       (!wcscmp(argv[2], L"--owned") &&
        std::filesystem::path(layoutProbe::module()).filename() ==
            std::wstring(L"ZephpaneSample-") + argv[1] + L".exe"));
  const auto code = catalog ? runProbe(argc, argv) : 2;
  LocalFree(argv);
  return code;
}
#else
int wmain(int argc, wchar_t **argv) { return runProbe(argc, argv); }
#endif
