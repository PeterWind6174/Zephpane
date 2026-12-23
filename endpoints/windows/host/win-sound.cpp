#include "win-sound.h"
#include "media-scheduling.h"
#include <algorithm>
#include <atomic>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <chrono>
#include <cstring>
#include <mmdeviceapi.h>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <windows.h>
#include <wrl.h>
using namespace Microsoft::WRL;
using namespace std::chrono_literals;

namespace {
void check(HRESULT hr) {
  if (FAILED(hr))
    throw hr;
}
class Handle {
  HANDLE h{};

public:
  Handle() = default;
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
  ~Handle() {
    if (h)
      CloseHandle(h);
  }
  void reset(HANDLE value) {
    if (!value)
      throw E_FAIL;
    if (h)
      CloseHandle(h);
    h = value;
  }
  HANDLE get() const { return h; }
};

class Completion final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                          IActivateAudioInterfaceCompletionHandler, FtmBase> {
public:
  Handle ready;
  HRESULT error = E_FAIL;
  ComPtr<IAudioClient> client;
  STDMETHODIMP
  ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) override {
    ComPtr<IUnknown> result;
    HRESULT status = E_FAIL;
    error = op->GetActivateResult(&status, &result);
    if (SUCCEEDED(error))
      error = status;
    if (SUCCEEDED(error))
      error = result ? result.As(&client) : E_POINTER;
    SetEvent(ready.get());
    return S_OK;
  }
};
ComPtr<IAudioClient> openDevice(std::optional<DWORD> process,
                                std::stop_token stop, DWORD exclude) {
  if (!process && !exclude) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioClient> client;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                           IID_PPV_ARGS(&devices)));
    check(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint));
    check(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void **>(client.GetAddressOf())));
    return client;
  }
  if (process && !*process)
    throw E_INVALIDARG;
  AUDIOCLIENT_ACTIVATION_PARAMS request{};
  request.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
  request.ProcessLoopbackParams.TargetProcessId = process.value_or(exclude);
  request.ProcessLoopbackParams.ProcessLoopbackMode =
      process ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE
              : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
  PROPVARIANT variant{};
  variant.vt = VT_BLOB;
  variant.blob.cbSize = sizeof(request);
  variant.blob.pBlobData = reinterpret_cast<BYTE *>(&request);
  auto completion = Make<Completion>();
  if (!completion)
    throw E_OUTOFMEMORY;
  completion->ready.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
  check(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
                                    __uuidof(IAudioClient), &variant,
                                    completion.Get(), &operation));
  for (int n = 0; n < 300 && !stop.stop_requested(); n++) {
    auto wait = WaitForSingleObject(completion->ready.get(), 10);
    if (wait == WAIT_TIMEOUT)
      continue;
    if (wait != WAIT_OBJECT_0)
      throw E_FAIL;
    check(completion->error);
    return completion->client;
  }
  throw E_ABORT;
}
// Ask the shared engine for signed 48 kHz stereo. No default device,
// volume, session mute or microphone settings are changed.
ComPtr<IAudioClient> prepare(std::optional<DWORD> process,
                             std::stop_token stop, DWORD exclude = 0) {
  auto client = openDevice(process, stop, exclude);
  WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
  auto flags = AUDCLNT_STREAMFLAGS_LOOPBACK;
  if (!process && !exclude)
    flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
             AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 500000, 0, &format,
                           nullptr));
  return client;
}
struct Apartment {
  Apartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
  ~Apartment() { CoUninitialize(); }
};
} // namespace

struct WindowsSound::Impl {
  std::optional<DWORD> process;
  Handle target;
  std::mutex lock;
  std::vector<zeph::Stereo> frames;
  std::atomic<Status> status{Status::Starting};
  std::jthread worker;
  Impl(std::optional<DWORD> pid, DWORD exclude) : process(pid) {
    if (pid)
      target.reset(OpenProcess(SYNCHRONIZE, FALSE, *pid));
    worker = std::jthread([this, exclude](std::stop_token stop) {
      zeph::MediaThread scheduling(L"Pro Audio");
      try {
        Apartment apt;
        ComPtr<IAudioClient> client;
        try {
          // Exclude only the silent companion. Capturing upstream of endpoint
          // mute also includes apps launched via the remote Start menu.
          client = prepare(process, stop, exclude);
        } catch (...) {
          if (process || !exclude || stop.stop_requested())
            throw;
          client = prepare(std::nullopt, stop);
        }
        ComPtr<IAudioCaptureClient> input;
        check(client->GetService(IID_PPV_ARGS(&input)));
        if (stop.stop_requested() || !alive())
          return;
        check(client->Start());
        status = Status::Running;
        zeph::Stereo staging{};
        size_t used = 0;
        while (!stop.stop_requested() && alive()) {
          UINT32 n = 0;
          check(input->GetNextPacketSize(&n));
          if (!n) {
            std::this_thread::sleep_for(4ms);
            continue;
          }
          BYTE *data{};
          DWORD flags{};
          check(input->GetBuffer(&data, &n, &flags, nullptr, nullptr));
          if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)
            used = 0;
          const bool silent = flags & AUDCLNT_BUFFERFLAGS_SILENT;
          if ((!silent && !data) || n > 48000)
            throw E_FAIL;
          for (size_t i = 0; i < size_t(n) * 2;) {
            size_t part = std::min(staging.size() - used, size_t(n) * 2 - i);
            if (silent)
              std::fill_n(staging.data() + used, part, int16_t(0));
            else
              std::memcpy(staging.data() + used, data + i * 2, part * 2);
            i += part;
            used += part;
            if (used == staging.size()) {
              std::lock_guard guard(lock);
              if (frames.size() == 5)
                frames.erase(frames.begin());
              frames.push_back(staging);
              used = 0;
            }
          }
          check(input->ReleaseBuffer(n));
        }
        client->Stop();
        status = Status::Ended;
      } catch (...) {
        status = Status::Unavailable;
      }
    });
  }
  bool alive() const {
    return !process || WaitForSingleObject(target.get(), 0) == WAIT_TIMEOUT;
  }
};

WindowsSound::WindowsSound(std::optional<unsigned long> process, unsigned long exclude)
    : p(std::make_unique<Impl>(process, exclude)) {}
WindowsSound::~WindowsSound() = default;
WindowsSound::Status WindowsSound::take(std::vector<zeph::Stereo> &out) {
  std::lock_guard guard(p->lock);
  out.clear();
  auto status = p->status.load();
  if (status == Status::Running && p->alive())
    out.swap(p->frames);
  else if (!p->alive())
    return Status::Ended;
  return status;
}
#ifdef ZP_SOUND_FIXTURE
void WindowsSound::prepareOnly() {
  Apartment apt;
  auto stream = prepare(std::nullopt, {});
}
#endif
