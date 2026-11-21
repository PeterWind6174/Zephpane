#pragma once
#include <cstdint>
#include <functional>
struct CaptureFixture {
  CaptureFixture();
  ~CaptureFixture();
  void green();
  void color(bool green);
  void poll(const std::function<void(int, int, const uint8_t *, int)> &);
  struct Data;
  Data *data;
};
