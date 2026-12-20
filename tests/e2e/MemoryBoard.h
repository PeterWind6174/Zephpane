#pragma once
#include "clipboard.h"

// Private to one test connection. A locally replaced delivery ceases to be
// draggable even when its payload happens to be identical.
struct MemoryBoard final : zeph::ClipboardDevice {
  uint64_t number = 1, delivered = 0;
  int writes{};
  // A delivery is intentionally distinct from a copy made locally. Pasting
  // back into the sending host must ignore delivered file URLs.
  std::vector<std::string> paths;
  zeph::Clip item{"before"};
  uint64_t sequence() const override { return number; }
  std::optional<zeph::Clip> read(uint32_t rights, bool) override {
    if (!paths.empty() || number == delivered || !(item.right() & rights))
      return {};
    return item;
  }
  bool write(const zeph::Clip &value, uint64_t expected) override {
    if (number != expected)
      return false;
    paths.clear();
    item = value;
    ++writes;
    delivered = ++number;
    return true;
  }
  bool writePaths(const std::vector<std::string> &value, uint64_t expected) override {
    if (!expected || expected != number || value.empty() || value.size() > 32)
      return false;
    for (const auto &path : value)
      if (path.empty() || path.front() != '/')
        return false;
    item = {};
    paths = value;
    ++writes;
    delivered = ++number;
    return true;
  }
  std::optional<zeph::Clip> readDelivery() override {
    if (!paths.empty() || delivered != number)
      return {};
    return item;
  }
};
