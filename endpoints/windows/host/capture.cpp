#include "capture.h"
#include "capture-lifetime.h"
#include <algorithm>
#include <atomic>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <roapi.h>
#include <vector>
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
  int readWidth{}, readHeight{};
  Direct3D11CaptureFrame pending{nullptr};
  std::unique_ptr<capture_color::Converter> converter;
  winrt::Windows::Graphics::SizeInt32 poolSize{};
  std::vector<uint8_t> padded;
  bool isPq10{};
  State(HWND h, HMONITOR m, bool cursor, Context *owner, WindowRef previous,
        Format format, float white, const zeph::CaptureLifetime *request = nullptr) {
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
    poolSize = size;
    isPq10 = format == Format::PQ10;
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
    if (request && (!request->opening() || (h && !target->matches(h))))
      throw std::runtime_error("stale capture request");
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

// StartCapture and Close may block in an ALPC call to CaptureService, even
// for a tiny XAML popup. Keep those calls off the input/heartbeat thread.
// Only immutable construction arguments cross threads. The D3D immediate
// context, frame reads, encoder and presentation stay on the host thread.
struct Capture::Pending {
  struct Workers {
    PTP_POOL pool{};
    TP_CALLBACK_ENVIRON env{};
    Workers() {
      pool = CreateThreadpool(nullptr);
      if (!pool)
        throw_last_error();
      SetThreadpoolThreadMaximum(pool, 2);
      InitializeThreadpoolEnvironment(&env);
      SetThreadpoolCallbackPool(&env, pool);
    }
    ~Workers() {
      DestroyThreadpoolEnvironment(&env);
      CloseThreadpool(pool);
    }
  };
  static inline std::atomic_uint reserved{};
  zeph::CaptureLifetime lifetime;
  PTP_WORK work{};
  HWND window{};
  HMONITOR monitor{};
  DWORD thread{}, pid{};
  bool cursor{};
  Format format{};
  float white{};
  Context context;
  WindowRef previous;
  std::unique_ptr<State> result;

  Pending() {
    // Includes running, queued and retiring items across all connections.
    // Stop accepting work if both OS workers have become unresponsive.
    static Workers workers;
    if (reserved.fetch_add(1) >= 64) {
      --reserved;
      throw std::runtime_error("capture service busy");
    }
    work = CreateThreadpoolWork(run, this, &workers.env);
    if (!work) {
      --reserved;
      throw_last_error();
    }
  }
  ~Pending() {
    CloseThreadpoolWork(work);
    --reserved;
  }
  bool current() const {
    if (!window) {
      MONITORINFO info{sizeof(info)};
      return monitor && GetMonitorInfoW(monitor, &info);
    }
    DWORD now{};
    return thread && pid && GetWindowThreadProcessId(window, &now) == thread &&
           now == pid && IsWindowVisible(window) && !IsIconic(window);
  }
  static void CALLBACK run(PTP_CALLBACK_INSTANCE, void *value, PTP_WORK) noexcept {
    const auto apartment = RoInitialize(RO_INIT_MULTITHREADED);
    auto *job = static_cast<Pending *>(value);
    if (job->lifetime.opening() && SUCCEEDED(apartment) && job->current()) {
      try {
        job->result = std::make_unique<State>(
            job->window, job->monitor, job->cursor, &job->context,
            std::move(job->previous), job->format, job->white, &job->lifetime);
      } catch (...) {
        // A published empty result takes the existing SDR/retry path.
      }
    }
    // Never access job after publication. The host can retire it immediately.
    if (!job->lifetime.publish())
      delete job;
    if (SUCCEEDED(apartment))
      RoUninitialize();
  }
};

Capture::Display Capture::display(HMONITOR monitor) { return capture_color::display(monitor); }
Capture::Capture() = default;
Capture::Capture(HWND h, HMONITOR m, bool cursor, Context *context,
                 WindowRef previous, Format format, float white)
    : direct(std::make_unique<State>(h, m, cursor, context, std::move(previous), format, white)),
      s(direct.get()) {}
std::unique_ptr<Capture> Capture::start(HWND h, HMONITOR m, bool cursor, Context &owner,
                                        WindowRef previous, Format format, float white) {
  if (!owner.device || FAILED(owner.device->device->GetDeviceRemovedReason()))
    owner.device = std::make_shared<Device>();
  auto capture = std::unique_ptr<Capture>(new Capture);
  auto *job = new Pending();
  job->window = h;
  if (h)
    job->thread = GetWindowThreadProcessId(h, &job->pid);
  job->monitor = m;
  job->cursor = cursor;
  job->context.device = owner.device;
  job->format = format;
  job->white = white;
  job->previous = std::move(previous);
  capture->pending = job;
  SubmitThreadpoolWork(job->work);
  return capture;
}
bool Capture::ready() {
  if (s)
    return true;
  if (!pending || !pending->lifetime.ready())
    return false;
  if (!pending->result || !pending->current())
    throw std::runtime_error("capture unavailable");
  s = pending->result.get();
  return true;
}
Capture::WindowRef Capture::windowRef() const {
  return s && s->target->window && !s->target->closed->load() ? s->target : nullptr;
}
Capture::~Capture() {
  if (pending && pending->lifetime.retire())
    SubmitThreadpoolWork(pending->work);
}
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
                    bool yieldToInput, bool refreshStill) {
  using Clock = std::chrono::steady_clock;
  if (s->target->closed->load())
    throw std::runtime_error("capture item closed");
  auto ctx = s->gpu->context;
  // WGC can stay quiet indefinitely on a static editor. When the user
  // enables lossless detail, prefer a new frame, otherwise re-map this
  // live capture's already completed image once. No second pool, retained
  // CPU image, or access to a previous session or resized surface.
  if (refreshStill && !s->waiting && !s->pending && !s->isPq10 &&
      s->readWidth == w && s->readHeight == h && w > 0 && h > 0 &&
      (!s->target->window || s->target->matches(s->target->window))) {
    latest();
    if (!s->pending && !s->target->closed->load()) {
      s->sampled = Clock::now();
      s->waiting = true;
    }
  }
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
    if (size.Width != s->poolSize.Width || size.Height != s->poolSize.Height)
      throw std::runtime_error("capture geometry changed");
    if (!s->target->window && (size.Width != w || size.Height != h))
      throw std::runtime_error("capture geometry changed");
    com_ptr<ID3D11Texture2D> texture;
    check_hresult(f.Surface()
                      .as<::Windows::Graphics::DirectX::Direct3D11::
                              IDirect3DDxgiInterfaceAccess>()
                      ->GetInterface(IID_PPV_ARGS(texture.put())));
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (desc.Width < UINT(size.Width) || desc.Height < UINT(size.Height))
      return false;
    s->sampled = Clock::now();
    s->readWidth = s->readHeight = 0;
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
    if (size.Width != s->poolSize.Width || size.Height != s->poolSize.Height)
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
    const uint8_t *base = static_cast<const uint8_t *>(map.pData);
    const int pitch = s->converter ? s->converter->pitch() : int(map.RowPitch);
    const int cw = s->poolSize.Width, ch = s->poolSize.Height;
    if (cw == w && ch == h) {
      consume(base, pitch);
    } else if (s->target->window && !s->isPq10 && w > 0 && h > 0) {
      // Custom-frame Electron/Chromium windows (e.g. ZCode, VS Code) can
      // report a WGC ContentSize that differs from DWMWA_EXTENDED_FRAME_BOUNDS
      // by invisible frame borders or monitor clipping. Crop or pad safely
      // instead of throwing in an infinite capture-retry loop.
      int offX = 0, offY = 0;
      RECT outer{}, extended{};
      if (GetWindowRect(s->target->window, &outer) &&
          SUCCEEDED(DwmGetWindowAttribute(s->target->window,
                                          DWMWA_EXTENDED_FRAME_BOUNDS,
                                          &extended, sizeof(extended)))) {
        if (cw > w)
          offX = std::clamp<int>(extended.left - outer.left, 0, cw - w);
        if (ch > h)
          offY = std::clamp<int>(extended.top - outer.top, 0, ch - h);
      }
      if (cw >= w && ch >= h) {
        consume(base + size_t(offY) * pitch + size_t(offX) * 4, pitch);
      } else {
        const int dstPitch = w * 4;
        s->padded.assign(size_t(dstPitch) * size_t(h), 0);
        const int copyW = std::min(cw - offX, w);
        const int copyH = std::min(ch - offY, h);
        if (copyW > 0 && copyH > 0) {
          for (int y = 0; y < copyH; ++y) {
            const auto *srcRow = base + size_t(offY + y) * pitch + size_t(offX) * 4;
            auto *dstRow = s->padded.data() + size_t(y) * dstPitch;
            std::copy(srcRow, srcRow + size_t(copyW) * 4, dstRow);
          }
        }
        consume(s->padded.data(), dstPitch);
      }
    } else {
      throw std::runtime_error("capture geometry changed");
    }
  } catch (...) {
    ctx->Unmap(staged, 0);
    throw;
  }
  ctx->Unmap(staged, 0);
  s->readWidth = w;
  s->readHeight = h;
  return true;
}
