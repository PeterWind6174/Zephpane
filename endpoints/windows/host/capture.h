#pragma once
#include <functional>
#include <memory>
#include <windows.h>
class Capture {
  struct State;
  std::unique_ptr<State> s;

public:
  Capture(HWND window, HMONITOR monitor, bool cursor = true);
  ~Capture();
  // Row pitch may exceed the active content width.
  bool frame(int width, int height,
             const std::function<void(const uint8_t *, int)> &consume);
};
