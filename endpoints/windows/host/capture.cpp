#include "capture.h"
#include <atomic>
#include <d3d11.h>
#include <dxgi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include "hdr-convert.h"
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
  std::chrono::steady_clock::time_point sampled{};
  bool waiting{}, blocking{};
  Direct3D11CaptureFrame pending{nullptr};
  std::unique_ptr<capture_color::Converter> converter;
  State(HWND h, HMONITOR m, bool cursor, Context *owner, WindowRef previous,
        Format format, float white) {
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
    auto size = item.Size();
    auto pixel = DirectXPixelFormat::B8G8R8A8UIntNormalized;
    if (format != Format::SDR) {
      converter = std::make_unique<capture_color::Converter>(
          gpu->device.get(), size.Width, size.Height, format == Format::PQ10, white);
      pixel = DirectXPixelFormat::R16G16B16A16Float;
    }
    pool = Direct3D11CaptureFramePool::CreateFreeThreaded(gpu->runtime, pixel, 2, size);
    session = pool.CreateCaptureSession(item);
    if (!cursor)
      session.IsCursorCaptureEnabled(false);
    // Older Windows builds retain the OS default. The track's pacing
    // controller remains authoritative even if WGC supplies frames faster.
    if (auto lowWait = session.try_as<IGraphicsCaptureSession5>()) {
      try {
        lowWait.MinUpdateInterval(winrt::Windows::Foundation::TimeSpan{0});
      } catch (const hresult_error &) {
      }
    }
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
Capture::Display Capture::display(HMONITOR monitor) { return capture_color::display(monitor); }
Capture::Capture(HWND h, HMONITOR m, bool cursor, Context *context,
                 WindowRef previous, Format format, float white)
    : s(std::make_unique<State>(h, m, cursor, context, std::move(previous), format, white)) {}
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
bool Capture::reading() const { return s->waiting; }
std::chrono::steady_clock::time_point Capture::sampleTime() const { return s->sampled; }
bool Capture::frame(int w, int h, const std::function<void(const uint8_t *, int)> &consume,
                    bool yieldToInput) {
  using Clock = std::chrono::steady_clock;
  if (s->target->closed->load())
    throw std::runtime_error("capture item closed");
  auto ctx = s->gpu->context;
  if (!s->waiting) {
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
    s->sampled = Clock::now();
    if (s->converter) {
      s->converter->submit(ctx.get(), texture.get());
    } else {
      if (!s->staging) {
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check_hresult(
            s->gpu->device->CreateTexture2D(&desc, nullptr, s->staging.put()));
      }
      ctx->CopyResource(s->staging.get(), texture.get());
    }
  } else {
    const auto size = s->target->item.Size();
    if (size.Width != w || size.Height != h)
      throw std::runtime_error("capture geometry changed");
  }
  ID3D11Resource *staged = s->staging.get();
  if (s->converter)
    staged = s->converter->staging();
  D3D11_MAPPED_SUBRESOURCE map{};
  // A window and its texture belong to this capture only. Let input run
  // between copying and mapping a large surface, without ever queuing a
  // second copy or holding a WGC frame while waiting for the GPU.
  auto flags = yieldToInput && !s->blocking ? D3D11_MAP_FLAG_DO_NOT_WAIT : 0;
  auto result = ctx->Map(staged, 0, D3D11_MAP_READ, flags, &map);
  if (flags && result == E_INVALIDARG) {
    s->blocking = true;
    result = ctx->Map(staged, 0, D3D11_MAP_READ, 0, &map);
  }
  if (result == DXGI_ERROR_WAS_STILL_DRAWING) {
    if (Clock::now() - s->sampled > std::chrono::milliseconds(750))
      throw std::runtime_error("GPU readback timed out");
    if (!s->waiting)
      ctx->Flush();
    s->waiting = true;
    return false;
  }
  check_hresult(result);
  s->waiting = false;
  try {
    consume(static_cast<const uint8_t *>(map.pData),
            s->converter ? s->converter->pitch() : map.RowPitch);
  } catch (...) {
    ctx->Unmap(staged, 0);
    throw;
  }
  ctx->Unmap(staged, 0);
  return true;
}
