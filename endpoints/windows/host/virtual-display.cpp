#include "virtual-display.h"
#include "virtual-mode.h"
#include <algorithm>
#include <cwchar>
#include <cstdlib>
#include <limits>

namespace {
using Snapshot = VirtualDisplay::Snapshot;
using zeph::hd::DisplayStatus;
static_assert(ERROR_BAD_CONFIGURATION == 1610);
using zeph::hd::percent;
using zeph::hd::virtualAdapter;
struct Endpoint {
  LUID luid{};
  UINT32 source{};
  std::wstring path, adapter;
  bool primary{}, virtualOutput{};
  std::wstring name;
};

DISPLAY_DEVICEW adapterDevice(const Source &s) {
  DISPLAY_DEVICEW dd{sizeof(dd)};
  for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
    if (s.display == dd.DeviceName && (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
        !(dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER))
      return dd;
    dd = {sizeof(dd)};
  }
  return {};
}
std::optional<Endpoint> endpoint(const Source &s, DisplayStatus &status) {
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (!s.monitor || s.window || s.display.empty() || !GetMonitorInfoW(s.monitor, &info) ||
      s.display != info.szDevice || bool(info.dwFlags & MONITORINFOF_PRIMARY) != s.primary)
    return {};
  UINT32 count{}, total{};
  if (!status.ok(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &count, &total)) ||
      !count || count > 128 || !total || total > 512)
    return {};
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(total);
  if (!status.ok(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths.data(), &total,
                                    modes.data(), nullptr)))
    return {};
  std::optional<Endpoint> result;
  for (UINT32 i = 0; i < count; ++i) {
    const auto &p = paths[i];
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name),
                   p.sourceInfo.adapterId, p.sourceInfo.id};
    if (!status.ok(DisplayConfigGetDeviceInfo(&name.header)))
      return {};
    if (s.display != name.viewGdiDeviceName)
      continue;
    // Cloned outputs share one source and cannot be tuned independently.
    if (result)
      return {};
    DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
    target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target),
                     p.targetInfo.adapterId, p.targetInfo.id};
    if (!status.ok(DisplayConfigGetDeviceInfo(&target.header)))
      return {};
    std::wstring path = target.monitorDevicePath;
    if (path.empty()) {
      DISPLAY_DEVICEW dd{sizeof(dd)};
      if (!EnumDisplayDevicesW(s.display.c_str(), 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME))
        return {};
      path = dd.DeviceID;
    }
    const auto device = adapterDevice(s);
    auto adapter = lower(device.DeviceString);
    if (adapter.empty() || adapter.size() >= 128 || path.empty() || path.size() >= 256)
      return {};
    const bool virtualOutput = virtualAdapter(adapter, lower(device.DeviceID),
        p.targetInfo.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL);
    result = Endpoint{p.sourceInfo.adapterId, p.sourceInfo.id, lower(path), adapter,
                      s.primary, virtualOutput, device.DeviceString};
  }
  return result;
}
std::optional<Endpoint> endpoint(const Source &s) {
  DisplayStatus status;
  return endpoint(s, status);
}
std::wstring tag(const Endpoint &device) {
  // A stable, non-secret UI key. Keep the full local path in the DPAPI
  // snapshot and compare that path again immediately before each operation.
  uint64_t id = 14695981039346656037ull;
  for (auto c : device.adapter + L"|" + device.path)
    id = (id ^ uint16_t(c)) * 1099511628211ull;
  return L"vd-" + std::to_wstring(id);
}
bool same(const Endpoint &device, const Snapshot &saved) {
  return device.path == saved.path && device.adapter == saved.adapter &&
         (device.virtualOutput || (saved.desktop && !saved.hasScale)) &&
         device.primary == saved.primary;
}
std::optional<Source> locateSnapshot(const Snapshot &saved, DisplayStatus &status) {
  if (!VirtualDisplay::valid(saved))
    return {};
  std::optional<Source> match;
  for (const auto &s : displays()) {
    auto e = endpoint(s, status);
    if (status.configurationError)
      return {};
    if (e && same(*e, saved)) {
      if (match)
        return {};
      match = s;
    }
  }
  return match;
}
std::wstring displayKey(const Endpoint &device) {
  return (device.primary ? L"main-" : L"desk-") + tag(device);
}
bool current(const Source &s, DEVMODEW &mode) {
  mode = {};
  mode.dmSize = sizeof(mode);
  return EnumDisplaySettingsExW(s.display.c_str(), ENUM_CURRENT_SETTINGS, &mode, 0) &&
         mode.dmBitsPerPel == 32 && mode.dmDisplayFrequency > 1 &&
         mode.dmPelsWidth && mode.dmPelsHeight;
}
bool equalMode(const DEVMODEW &a, const DEVMODEW &b) {
  return a.dmPosition.x == b.dmPosition.x && a.dmPosition.y == b.dmPosition.y &&
         a.dmDisplayOrientation == b.dmDisplayOrientation && a.dmBitsPerPel == b.dmBitsPerPel &&
         a.dmPelsWidth == b.dmPelsWidth && a.dmPelsHeight == b.dmPelsHeight &&
         a.dmDisplayFrequency == b.dmDisplayFrequency && a.dmDisplayFlags == b.dmDisplayFlags;
}
DEVMODEW originalMode(const Snapshot &s) {
  DEVMODEW m{};
  m.dmSize = sizeof(m);
  m.dmPelsWidth = s.width;
  m.dmPelsHeight = s.height;
  m.dmPosition = {s.x, s.y};
  m.dmBitsPerPel = s.bits;
  m.dmDisplayFrequency = s.frequency;
  m.dmDisplayOrientation = s.orientation;
  m.dmDisplayFlags = s.flags;
  m.dmFields = DM_POSITION | DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT |
               DM_DISPLAYFREQUENCY | DM_DISPLAYORIENTATION | DM_DISPLAYFLAGS;
  return m;
}
// Windows exposes these two source-relative DPI packets on some builds.
// They are not a public SDK contract. Refuse custom scales, unexpected
// ranges and disagreement with a physical-pixel per-monitor DPI reading.
struct Scale {
  DISPLAYCONFIG_DEVICE_INFO_HEADER header{};
  INT32 minimum{}, value{}, maximum{};
};
std::optional<Scale> readScale(const Endpoint &e, unsigned dpi, DisplayStatus &status) {
  Scale p;
  p.header = {static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3), sizeof(p), e.luid, e.source};
  if (!status.ok(DisplayConfigGetDeviceInfo(&p.header)) ||
      p.minimum > 0 || p.maximum < 0 || p.minimum < -11 || p.maximum > 11 ||
      !percent(p.maximum - p.minimum) || p.value < p.minimum || p.value > p.maximum ||
      zeph::hd::scaleIndex(dpi) != p.value - p.minimum)
    return {};
  return p;
}
bool setScale(const Snapshot &saved, unsigned dpi, bool restoring, DisplayStatus &status) {
  if (!saved.hasScale)
    return true; // Physical desktop matching never changes Windows' DPI.
  auto screen = locateSnapshot(saved, status);
  if (!screen)
    return false;
  auto e = endpoint(*screen, status);
  if (!e || !same(*e, saved))
    return false;
  auto range = readScale(*e, screen->dpi, status);
  if (screen->dpi == dpi && (!restoring || !saved.hasScale ||
                             (range && range->value == saved.relative)))
    return true;
  const int index = zeph::hd::scaleIndex(dpi);
  if (!range || !saved.hasScale || index < 0 || index > range->maximum - range->minimum)
    return false;
  const int rel = index + range->minimum;
  if (restoring && rel != saved.relative)
    return false;
  struct Change {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    INT32 value;
  } request{{static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4), sizeof(Change),
             e->luid, e->source}, rel};
  if (!status.ok(DisplayConfigSetDeviceInfo(&request.header)))
    return false;
  for (int i = 0; i < 14; ++i) {
    Sleep(24);
    screen = locateSnapshot(saved, status);
    if (status.configurationError)
      return false;
    if (screen && screen->dpi == dpi) {
      auto latest = endpoint(*screen, status);
      if (!latest || !same(*latest, saved))
        return false;
      auto check = readScale(*latest, dpi, status);
      if (check && check->value == rel)
        return true;
    }
  }
  return false;
}
bool clearOfOthers(const Source &s, const DEVMODEW &mode, const std::vector<Source> &all) {
  RECT box{mode.dmPosition.x, mode.dmPosition.y,
           mode.dmPosition.x + LONG(mode.dmPelsWidth), mode.dmPosition.y + LONG(mode.dmPelsHeight)};
  bool attached = all.size() == 1 && all.front().display == s.display;
  for (const auto &o : all) {
    if (o.display == s.display)
      continue;
    RECT overlap;
    if (IntersectRect(&overlap, &box, &o.rect))
      return false;
    const auto &r = o.rect;
    attached |= ((box.left == r.right || box.right == r.left) &&
                 box.top < r.bottom && box.bottom > r.top) ||
                ((box.top == r.bottom || box.bottom == r.top) &&
                 box.left < r.right && box.right > r.left);
  }
  return attached;
}
bool switchMode(const Snapshot &saved, DEVMODEW mode, DisplayStatus &status) {
  const auto screen = locateSnapshot(saved, status);
  DEVMODEW old;
  if (!screen || !current(*screen, old))
    return false;
  if (equalMode(old, mode))
    return true;
  if (old.dmDisplayOrientation != mode.dmDisplayOrientation ||
      !clearOfOthers(*screen, mode, displays()))
    return false;
  const auto device = screen->display.c_str();
  if (ChangeDisplaySettingsExW(device, &mode, nullptr, CDS_TEST, nullptr) != DISP_CHANGE_SUCCESSFUL)
    return false;
  auto e = endpoint(*screen, status);
  if (!e || !same(*e, saved) ||
      ChangeDisplaySettingsExW(device, &mode, nullptr, 0, nullptr) != DISP_CHANGE_SUCCESSFUL)
    return false;
  for (int i = 0; i < 15; ++i) {
    Sleep(24);
    auto after = locateSnapshot(saved, status);
    if (status.configurationError)
      return false;
    DEVMODEW actual;
    if (after && current(*after, actual) && equalMode(actual, mode))
      return true;
  }
  return false;
}
} // namespace

std::wstring VirtualDisplay::adapter(const Source &s) {
  return adapterDevice(s).DeviceString;
}
VirtualDisplay::Info VirtualDisplay::describe(const Source &screen) {
  Info info;
  const auto e = endpoint(screen);
  if (!e)
    return info;
  info.desktopKey = displayKey(*e);
  info.virtualOutput = e->virtualOutput;
  if (!info.virtualOutput)
    return info;
  info.name = e->name;
  info.virtualKey = tag(*e);
  DEVMODEW mode{};
  if (!current(screen, mode))
    return info;
  info.hz = zeph::hd::reportedHz(mode.dmDisplayFrequency);
  auto &rates = info.refreshRates;
  rates.push_back(info.hz);
  for (DWORD index = 0; index < 4096; ++index) {
    DEVMODEW candidate{};
    candidate.dmSize = sizeof(candidate);
    if (!EnumDisplaySettingsExW(screen.display.c_str(), index, &candidate, 0))
      break;
    if (candidate.dmPelsWidth == mode.dmPelsWidth && candidate.dmPelsHeight == mode.dmPelsHeight &&
        candidate.dmBitsPerPel == mode.dmBitsPerPel && candidate.dmDisplayFlags == mode.dmDisplayFlags &&
        candidate.dmDisplayOrientation == mode.dmDisplayOrientation &&
        candidate.dmDisplayFrequency >= 10 && candidate.dmDisplayFrequency <= 1000)
      rates.push_back(zeph::hd::reportedHz(candidate.dmDisplayFrequency));
  }
  std::sort(rates.begin(), rates.end());
  rates.erase(std::unique(rates.begin(), rates.end()), rates.end());
  return info;
}
bool VirtualDisplay::eligible(const Source &s) {
  return !s.primary && virtualOutput(s);
}
bool VirtualDisplay::virtualOutput(const Source &s) {
  auto e = endpoint(s);
  return e && e->virtualOutput;
}
std::wstring VirtualDisplay::identity(const Source &screen) {
  auto e = endpoint(screen);
  return e && !e->primary && e->virtualOutput ? tag(*e) : std::wstring{};
}
std::wstring VirtualDisplay::desktopIdentity(const Source &screen) {
  auto e = endpoint(screen);
  return e ? displayKey(*e) : std::wstring{};
}
bool VirtualDisplay::valid(const Snapshot &s) {
  return s.path[0] && !s.path[255] && s.adapter[0] && !s.adapter[127] &&
         (s.desktop || (!s.primary && virtualAdapter(s.adapter))) &&
         (!s.hasScale || (!s.primary && virtualAdapter(s.adapter))) &&
         s.width >= 640 && s.width <= 16384 && s.height >= 480 && s.height <= 16384 &&
         s.bits == 32 && s.frequency >= 2 && s.frequency <= 1000 && s.orientation <= 3 &&
         s.x >= -65536 && s.x <= 65536 && s.y >= -65536 && s.y <= 65536 &&
         s.dpi >= 96 && s.dpi <= 960 && s.relative >= -11 && s.relative <= 11;
}
std::optional<Source> VirtualDisplay::locate(const Snapshot &saved) {
  DisplayStatus status;
  return locateSnapshot(saved, status);
}

std::optional<VirtualDisplay::Plan> VirtualDisplay::plan(const Source &screen, const Request &r,
                                                        bool desktop) {
  using namespace zeph::hd;
  if (!validRequest(r.width, r.height, r.backing, r.scale))
    return {};
  auto e = endpoint(screen);
  DEVMODEW old;
  if (!e || !current(screen, old) ||
      (desktop ? displayKey(*e) != r.identity
               : (e->primary || !e->virtualOutput || tag(*e) != r.identity)))
    return {};
  Plan p{};
  auto &s = p.original;
  s.desktop = desktop;
  s.primary = screen.primary;
  wcscpy_s(s.path, e->path.c_str());
  wcscpy_s(s.adapter, e->adapter.c_str());
  s.x = old.dmPosition.x;
  s.y = old.dmPosition.y;
  s.width = old.dmPelsWidth;
  s.height = old.dmPelsHeight;
  s.bits = old.dmBitsPerPel;
  s.frequency = old.dmDisplayFrequency;
  s.orientation = old.dmDisplayOrientation;
  s.flags = old.dmDisplayFlags;
  s.dpi = screen.dpi;
  DisplayStatus status;
  const auto range = !s.primary && e->virtualOutput ? readScale(*e, s.dpi, status) : std::nullopt;
  if (!valid(s) || (!range && !desktop))
    return {};
  s.hasScale = range.has_value();
  if (range)
    s.relative = range->value;
  const auto exact = originalMode(s);
  auto original = exact;
  if (ChangeDisplaySettingsExW(screen.display.c_str(), &original, nullptr, CDS_TEST, nullptr)
      != DISP_CHANGE_SUCCESSFUL)
    return {};
  p.mode = exact;
  const auto all = displays();
  const int width = MulDiv(r.width, r.backing, 100), height = MulDiv(r.height, r.backing, 100);
  const auto rank = desktop ? desktopScore : modeScore;
  auto best = rank(s.width, s.height, s.frequency, width, height, s.frequency);
  for (DWORD i = 0; i < 4096; ++i) {
    DEVMODEW choice{};
    choice.dmSize = sizeof(choice);
    if (!EnumDisplaySettingsExW(screen.display.c_str(), i, &choice, 0))
      break;
    if (choice.dmBitsPerPel != s.bits || choice.dmDisplayOrientation != s.orientation ||
        choice.dmDisplayFlags != s.flags)
      continue;
    auto score = rank(choice.dmPelsWidth, choice.dmPelsHeight, choice.dmDisplayFrequency,
                      width, height, s.frequency);
    if (score >= best)
      continue;
    auto m = exact;
    m.dmPelsWidth = choice.dmPelsWidth;
    m.dmPelsHeight = choice.dmPelsHeight;
    m.dmDisplayFrequency = choice.dmDisplayFrequency;
    // Keep the common edge fixed on a left/top secondary as well.
    if (screen.rect.right <= 0)
      m.dmPosition.x = screen.rect.right - LONG(m.dmPelsWidth);
    if (screen.rect.bottom <= 0)
      m.dmPosition.y = screen.rect.bottom - LONG(m.dmPelsHeight);
    if (!clearOfOthers(screen, m, all))
      continue;
    if (ChangeDisplaySettingsExW(screen.display.c_str(), &m, nullptr, CDS_TEST, nullptr)
            != DISP_CHANGE_SUCCESSFUL)
      continue;
    best = score;
    p.mode = m;
  }
  if (desktop && best == std::numeric_limits<uint64_t>::max())
    return {};
  if (!range) {
    p.percent = (s.dpi * 100 + 48) / 96;
    return p;
  }
  const auto desired = r.scale ? r.scale : r.backing;
  p.percent = 100;
  for (int index = 0; index <= range->maximum - range->minimum; ++index) {
    const int candidate = percent(index);
    if (std::abs(candidate - int(desired)) < std::abs(int(p.percent) - int(desired)))
      p.percent = candidate;
  }
  return p;
}
bool VirtualDisplay::apply(const Source &screen, const Plan &p) {
  DisplayStatus status;
  auto e = endpoint(screen);
  DEVMODEW before;
  if (!valid(p.original) || !e || !same(*e, p.original) || !current(screen, before) ||
      !equalMode(before, originalMode(p.original)) || !switchMode(p.original, p.mode, status))
    return false;
  return setScale(p.original, p.percent * 96 / 100, false, status);
}
bool VirtualDisplay::restore(const Snapshot &s) {
  return zeph::hd::restoreDisplay([&](DisplayStatus &status) {
    // Always resolve the unique source and its path again after a topology
    // transition. Never reuse the previous HMONITOR, adapter ID or DPI range.
    if (!valid(s) || !switchMode(s, originalMode(s), status) ||
        !setScale(s, s.dpi, true, status))
      return false;
    auto after = locateSnapshot(s, status);
    DEVMODEW check;
    return after && (!s.hasScale || after->dpi == s.dpi) && current(*after, check) &&
           equalMode(check, originalMode(s));
  }, [](unsigned ms) { Sleep(ms); });
}
