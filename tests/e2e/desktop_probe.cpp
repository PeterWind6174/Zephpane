// Interactive Windows companion. Only the three windows created here are
// moved, focused, painted or destroyed. No clipboard or global input hook.
#include <array>
#include <iostream>
#include <string>
#include <windows.h>

static std::array<HWND, 3> windows{};
static std::array<std::string, 3> pending;
static std::wstring title, stopFile;
static RECT primary{}, secondary{}, original{};
static bool dual = false;
static bool layoutTrial = false, comparison = false;
static bool mediaTrial = false, blue = false, still = false;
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
static bool veto = false;
static void command(int i, std::string s) {
  // Log only the fixed marker vocabulary, never arbitrary pasted text.
  static const std::string allowed =
      " A0 A1 A5 B0 B1 B5 RET A2 B2 A3 B3 F P C1 D M R X K BAD REC END L S ";
  if (s.empty() || s.size() > 3 || s.find(' ') != std::string::npos ||
      allowed.find(" " + s + " ") == std::string::npos)
    return;
  std::cout << "window=" << char('A' + i) << " marker=" << s
            << " foreground=" << (GetForegroundWindow() == windows[i])
            << " shift=" << !!(GetAsyncKeyState(VK_SHIFT) & 0x8000)
            << " tick=" << GetTickCount64() << "\n";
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
static LRESULT CALLBACK handle(HWND h, UINT msg, WPARAM w, LPARAM l) {
  int i = int(GetWindowLongPtrW(h, GWLP_USERDATA)) - 1;
  if (i < 0 || i > 2)
    return DefWindowProcW(h, msg, w, l);
  if (msg == WM_TIMER) {
    RECT indicator{12, 50, 72, 110};
    InvalidateRect(h, &indicator, FALSE);
    return 0;
  }
  if (msg == WM_CLOSE && i == 0 && veto) {
    veto = false;
    SetWindowTextW(h, (title + L" saved").c_str());
    std::cout << "close-veto=A\n";
    return 0;
  }
  if (msg == WM_PAINT) {
    PAINTSTRUCT p;
    auto dc = BeginPaint(h, &p);
    RECT r;
    GetClientRect(h, &r);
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
      const std::wstring stop = L"Zephpane display test   /   Esc to close";
      TextOutW(dc, 180, 18, stop.c_str(), int(stop.size()));
    }
    std::wstring label = L"Zephpane QA  ";
    label += wchar_t('A' + i);
    TextOutW(dc, 12, 18, label.c_str(), int(label.size()));
    EndPaint(h, &p);
    return 0;
  }
  if (comparison && msg == WM_KEYDOWN && w == VK_ESCAPE) {
    PostQuitMessage(0);
    return 0;
  }
  if (msg == WM_CHAR) {
    auto &s = pending[i];
    if (w == ';') {
      command(i, s);
      s.clear();
    } else if (s.size() < 4)
      s += w < 128 ? char(w) : '?';
    return 0;
  }
  if (msg == WM_LBUTTONDOWN || msg == WM_SETFOCUS)
    std::cout << (msg == WM_SETFOCUS ? "focus=" : "down=") << char('A' + i)
              << " tick=" << GetTickCount64() << "\n";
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
int wmain(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  layoutTrial = argc == 3 && !wcscmp(argv[2], L"--layout");
  comparison = argc == 3 && !wcscmp(argv[2], L"--compare");
  mediaTrial = comparison || (argc == 3 && !wcscmp(argv[2], L"--media"));
  if ((argc != 2 && !layoutTrial && !mediaTrial) || wcslen(argv[1]) < 6 ||
      wcslen(argv[1]) > 24 ||
      wcsspn(argv[1], L"0123456789abcdef") != wcslen(argv[1]))
    return 2;
  title = std::wstring(L"Zephpane QA ") + argv[1];
  stopFile = std::wstring(L"stop-") + argv[1] + L".txt";
  std::cout << std::unitbuf;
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
                        L"", WS_POPUP, primary.right - 390, primary.top, 390,
                        185, nullptr, nullptr, wc.hInstance, nullptr);
    if (!sample)
      return 7;
    ShowWindow(sample, SW_SHOWNOACTIVATE);
    UpdateWindow(sample);
  }
  if (dual && (comparison || !mediaTrial) && !create(1, secondary))
    return 4;
  if (!create(0, primary))
    return 5;
  GetWindowRect(windows[0], &original);
  int priorShift = -1;
  std::array<RECT, 3> previous{};
  auto deadline = GetTickCount64() + 900000;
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
