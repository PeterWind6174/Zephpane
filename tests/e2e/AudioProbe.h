#pragma once
#include <cmath>
#include <numbers>
#include <string_view>

// Optional manual A/B probe. Launch two independent processes. No loopback
// capture, network, saved audio, mixer or endpoint-volume changes here.
namespace probe {
constexpr auto left = L"Local\\Zephpane-QA-Left-520";
constexpr auto right = L"Local\\Zephpane-QA-Right-860";

static LRESULT CALLBACK handle(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_COMMAND && LOWORD(w) == 101 && HIWORD(w) == BN_CLICKED) {
    for (auto event : {left, right})
      if (HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, event)) {
        SetEvent(h);
        CloseHandle(h);
      }
    return 0;
  }
  return DefWindowProcW(hwnd, msg, w, l);
}

static int run(bool second, IAudioClient *output, IAudioRenderClient *render,
               UINT32 size) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = handle;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.lpszClassName = L"ZephpaneAudioProbe";
  if (!RegisterClassW(&wc))
    return 8;
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, second ? right : left);
  if (!event || GetLastError() == ERROR_ALREADY_EXISTS)
    return 9;
  HWND hwnd = CreateWindowW(wc.lpszClassName,
                            second ? L"Zephpane Test B - Right 860 Hz"
                                   : L"Zephpane Test A - Left 520 Hz",
                            WS_OVERLAPPEDWINDOW, second ? 530 : 30, 180, 464,
                            225, nullptr, nullptr, wc.hInstance, nullptr);
  if (!hwnd)
    return 10;
  auto child = [&](LPCWSTR cls, LPCWSTR text, int y, int id) {
    auto h = CreateWindowW(cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP, 15, y,
                           405, 42, hwnd,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           wc.hInstance, nullptr);
    SendMessageW(h, WM_SETFONT,
                 reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),
                 TRUE);
    return h;
  };
  child(L"STATIC",
        second ? L"B    Right only   /   860 Hz   /   -39 dBFS"
               : L"A    Left only   /   520 Hz   /   -39 dBFS",
        10, 100);
  child(L"BUTTON", L"Play A and B for 7 seconds", 52, 101);
  HWND note =
      child(L"STATIC", L"Ready. Silent until clicked. Auto-close in 15 min.",
            112, 102);
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  const auto deadline = std::chrono::steady_clock::now() + 15min;
  constexpr unsigned duration = 48000 * 7;
  unsigned n = duration;
  bool sounding = false;
  check(output->Start());
  while (IsWindow(hwnd) && std::chrono::steady_clock::now() < deadline) {
    MSG msg{};
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessage(&msg);
    }
    if (WaitForSingleObject(event, 0) == WAIT_OBJECT_0) {
      n = 0;
      std::cout << "burst start" << std::endl;
    }
    UINT32 used{};
    check(output->GetCurrentPadding(&used));
    if (used < size) {
      BYTE *data{};
      check(render->GetBuffer(size - used, &data));
      std::fill_n(data, 4 * (size - used), BYTE{});
      auto pcm = reinterpret_cast<short *>(data);
      for (unsigned i = 0; i < size - used && n < duration; ++i, ++n) {
        const auto t = n % 33600;
        if (t >= 12000)
          continue;
        double gain =
            std::min({1., double(t) / 720., double(12000 - t) / 720.});
        double phase =
            2. * std::numbers::pi * (second ? 860. : 520.) * t / 48000.;
        pcm[2 * i + int(second)] =
            short(std::lround(360. * gain * std::sin(phase)));
      }
      check(render->ReleaseBuffer(size - used, 0));
    }
    if (sounding != (n < duration)) {
      sounding = n < duration;
      SetWindowTextW(note, sounding ? L"Playing test pulses..."
                                    : L"Ready. Silent until clicked.");
      if (!sounding)
        std::cout << "burst finished" << std::endl;
    }
    std::this_thread::sleep_for(5ms);
  }
  output->Stop();
  CloseHandle(event);
  if (IsWindow(hwnd))
    DestroyWindow(hwnd);
  return 0;
}
} // namespace probe
