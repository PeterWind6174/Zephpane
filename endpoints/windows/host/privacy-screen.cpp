#include "privacy-screen.h"
#include "virtual-display.h"
#include <algorithm>
#include <dwmapi.h>
#include <future>
#include <utility>
#include <vector>

namespace {
constexpr wchar_t className[] = L"Zephpane.PrivacyScreen";
constexpr int exitKey = 0x505;
LRESULT CALLBACK curtain(HWND window, UINT msg, WPARAM w, LPARAM l) {
  switch (msg) {
  case WM_PAINT: {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window, &paint);
    RECT rect{};
    GetClientRect(window, &rect);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    const int pad = MulDiv(22, GetDpiForWindow(window), 96);
    InflateRect(&rect, -pad, -pad);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(85, 85, 85));
    const auto previous = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    const auto hint = GetWindowLongPtrW(window, GWLP_USERDATA)
        ? L"Zephpane  隐私屏已开启   ·   Ctrl + Alt + P 退出"
        : L"Zephpane  隐私屏已开启   ·   在 Mac 上再次点击隐私屏关闭";
    DrawTextW(dc, hint, -1,
              &rect, DT_BOTTOM | DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, previous);
    EndPaint(window, &paint);
    return 0;
  }
  case WM_NCHITTEST: return HTTRANSPARENT;
  case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
  case WM_CLOSE:
  case WM_DISPLAYCHANGE:
  case WM_ENDSESSION:
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(window, msg, w, l);
}
bool supported() {
  // Before 19041 the same affinity flag can turn the capture black.
  wchar_t build[32]{};
  DWORD length = sizeof(build);
  BOOL dwm{};
  return RegGetValueW(HKEY_LOCAL_MACHINE,
             L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber",
             RRF_RT_REG_SZ, nullptr, build, &length) == ERROR_SUCCESS &&
         wcstoul(build, nullptr, 10) >= 19041 && SUCCEEDED(DwmIsCompositionEnabled(&dwm)) && dwm;
}
struct Curtains {
  std::vector<HWND> windows;
  bool registered{};
  static bool excluded(HWND h) {
    DWORD affinity{};
    return GetWindowDisplayAffinity(h, &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE;
  }
  ~Curtains() {
    for (auto it = windows.rbegin(); it != windows.rend(); ++it)
      DestroyWindow(*it);
    if (registered)
      UnregisterHotKey(nullptr, exitKey);
  }
  PrivacyScreen::Result show() {
    using Result = PrivacyScreen::Result;
    if (!interactiveDesktop() || !supported())
      return Result::Unsupported;
    // Optional convenience only. A shortcut owned by another application
    // must not prevent the user from toggling the curtain with the mouse.
    registered = RegisterHotKey(nullptr, exitKey, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'P');
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = curtain;
    wc.lpszClassName = className;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return Result::Failed;
    const auto outputs = displays();
    windows.reserve(outputs.size());
    for (const auto &s : outputs) {
      if (VirtualDisplay::virtualOutput(s))
        continue;
      const auto &b = s.rect;
      auto h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                                   WS_EX_LAYERED | WS_EX_TRANSPARENT,
                               className, L"Zephpane · 隐私屏", WS_POPUP | WS_DISABLED,
                               b.left, b.top, b.right - b.left, b.bottom - b.top,
                               nullptr, nullptr, wc.hInstance, nullptr);
      if (!h)
        return Result::Failed;
      windows.push_back(h);
      SetWindowLongPtrW(h, GWLP_USERDATA, registered ? 1 : 0);
      // Give the compositor a real surface before reading its affinity.
      // It stays completely transparent while we check every output.
      if (!SetLayeredWindowAttributes(h, 0, 0, LWA_ALPHA) ||
          !SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE |
                        SWP_NOSIZE | SWP_SHOWWINDOW) || !IsWindowVisible(h))
        return Result::Failed;
      if (!SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE) || !excluded(h)) {
        // A fresh layered window may not be composed until the next refresh.
        if (!interactiveDesktop() || FAILED(DwmFlush()) ||
            !SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE) || !excluded(h))
          return Result::Unsupported;
      }
    }
    if (windows.empty())
      return Result::NoScreen;
    // Cover only after capture exclusion has succeeded on every output.
    if (!interactiveDesktop())
      return Result::Failed;
    for (auto h : windows) {
      if (!interactiveDesktop() || !SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA) ||
          !IsWindowVisible(h) || !excluded(h))
        return Result::Failed;
      UpdateWindow(h);
    }
    return Result::Started;
  }
  void run(HANDLE stop, const std::atomic<uint64_t> &renewed) {
    auto nextCheck = GetTickCount64() + 350;
    for (;;) {
      const auto last = renewed.load();
      const auto now = GetTickCount64();
      if (!PrivacyScreen::validLease(interactiveDesktop(), last, now))
        return;
      if (now >= nextCheck) {
        nextCheck = now + 350;
        // Leave the z-order alone while only other curtains are above us.
        // Newly opened topmost windows must not expose local content.
        for (auto h : windows) {
          if (!IsWindowVisible(h) || !excluded(h))
            return;
          auto above = GetWindow(h, GW_HWNDPREV);
          for (size_t i = 0; above && i < windows.size() &&
               std::find(windows.begin(), windows.end(), above) != windows.end(); ++i)
            above = GetWindow(above, GW_HWNDPREV);
          if (above && !SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
                                      SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE))
            return;
        }
      }
      auto wait = MsgWaitForMultipleObjectsEx(1, &stop, 40, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED)
        return;
      MSG msg{};
      for (int i = 0; i < 32 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
        if (msg.message == WM_QUIT || (msg.message == WM_HOTKEY && msg.wParam == exitKey))
          return;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }
  }
};
} // namespace

PrivacyScreen::~PrivacyScreen() { stop(); }
void PrivacyScreen::stop() {
  if (stopEvent)
    SetEvent(stopEvent);
  if (thread.joinable())
    thread.join();
  if (stopEvent)
    CloseHandle(std::exchange(stopEvent, nullptr));
  visible = false;
}
PrivacyScreen::Result PrivacyScreen::start() {
  stop();
  stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!stopEvent)
    return Result::Failed;
  Result result = Result::Failed;
  try {
    std::promise<Result> promise;
    auto ready = promise.get_future();
    renewed = GetTickCount64();
    thread = std::thread([this, signal = std::move(promise)]() mutable {
      try {
        Curtains masks;
        const auto state = masks.show();
        shortcut = masks.registered;
        visible = state == Result::Started;
        signal.set_value(state);
        if (visible.load())
          masks.run(stopEvent, renewed);
      } catch (...) {
        // Broken promise also returns control to the caller on startup failure.
      }
      visible = false;
    });
    result = ready.get();
  } catch (...) {
    result = Result::Failed;
  }
  if (result != Result::Started)
    stop();
  return result;
}
bool PrivacyScreen::poll(bool authorized) {
  if (!pending())
    return false;
  if (!authorized || !active()) {
    stop();
    return true;
  }
  renewed = GetTickCount64();
  return false;
}
