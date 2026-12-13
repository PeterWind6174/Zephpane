// Interactive, disposable companion for ZP_TEST_CASE=clicks. Observe only
// this process's native controls. "Save" and "Discard" do not access files.
#include <windows.h>

#include <array>
#include <commctrl.h>
#include <dwmapi.h>
#include <iostream>
#include <string>

namespace {
constexpr wchar_t windowType[] = L"ZephpaneClickProbe";
constexpr wchar_t dragType[] = L"ZephpaneClickCaption";
enum Item : int { Tab = 1, Cancel, Save, Discard };
constexpr std::array<int, 6> order{Tab, Cancel, Tab, Save, Tab, Discard};
std::wstring label;
HWND document{}, other{}, prompt{}, edit{};
std::array<HWND, 5> controls{};
RECT initial{};
size_t actions{};
unsigned stage{};
bool armed{}, failed{}, typed{};
ULONGLONG completed{};

void fail(const char *code) {
  if (!failed)
    std::cout << "click_probe=failed reason=" << code << " actions=" << actions
              << "\n";
  failed = true;
}
bool stable() {
  RECT rect{};
  return document && GetWindowRect(document, &rect) &&
         EqualRect(&rect, &initial);
}
void observe(HWND child, unsigned step) {
  const int id = GetDlgCtrlID(child);
  if (!armed || stage != step || actions >= order.size() ||
      id != order[actions] || controls[id] != child || !stable() ||
      GetForegroundWindow() != GetAncestor(child, GA_ROOT)) {
    fail("unexpected-edge");
    return;
  }
  ++stage;
  std::cout << "click_probe=edge control=" << id << " step=" << step
            << " ordinal=" << actions + 1 << " tick=" << GetTickCount64()
            << "\n";
}
LRESULT CALLBACK button(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR,
                        DWORD_PTR) {
  if (msg == WM_LBUTTONDOWN)
    observe(h, 0);
  if (msg == WM_LBUTTONUP)
    observe(h, 1);
  if (msg == WM_LBUTTONDBLCLK)
    fail("double-click");
  return DefSubclassProc(h, msg, w, l);
}
LRESULT CALLBACK drag(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_NCHITTEST)
    return HTCAPTION;
  if (msg == WM_LBUTTONDOWN || msg == WM_NCLBUTTONDOWN) {
    fail("remote-caption");
    return 0;
  }
  if (msg == WM_PAINT) {
    PAINTSTRUCT ps{};
    auto dc = BeginPaint(h, &ps);
    RECT rect{};
    GetClientRect(h, &rect);
    DrawTextW(dc, L"Drag here", -1, &rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    EndPaint(h, &ps);
    return 0;
  }
  return DefWindowProcW(h, msg, w, l);
}
// Bounds follow the same DWM frame as the captured source. The fixture
// never searches for screen coordinates in other windows.
HWND add(HWND host, const wchar_t *kind, const wchar_t *text, int id,
         int percentX, int percentY, int width) {
  RECT r{};
  if (FAILED(DwmGetWindowAttribute(host, DWMWA_EXTENDED_FRAME_BOUNDS, &r,
                                   sizeof r)))
    return nullptr;
  POINT p{r.left + (r.right - r.left) * percentX / 100,
          r.top + (r.bottom - r.top) * percentY / 100};
  if (!ScreenToClient(host, &p) || p.y < 25 || p.x < width / 2)
    return nullptr;
  auto item =
      CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                      p.x - width / 2, p.y - 24, width, 48, host,
                      HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
  if (!item || (id && !SetWindowSubclass(item, button, 1, 0)))
    return nullptr;
  SendMessageW(item, WM_SETFONT, WPARAM(GetStockObject(DEFAULT_GUI_FONT)),
               TRUE);
  if (id)
    controls[id] = item;
  return item;
}
HWND openWindow(const std::wstring &name, HWND owner = nullptr, int shift = 0) {
  auto h = CreateWindowExW(0, windowType, name.c_str(), WS_CAPTION | WS_SYSMENU,
                           initial.left + shift, initial.top + shift, 640, 380,
                           owner, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (h) {
    ShowWindow(h, SW_SHOWNORMAL);
    UpdateWindow(h);
  }
  return h;
}
void clicked(HWND parent, HWND child) {
  if (!child || GetParent(child) != parent) {
    fail("unexpected-control");
    return;
  }
  observe(child, 2);
  if (failed)
    return;
  ++actions;
  stage = 0;
  if (parent == document) {
    if (!typed || prompt) {
      fail("edit-before-close");
      return;
    }
    EnableWindow(document, FALSE);
    prompt = openWindow(label + L" prompt", document, 24);
    if (!prompt || !add(prompt, L"BUTTON", L"Cancel", Cancel, 20, 65, 136) ||
        !add(prompt, L"BUTTON", L"Save sample", Save, 50, 65, 136) ||
        !add(prompt, L"BUTTON", L"Discard sample", Discard, 80, 65, 136)) {
      fail("prompt");
      return;
    }
    SetActiveWindow(prompt);
    return;
  }
  if (parent != prompt) {
    fail("unexpected-dialog");
    return;
  }
  EnableWindow(document, TRUE);
  DestroyWindow(prompt);
  prompt = nullptr;
  for (int i = Cancel; i <= Discard; ++i)
    controls[i] = nullptr;
  SetActiveWindow(document);
  SetFocus(edit);
  SetWindowTextW(document,
                 (label + L" click " + std::to_wstring(actions / 2)).c_str());
  if (actions == order.size())
    completed = GetTickCount64();
}
LRESULT CALLBACK dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (armed && h == document && (msg == WM_MOVE || msg == WM_SIZE) && !stable())
    fail("document-moved");
  if (msg == WM_SETFOCUS && h == document && edit && IsWindowEnabled(h))
    SetFocus(edit);
  if (msg == WM_COMMAND && l) {
    if (h == document && HWND(l) == edit && HIWORD(w) == EN_CHANGE) {
      // Only recognize a synthetic marker in our own empty edit control.
      wchar_t buf[8]{};
      typed = GetWindowTextW(edit, buf, 8) == 3 && wcscmp(buf, L"A2;") == 0;
      if (typed && !actions)
        SetWindowTextW(h, (label + L" typed").c_str());
    } else if (HIWORD(w) == BN_CLICKED) {
      clicked(h, HWND(l));
    }
  }
  if (msg == WM_CLOSE) {
    fail("closed");
    return 0;
  }
  return DefWindowProcW(h, msg, w, l);
}
} // namespace

int wmain(int argc, wchar_t **argv) {
  if (argc != 2 || wcslen(argv[1]) < 6 || wcslen(argv[1]) > 24 ||
      wcsspn(argv[1], L"0123456789abcdef") != wcslen(argv[1]))
    return 2;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  label = std::wstring(L"Zephpane QA ") + argv[1];
  const auto stop = std::wstring(L"stop-") + argv[1] + L".txt";
  std::cout << std::unitbuf;
  WNDCLASSW wc{};
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = windowType;
  wc.lpfnWndProc = dispatch;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
  if (!RegisterClassW(&wc))
    return 3;
  wc.lpszClassName = dragType;
  wc.lpfnWndProc = drag;
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  if (!RegisterClassW(&wc))
    return 4;
  initial.left = (GetSystemMetrics(SM_CXSCREEN) - 640) / 2;
  initial.top = (GetSystemMetrics(SM_CYSCREEN) - 380) / 2;
  other = openWindow(label + L" focus", nullptr, -64);
  document = openWindow(label + L" click 0");
  if (!other || !document ||
      !add(document, L"BUTTON", L"Close sample tab", Tab, 25, 35, 160) ||
      !add(document, dragType, L"", 0, 68, 35, 225) ||
      !(edit = add(document, L"EDIT", L"", 0, 50, 68, 480)) ||
      !GetWindowRect(document, &initial))
    return 5;
  SetFocus(edit);
  armed = true;
  std::cout << "click_probe=ready\n";
  const auto end = GetTickCount64() + 600000;
  while (!failed && GetTickCount64() < end &&
         GetFileAttributesW(stop.c_str()) == INVALID_FILE_ATTRIBUTES) {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (completed && GetTickCount64() - completed > 6000)
      break;
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
  }
  armed = false;
  const bool ok =
      !failed && completed && !stage && typed && stable() && !prompt;
  std::cout << "click_probe=" << (ok ? "pass" : "incomplete")
            << " actions=" << actions << "\n";
  if (prompt)
    DestroyWindow(prompt);
  DestroyWindow(document);
  DestroyWindow(other);
  return ok ? 0 : 6;
}
