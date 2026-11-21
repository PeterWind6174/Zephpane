#include "capture_fixture.h"
#include "../../endpoints/windows/host/capture.h"
#include <iostream>
#include <stdexcept>
#include <winrt/Windows.Foundation.h>
static LRESULT CALLBACK paint(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_PAINT) {
    PAINTSTRUCT p;
    auto dc = BeginPaint(h, &p);
    RECT r;
    GetClientRect(h, &r);
    auto brush =
        CreateSolidBrush(COLORREF(GetWindowLongPtrW(h, GWLP_USERDATA)));
    FillRect(dc, &r, brush);
    DeleteObject(brush);
    EndPaint(h, &p);
    return 0;
  }
  return DefWindowProcW(h, msg, w, l);
}
struct CaptureFixture::Data {
  HWND source{}, cover{};
  std::unique_ptr<Capture> capture;
};
CaptureFixture::CaptureFixture() : data(new Data) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  WNDCLASSW cls{};
  cls.lpfnWndProc = paint;
  cls.hInstance = GetModuleHandleW(nullptr);
  cls.lpszClassName = L"ZephpaneWgcFixture";
  RegisterClassW(&cls);
  auto window = [&](const wchar_t *name, int x, int width, COLORREF color) {
    auto h = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                             cls.lpszClassName, name, WS_POPUP, x, 100, width,
                             128, nullptr, nullptr, cls.hInstance, nullptr);
    if (!h)
      throw std::runtime_error("test window creation failed");
    SetWindowLongPtrW(h, GWLP_USERDATA, color);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    return h;
  };
  data->source = window(L"Zephpane test source", 100, 192, RGB(255, 0, 0));
  data->cover = window(L"Zephpane blue occluder", 100, 96, RGB(0, 0, 255));
  SetWindowPos(data->cover, HWND_TOP, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  data->capture = std::make_unique<Capture>(data->source, nullptr);
}
CaptureFixture::~CaptureFixture() {
  data->capture.reset();
  DestroyWindow(data->cover);
  DestroyWindow(data->source);
  delete data;
}
void CaptureFixture::green() { color(true); }
void CaptureFixture::color(bool green) {
  SetWindowLongPtrW(data->source, GWLP_USERDATA,
                    green ? RGB(0, 255, 0) : RGB(255, 0, 0));
  InvalidateRect(data->source, nullptr, FALSE);
}
void CaptureFixture::poll(
    const std::function<void(int, int, const uint8_t *, int)> &send) {
  MSG m;
  while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  // Request repaint so the fixture also exercises static-source repeat
  // delivery.
  InvalidateRect(data->source, nullptr, FALSE);
  UpdateWindow(data->source);
  data->capture->frame(192, 128,
                       [&](auto p, int pitch) { send(192, 128, p, pitch); });
}
