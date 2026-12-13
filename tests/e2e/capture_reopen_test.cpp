// Interactive Windows fixture. Only captures its own two solid-colour windows.
#include "capture.h"
#include "process_metrics.h"
#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <winrt/Windows.Foundation.h>

namespace {
constexpr int width = 320, height = 192;
constexpr COLORREF colors[]{RGB(32, 64, 208), RGB(32, 208, 64)};

LRESULT CALLBACK paint(HWND h, UINT message, WPARAM w, LPARAM l) {
  if (message != WM_PAINT)
    return DefWindowProcW(h, message, w, l);
  PAINTSTRUCT ps{};
  auto dc = BeginPaint(h, &ps);
  RECT r{};
  GetClientRect(h, &r);
  SetDCBrushColor(dc, colors[GetWindowLongPtrW(h, GWLP_USERDATA)]);
  FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
  EndPaint(h, &ps);
  return 0;
}

struct Windows {
  std::array<HWND, 2> source{};
  ~Windows() {
    for (auto h : source)
      if (h)
        DestroyWindow(h);
  }
  void create() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = paint;
    cls.lpszClassName = L"ZephpaneCaptureReopen";
    winrt::check_bool(RegisterClassW(&cls));
    for (int i = 0; i < 2; ++i) {
      auto h = source[i] = CreateWindowExW(
          WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName,
          L"Zephpane capture test", WS_POPUP, 80 + i * 172, 100, width, height,
          nullptr, nullptr, cls.hInstance, nullptr);
      winrt::check_bool(h != nullptr);
      SetWindowLongPtrW(h, GWLP_USERDATA, i);
      ShowWindow(h, SW_SHOWNOACTIVATE);
      UpdateWindow(h);
    }
  }
};

void pump() {
  MSG msg;
  while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

void openFrame(int round, HWND h, int index, Capture::Context *context) {
  auto start = Clock::now();
  auto item = std::make_unique<Capture>(h, nullptr, false, context);
  auto opened = Clock::now();
  for (;;) {
    pump();
    if (!IsWindow(h) || Clock::now() - start > std::chrono::seconds(3))
      throw std::runtime_error("missing frame");
    InvalidateRect(h, nullptr, FALSE);
    UpdateWindow(h);
    if (item->frame(width, height, [&](const uint8_t *p, int stride) {
          // The right-hand sample of the first window is under the second.
          for (int x : {40, width - 40}) {
            auto pixel = p + (height / 2) * stride + 4 * x;
            if (int(pixel[index]) - int(pixel[1 - index]) < 60)
              throw std::runtime_error("wrong source on first frame");
          }
        }))
      break;
    Sleep(2);
  }
  auto seen = Clock::now();
  item.reset();
  auto closed = Clock::now();
  DWORD handles{};
  winrt::check_bool(GetProcessHandleCount(GetCurrentProcess(), &handles));
  std::cout << "round=" << round << " reuse=" << (context != nullptr)
            << " source=" << index << " open_ms=" << ms(opened - start)
            << " first_ms=" << ms(seen - start)
            << " close_ms=" << ms(closed - seen) << " handles=" << handles
            << " rss_kib=" << rssKiB() << std::endl;
}
} // namespace

int main(int argc, char **argv) try {
  if (argc != 2 || std::string_view(argv[1]) != "--compare")
    return 2;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  {
    Windows pair;
    pair.create();
    int round = 0;
    openFrame(-1, pair.source[1], 1, nullptr);
    for (bool reuse : {false, true, true, false}) {
      Capture::Context context;
      for (int i = 0; i < 16; ++i) {
        openFrame(round++, pair.source[i % 2], i % 2,
                  reuse ? &context : nullptr);
      }
    }
  }
  winrt::uninit_apartment();
  std::cout << "verified=64" << std::endl;
  return 0;
} catch (const winrt::hresult_error &e) {
  std::cerr << "capture error=" << e.code().value << std::endl;
  return 3;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 4;
}
