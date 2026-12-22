#include "capture_fixture.h"
#include "../../endpoints/windows/host/capture.h"
#include <iostream>
#include <stdexcept>
#include <winrt/Windows.Foundation.h>
#include <d3d11.h>
#include "../../endpoints/windows/host/hdr-convert.h"

// Two neutral scRGB pixels at 0 and 80 nits. Never creates a desktop surface.
bool hdrPixels() try {
  winrt::com_ptr<ID3D11Device> gpu;
  winrt::com_ptr<ID3D11DeviceContext> ctx;
  winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
      nullptr, 0, D3D11_SDK_VERSION, gpu.put(), nullptr, ctx.put()));
  D3D11_TEXTURE2D_DESC d{};
  d.Width = d.Height = 2;
  d.SampleDesc.Count = d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  uint16_t values[] = {0,0,0,15360,15360,15360,15360,15360,0,0,0,15360,15360,15360,15360,15360};
  D3D11_SUBRESOURCE_DATA data{values, 16};
  winrt::com_ptr<ID3D11Texture2D> surface;
  winrt::check_hresult(gpu->CreateTexture2D(&d, &data, surface.put()));
  bool pq = false, sdr = false;
  capture_color::Converter(gpu.get(), 2, 2, true, 1.f).convert(ctx.get(), surface.get(),
      [&](auto bytes, int stride) {
        auto p = reinterpret_cast<const uint16_t *>(bytes);
        pq = stride == 4 && p[0] == 64*64 && (p[1]>>6) >= 487 && (p[1]>>6) <= 492 &&
             p[4] == 512*64 && p[5] == 512*64;
      });
  capture_color::Converter(gpu.get(), 2, 2, false, 1.f).convert(ctx.get(), surface.get(),
      [&](auto bytes, int stride) { sdr = stride == 8 && !bytes[0] && bytes[4] > 235; });
  // One odd column and row. The original white corner is replicated in
  // the spare luma pixels. The UV plane starts after all four padded rows.
  uint16_t odd[3*3*4]{};
  std::fill_n(odd + 8*4, 4, uint16_t(15360));
  d.Width = d.Height = 3;
  data = {odd, 24};
  surface = nullptr;
  winrt::check_hresult(gpu->CreateTexture2D(&d, &data, surface.put()));
  bool edge = false;
  capture_color::Converter(gpu.get(), 3, 3, true, 1.f).convert(ctx.get(), surface.get(),
      [&](auto bytes, int stride) {
        auto p = reinterpret_cast<const uint16_t *>(bytes);
        edge = stride == 8 && p[9] == 64*64 && (p[10]>>6) >= 487 && (p[10]>>6) <= 492 &&
               p[10] == p[11] && p[10] == p[14] && p[10] == p[15] &&
               p[16] == 512*64 && p[22] == 512*64 && p[23] == 512*64;
      });
  std::cout << "FP16 GPU PQ=" << pq << " SDR=" << sdr << " odd=" << edge << std::endl;
  return pq && sdr && edge;
} catch (...) { return false; }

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
