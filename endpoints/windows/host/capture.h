#pragma once
#include <chrono>
#include <functional>
#include <memory>
#include <windows.h>
class Capture {
  struct Device;
  struct State;
  struct Pending;
  std::unique_ptr<State> direct;
  Pending *pending{};
  State *s{};
  Capture();

public:
  // Owned by one host session and used only by its capture thread. Keep the
  // D3D device between tracks, never a capture item, frame pool or texture.
  class Context {
    friend class Capture;
    std::shared_ptr<Device> device;

  public:
    Context() = default;
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    void clear() { device.reset(); }
  };
  // A reference names a window only. A new session and an empty frame
  // pool are always required before any pixels can be read.
  struct Target;
  using WindowRef = std::shared_ptr<Target>;
  struct Display {
    HMONITOR monitor{};
    bool hdr{}, hdrKnown{}, hdrSupported{};
    unsigned bits{}, hz{};
    float peak{}, full{}, white{1.f};
  };
  static Display display(HMONITOR monitor);
  enum class Format { SDR, ToneMap, PQ10 };
  Capture(HWND window, HMONITOR monitor, bool cursor = true,
          Context *context = nullptr, WindowRef previous = {},
          Format format = Format::SDR, float white = 1.f);
  // Live sharing never waits for the Windows capture service to open or
  // close an item. One-off callers retain synchronous construction.
  static std::unique_ptr<Capture> start(HWND window, HMONITOR monitor, bool cursor,
                                        Context &context, WindowRef previous = {},
                                        Format format = Format::SDR, float white = 1.f);
  bool ready();
  ~Capture();
  WindowRef windowRef() const;
  // Hold at most one frame on its capture thread until the next scheduled
  // readback. This never maps GPU memory or submits an extra video frame.
  void latest();
  // When reading() is true retry frame() on the next control poll.
  bool reading() const;
  std::chrono::steady_clock::time_point sampleTime() const;
  // Row pitch may exceed the active content width.
  bool frame(int width, int height,
             const std::function<void(const uint8_t *, int)> &consume,
             bool yieldToInput = false, bool refreshStill = false);
};
