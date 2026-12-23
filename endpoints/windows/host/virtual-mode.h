#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string_view>

namespace zeph::hd {
// CCD reports a Win32 status directly. Never interpret GetLastError() after
// ChangeDisplaySettingsExW as a CCD status (that API returns DISP_CHANGE_*).
struct DisplayStatus {
  bool configurationError{};
  constexpr bool ok(long status) {
    configurationError |= status == 1610; // ERROR_BAD_CONFIGURATION
    return status == 0;
  }
};
template <class Restore, class Wait>
constexpr bool restoreDisplay(Restore attempt, Wait wait) {
  DisplayStatus first;
  if (attempt(first))
    return true;
  if (!first.configurationError)
    return false;
  wait(1200);
  DisplayStatus retry;
  return attempt(retry);
}
// Match the display adapter, never a monitor label supplied via EDID. The
// Windows source must also have a unique, active target (no cloned outputs).
constexpr bool legacyAdapter(std::wstring_view name) {
  return name == L"zako display adapter" || name == L"gameviewer virtual display adapter";
}
constexpr bool virtualAdapter(std::wstring_view name) {
  return legacyAdapter(name) || name == L"virtual display driver" || name == L"mttvdd" ||
         name == L"mttvdd device" || name == L"virtual display driver (hdr)" ||
         name == L"iddsampledriver" || name == L"iddsampledriver device" ||
         name == L"indirect display driver sample";
}
constexpr bool virtualAdapter(std::wstring_view name, std::wstring_view device,
                              bool indirectVirtual) {
  if (!virtualAdapter(name) || device.starts_with(L"pci\\") || device.starts_with(L"usb\\"))
    return false;
  // Some IDDs advertise an HDMI or indirect-wired connector. In that case
  // require the software device root in addition to the exact INF name.
  return indirectVirtual || device.starts_with(L"root\\") || device.starts_with(L"swd\\") ||
         device == L"mttvdd" || device == L"iddsampledriver" || legacyAdapter(name);
}
constexpr unsigned reportedHz(unsigned value) {
  return value == 59 || value == 119 ? value + 1 : value;
}
constexpr std::array scales{100,125,150,175,200,225,250,300,350,400,450,500};
constexpr int percent(int index) {
  return index >= 0 && index < int(scales.size()) ? scales[index] : 0;
}
constexpr int scaleIndex(unsigned dpi) {
  for (int i = 0; i < int(scales.size()); ++i)
    if (dpi == unsigned(scales[i]) * 96 / 100)
      return i;
  return -1;
}
constexpr bool validRequest(unsigned width, unsigned height, unsigned backing, unsigned scale) {
  return width >= 640 && width <= 8192 && height >= 480 && height <= 8192 &&
         backing >= 100 && backing <= 300 &&
         (scale == 0 || scale == 100 || scale == 125 || scale == 150 ||
          scale == 175 || scale == 200);
}
// Compare normalized errors on each axis. A close aspect match avoids
// needlessly shrinking an entire Mac-sized work area to fit a window.
constexpr uint64_t modeScore(int w, int h, int hz, int wantW, int wantH, int oldHz) {
  if (w < 1024 || h < 720 || w > 4096 || h > 4096 || int64_t(w)*h > 4096*2304 ||
      hz < 24 || hz > 360 || wantW < 1 || wantH < 1)
    return std::numeric_limits<uint64_t>::max();
  auto diff = [](int64_t a, int64_t b) { return a > b ? a - b : b - a; };
  const auto dx = diff(w, wantW)*10000/wantW, dy = diff(h, wantH)*10000/wantH;
  return dx + dy + diff(int64_t(w)*wantH, int64_t(h)*wantW)*6000/(int64_t(wantW)*wantH)
         + 3*diff(hz, oldHz) + (hz < 50 && oldHz >= 50 ? 3000 : 0);
}
// An entire desktop should fit the Mac without trading a small increase
// in pixel count for large bars. Admit 16:10 on a notched Mac, but not
// 16:9 when 16:10 was requested. Never turn a 60 Hz screen into 30 Hz.
constexpr uint64_t desktopScore(int w, int h, int hz, int wantW, int wantH, int oldHz) {
  constexpr auto skip = std::numeric_limits<uint64_t>::max();
  const auto base = modeScore(w, h, hz, wantW, wantH, oldHz);
  if (base == skip || (oldHz >= 50 && hz < 50))
    return skip;
  const int64_t error = int64_t(w) * wantH - int64_t(h) * wantW;
  const auto ratio = (error < 0 ? -error : error) * 10000 / (int64_t(h) * wantW);
  return ratio > 500 ? skip : base + 8 * ratio;
}
} // namespace zeph::hd
