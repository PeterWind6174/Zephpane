// Explicit two-machine fixture. Exercise nine WGC windows on the logged-in
// desktop without opening a browser profile, requiring any files or touching
// another window. The viewer checks this run's entire title before any action.
#include <algorithm>
#include <array>
#include <iostream>
#include <string>
#include <windows.h>

namespace {
constexpr wchar_t className[] = L"ZephpaneWindowLoad";
struct Sheet {
  HWND window{};
  unsigned painted{}, tick{};
};
std::array<Sheet, 9> pages;
ULONGLONG started{};
unsigned remaining{};

void paint(HWND w, unsigned index) {
  PAINTSTRUCT p{};
  auto dc = BeginPaint(w, &p);
  RECT r{};
  GetClientRect(w, &r);
  auto &page = pages[index];
  const int width = r.right, height = r.bottom;
  if (width > 0 && height > 0 && !IsIconic(w)) {
    // Render into one off-screen bitmap so capture cannot see an erased
    // but not yet repainted document between successive text lines.
    auto tmp = CreateCompatibleDC(dc);
    auto bitmap = CreateCompatibleBitmap(dc, width, height);
    if (tmp && bitmap) {
      auto old = SelectObject(tmp, bitmap);
      auto font = SelectObject(tmp, GetStockObject(DEFAULT_GUI_FONT));
      SetBkMode(tmp, TRANSPARENT);
      auto fill = [&](RECT box, COLORREF color) {
        SetDCBrushColor(tmp, color);
        FillRect(tmp, &box, HBRUSH(GetStockObject(DC_BRUSH)));
      };
      auto text = [&](int x, int y, COLORREF color, const std::wstring &s) {
        SetTextColor(tmp, color);
        TextOutW(tmp, x, y, s.c_str(), int(s.size()));
      };
      fill(r, RGB(249, 251, 254));
      const bool moving = index < 3;
      const unsigned frame = moving ? page.tick : 0;
      // Smooth scroll at 180 pixels per second, with a unique row number
      // and deterministic bar length. The last six windows remain static.
      const int shift = int(frame * 3);
      for (int offset = 0; offset < height + 36; offset += 36) {
        const int row = (shift + offset) / 36;
        const int top = 62 + offset - shift % 36;
        const int span = 1 + (row * 23 + int(index) * 19) % 97;
        fill({18, top, width - 18, top + 35},
             row % 2 ? RGB(240, 245, 251) : RGB(255, 255, 255));
        text(37, top + 9, RGB(55, 71, 93),
             L"Sample " + std::to_wstring(1 + row));
        text(164, top + 9, RGB(65, 83, 117),
             L"Column " + std::to_wstring(index + 1) + L"    " +
                 std::to_wstring(span) + L" %");
        fill({300, top + 12, 300 + (width - 340) * span / 100, top + 24},
             RGB(39, 115 + index * 12, 220 - index * 11));
      }
      fill({0, 0, width, 62}, RGB(22, 49, 81));
      text(36, 22, RGB(255, 255, 255),
           L"Zephpane   /   " + std::wstring(1, wchar_t('A' + index)) +
               (moving ? L"   /   Scroll   " : L"   /   Static   ") +
               std::to_wstring(frame));
      if (BitBlt(dc, 0, 0, width, height, tmp, 0, 0, SRCCOPY))
        ++page.painted;
      SelectObject(tmp, font);
      SelectObject(tmp, old);
    }
    if (bitmap)
      DeleteObject(bitmap);
    if (tmp)
      DeleteDC(tmp);
  }
  EndPaint(w, &p);
}

LRESULT CALLBACK procedure(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_NCCREATE) {
    auto page = static_cast<Sheet *>(
        reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
    SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(page));
    page->window = w;
    ++remaining;
  }
  auto p = reinterpret_cast<Sheet *>(GetWindowLongPtrW(w, GWLP_USERDATA));
  if (!p)
    return DefWindowProcW(w, m, wp, lp);
  const auto index = unsigned(p - pages.data());
  if (m == WM_ERASEBKGND)
    return 1;
  if (m == WM_PAINT) {
    paint(w, index);
    return 0;
  }
  if (m == WM_DESTROY) {
    p->window = nullptr;
    std::cout << "sheet=" << index << " painted=" << p->painted
              << " tick=" << p->tick << "\n";
    --remaining;
  }
  return DefWindowProcW(w, m, wp, lp);
}
} // namespace

int wmain(int argc, wchar_t **argv) {
  if (argc != 2 || wcslen(argv[1]) < 6 || wcslen(argv[1]) > 24 ||
      wcsspn(argv[1], L"0123456789abcdef") != wcslen(argv[1]))
    return 2;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  std::cout << std::unitbuf;
  const std::wstring token = argv[1];
  const auto stop = L"stop-" + token + L".txt";
  WNDCLASSW wc{};
  wc.lpfnWndProc = procedure;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = className;
  wc.style = CS_HREDRAW | CS_VREDRAW;
  RECT area{};
  if (!RegisterClassW(&wc) ||
      !SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
    return 3;
  for (int i = 8; i >= 0; --i) {
    auto name = L"ZP-Load-" + token + L"-" + wchar_t('A' + i) + L"-Win32";
    auto w = CreateWindowExW(
        0, className, name.c_str(), WS_OVERLAPPEDWINDOW,
        area.left + 24 +
            (i % 3) * std::max(32L, (area.right - area.left - 1040) / 2),
        area.top + 24 + (i / 3) * 110, 960, 630, nullptr, nullptr, wc.hInstance,
        &pages[i]);
    if (!w)
      return 4;
    ShowWindow(w, SW_SHOWNOACTIVATE);
    UpdateWindow(w);
  }
  std::cout << "load_fixture=ready windows=" << remaining << " token=";
  for (wchar_t digit : token) // Only ASCII hex digits pass the check above.
    std::cout << static_cast<char>(digit);
  std::cout << "\n";
  started = GetTickCount64();
  while (remaining && GetTickCount64() - started < 600000 &&
         GetFileAttributesW(stop.c_str()) == INVALID_FILE_ATTRIBUTES) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    const auto tick = unsigned((GetTickCount64() - started) * 60 / 1000);
    for (unsigned i = 0; i < 3; ++i) {
      auto &p = pages[i];
      if (p.window && p.tick != tick) {
        p.tick = tick;
        InvalidateRect(p.window, nullptr, FALSE);
        UpdateWindow(p.window);
      }
    }
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 3, QS_ALLINPUT);
  }
  if (remaining) {
    std::cout << "load_fixture=interrupted remaining=" << remaining << "\n";
    for (auto p : pages)
      if (p.window)
        DestroyWindow(p.window);
    return 5;
  }
  std::cout << "load_fixture=closed\n";
  return 0;
}
