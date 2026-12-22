#include "win-sound.h"
#include "speaker-lease.h"
#include <endpointvolume.h>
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
  if (arg == "--speaker-session")
    return SpeakerLease::run();
  const bool leaseTest = arg == "--lease" || arg == "--lose-owner";
  if (argc > 2 || (argc == 2 && !leaseTest && arg != "--status" && arg != "--probe-a" && arg != "--probe-b"))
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
  ComPtr<IAudioEndpointVolume> output;
  check(endpoint->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void **>(output.GetAddressOf())));
  auto muted = [&] {
    BOOL state{};
    check(output->GetMute(&state));
    return state != FALSE;
  };
  bool prior = muted();
  if (arg == "--status") {
    std::cout << "mute=" << prior << std::endl;
    return 0;
  }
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
  if (leaseTest) {
    {
      SpeakerLease lease;
      auto settle = [&](bool mute) {
        for (int i = 0; i < 120; ++i) {
          auto state = lease.update(mute);
          if (state == (mute ? SpeakerLease::State::Muted : SpeakerLease::State::Released))
            return true;
          Sleep(15);
        }
        return false;
      };
      if (!settle(true) || !muted()) return 8;
      if (arg == "--lose-owner") {
        std::cout << "test owner exiting while mute is active" << std::endl;
        ExitProcess(0); // Skip destructors in this test process only.
      }
      WindowsSound mix(std::nullopt, lease.process());
      check(playback->Start());
      bool seen = false;
      for (int i = 0; i < 180 && !seen; ++i) {
        UINT32 padding{};
        check(playback->GetCurrentPadding(&padding));
        if (padding < size && muted()) {
          BYTE *data{};
          check(render->GetBuffer(size - padding, &data));
          for (UINT32 j = 0; j < (size - padding) * 2; ++j)
            reinterpret_cast<short *>(data)[j] = (j / 48) % 2 ? 768 : -768;
          check(render->ReleaseBuffer(size - padding, 0));
        }
        std::vector<zeph::Stereo> pcm;
        mix.take(pcm);
        for (const auto &s : pcm)
          seen |= std::any_of(s.begin(), s.end(), [](int x) { return std::abs(x) > 32; });
        Sleep(10);
      }
      check(playback->Stop());
      check(playback->Reset());
      if (!seen || !settle(false) || muted() != prior || !settle(true) || !muted())
        return 9;
    }
    std::cout << "loopback while muted, release, remute, prior=" << prior
              << " restored=" << muted() << std::endl;
    return prior == muted() ? 0 : 10;
  }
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
