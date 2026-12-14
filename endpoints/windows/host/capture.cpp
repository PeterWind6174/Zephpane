#include "capture.h"
#include <atomic>
#include <d3d11.h>
#include <dxgi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;
struct Capture::Device {
  com_ptr<ID3D11Device> device;
  com_ptr<ID3D11DeviceContext> context;
  IDirect3DDevice runtime{nullptr};
  Device() {
    check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                    D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                                    0, D3D11_SDK_VERSION, device.put(), nullptr,
                                    context.put()));
    com_ptr<::IInspectable> inspectable;
    check_hresult(CreateDirect3D11DeviceFromDXGIDevice(
        device.as<IDXGIDevice>().get(), inspectable.put()));
    runtime = inspectable.as<IDirect3DDevice>();
  }
};
struct Capture::Target {
  HWND window{};
  DWORD thread{}, process{};
  GraphicsCaptureItem item{nullptr};
  std::shared_ptr<std::atomic_bool> closed =
      std::make_shared<std::atomic_bool>(false);
  GraphicsCaptureItem::Closed_revoker closedEvent;
  Target(HWND h, HMONITOR m) : window(h) {
    if (h)
      thread = GetWindowThreadProcessId(h, &process);
    auto factory = get_activation_factory<GraphicsCaptureItem,
                                          IGraphicsCaptureItemInterop>();
    if (h)
      check_hresult(factory->CreateForWindow(h, guid_of<GraphicsCaptureItem>(),
                                             put_abi(item)));
    else
      check_hresult(factory->CreateForMonitor(m, guid_of<GraphicsCaptureItem>(),
                                              put_abi(item)));
    closedEvent = item.Closed(
        winrt::auto_revoke,
        [flag = closed](auto const &, auto const &) { flag->store(true); });
  }
  bool matches(HWND h) const {
    DWORD pid{};
    return h && h == window && !closed->load() && thread && process &&
           GetWindowThreadProcessId(h, &pid) == thread && pid == process;
  }
};
struct Capture::State {
  std::shared_ptr<Device> gpu;
  WindowRef target;
  Direct3D11CaptureFramePool pool{nullptr};
  GraphicsCaptureSession session{nullptr};
  com_ptr<ID3D11Texture2D> staging;
  Direct3D11CaptureFrame pending{nullptr};
  State(HWND h, HMONITOR m, bool cursor, Context *owner, WindowRef previous) {
    // One-off captures can share while overlapping, but never retain a
    // device after the last item closes or use another thread's context.
    static thread_local std::weak_ptr<Device> transient;
    gpu = owner ? owner->device : transient.lock();
    if (!gpu || FAILED(gpu->device->GetDeviceRemovedReason())) {
      gpu = std::make_shared<Device>();
    }
    transient = gpu;
    target = previous && previous->matches(h) ? std::move(previous)
                                              : std::make_shared<Target>(h, m);
    auto &item = target->item;
    pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        gpu->runtime, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2,
        item.Size());
    session = pool.CreateCaptureSession(item);
    if (!cursor)
      session.IsCursorCaptureEnabled(false);
    session.StartCapture();
    if (owner)
      owner->device = gpu;
  }
  // A display or graphics device can disappear before shutdown. A closed
  // WinRT object must not prevent the other one from being released.
  static void close(auto &object) noexcept {
    if (object)
      try {
        object.Close();
      } catch (const hresult_error &) {
      }
  }
  ~State() {
    close(pending);
    close(session);
    close(pool);
  }
};
Capture::Capture(HWND h, HMONITOR m, bool cursor, Context *context,
                 WindowRef previous)
    : s(std::make_unique<State>(h, m, cursor, context, std::move(previous))) {}
Capture::WindowRef Capture::windowRef() const {
  return s->target->window && !s->target->closed->load() ? s->target : nullptr;
}
Capture::~Capture() = default;
void Capture::latest() {
  if (s->target->closed->load())
    return;
  if (auto newer = s->pool.TryGetNextFrame()) {
    if (s->pending)
      s->pending.Close();
    s->pending = std::move(newer);
  }
}
bool Capture::frame(int w, int h,
                    const std::function<void(const uint8_t *, int)> &consume) {
  if (s->target->closed->load())
    throw std::runtime_error("capture item closed");
  auto f = s->pending ? std::move(s->pending) : s->pool.TryGetNextFrame();
  if (!f)
    return false;
  // The frame pool has two slots. When a slow subscription falls behind,
  // prefer the newest frame and close the older one before the GPU copy.
  if (auto newer = s->pool.TryGetNextFrame()) {
    f.Close();
    f = std::move(newer);
  }
  auto size = f.ContentSize();
  if (size.Width != w || size.Height != h)
    throw std::runtime_error("capture geometry changed");
  com_ptr<ID3D11Texture2D> texture;
  check_hresult(f.Surface()
                    .as<::Windows::Graphics::DirectX::Direct3D11::
                            IDirect3DDxgiInterfaceAccess>()
                    ->GetInterface(IID_PPV_ARGS(texture.put())));
  D3D11_TEXTURE2D_DESC desc{};
  texture->GetDesc(&desc);
  if (desc.Width < UINT(w) || desc.Height < UINT(h))
    return false;
  if (!s->staging) {
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check_hresult(
        s->gpu->device->CreateTexture2D(&desc, nullptr, s->staging.put()));
  }
  auto ctx = s->gpu->context;
  ctx->CopyResource(s->staging.get(), texture.get());
  D3D11_MAPPED_SUBRESOURCE map{};
  check_hresult(ctx->Map(s->staging.get(), 0, D3D11_MAP_READ, 0, &map));
  try {
    consume(static_cast<const uint8_t *>(map.pData), map.RowPitch);
  } catch (...) {
    ctx->Unmap(s->staging.get(), 0);
    throw;
  }
  ctx->Unmap(s->staging.get(), 0);
  return true;
}
