#pragma once
#include "clipboard.h"

// Private to one test connection. A locally replaced delivery ceases to be
// draggable even when its payload happens to be identical.
struct MemoryBoard final : zeph::ClipboardDevice {
  uint64_t number = 1, delivered = 0;
  int writes{};
  zeph::Clip item{"before"};
  uint64_t sequence() const override { return number; }
  std::optional<zeph::Clip> read(uint32_t rights, bool) override {
    if (number == delivered || !(item.right() & rights))
      return {};
    return item;
  }
  bool write(const zeph::Clip &value, uint64_t expected) override {
    if (number != expected)
      return false;
    item = value;
    ++writes;
    delivered = ++number;
    return true;
  }
  std::optional<zeph::Clip> readDelivery() override {
    if (delivered != number)
      return {};
    return item;
  }
};
