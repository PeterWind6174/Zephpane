#include "win-sound.h"
#include <algorithm>
#include <audioclient.h>
#include <chrono>
#include <iostream>
#include <mmdeviceapi.h>
#include <thread>
#include <windows.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
static void check(HRESULT hr) {
  if (FAILED(hr))
    throw hr;
}
#include "AudioProbe.h"
// With no arguments the system loopback path is only initialized.
// Only this test process renders (all zeros) and is selected for capture.
int main(int argc, char **argv) try {
  const std::string_view arg = argc > 1 ? argv[1] : "";
  if (argc > 2 || (argc == 2 && arg != "--probe-a" && arg != "--probe-b"))
    return 7;
  check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  if (argc == 1) {
    WindowsSound::prepareOnly();
    std::cout << "multimedia render endpoint initialized, never started"
              << std::endl;
    bool denied = false;
    try {
      WindowsSound invalid(0);
    } catch (...) {
      denied = true;
    }
    if (!denied)
      return 1;
  }
  ComPtr<IMMDeviceEnumerator> devices;
  ComPtr<IMMDevice> endpoint;
  ComPtr<IAudioClient> playback;
  check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                         IID_PPV_ARGS(&devices)));
  check(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint));
  check(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void **>(playback.GetAddressOf())));
  WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
  check(playback->Initialize(AUDCLNT_SHAREMODE_SHARED,
                             AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             500000, 0, &format, nullptr));
  ComPtr<IAudioRenderClient> render;
  check(playback->GetService(IID_PPV_ARGS(&render)));
  UINT32 size{};
  check(playback->GetBufferSize(&size));
  if (argc == 2)
    return probe::run(arg == "--probe-b", playback.Get(), render.Get(), size);
  WindowsSound source(GetCurrentProcessId());
  int received = 0;
  auto start = std::chrono::steady_clock::now();
  check(playback->Start());
  while (std::chrono::steady_clock::now() - start < 6s && received < 30) {
    UINT32 pending{};
    check(playback->GetCurrentPadding(&pending));
    if (pending < size) {
      BYTE *data{};
      check(render->GetBuffer(size - pending, &data));
      std::fill_n(data, 4 * (size - pending), BYTE{});
      check(render->ReleaseBuffer(size - pending, 0));
    }
    std::vector<zeph::Stereo> pcm;
    auto state = source.take(pcm);
    if (state == WindowsSound::Status::Unavailable ||
        state == WindowsSound::Status::Ended) {
      std::cerr << "process capture not available\n";
      return 2;
    }
    for (auto &s : pcm) {
      if (std::any_of(s.begin(), s.end(),
                      [](int x) { return std::abs(x) > 2; }))
        return 3;
      ++received;
    }
    std::this_thread::sleep_for(5ms);
  }
  playback->Stop();
  std::cout << "process-only 48kHz, verified silence frames=" << received
            << std::endl;
  return received >= 30 ? 0 : 4;
} catch (HRESULT e) {
  std::cerr << "WASAPI error=" << std::hex << e << std::endl;
  return 5;
} catch (...) {
  return 6;
}
