#pragma once
#include "catalog.h"
#include <optional>

// A local target identity is authoritative. The viewer supplies only its
// preferred size and the identifier returned by the current catalog.
class VirtualDisplay {
public:
  struct Request {
    unsigned width{}, height{}, backing{}, scale{}; // Mac points, then percentages
    std::wstring identity;
  };
  struct Snapshot {
    wchar_t path[256]{};
    wchar_t adapter[128]{};
    LONG x{}, y{};
    DWORD width{}, height{}, frequency{}, bits{}, orientation{}, flags{};
    UINT dpi{};
    int relative{};
    bool hasScale{}, desktop{}, primary{};
  };
  struct Plan {
    Snapshot original;
    DEVMODEW mode{};
    unsigned percent{};
  };
  struct Info {
    std::wstring name, desktopKey, virtualKey;
    std::vector<unsigned> refreshRates;
    unsigned hz{};
    bool virtualOutput{};
  };
  static Info describe(const Source &screen);
  static std::wstring adapter(const Source &screen);
  static bool eligible(const Source &screen);
  static bool virtualOutput(const Source &screen);
  static std::wstring identity(const Source &screen);
  static std::wstring desktopIdentity(const Source &screen);
  static std::optional<Plan> plan(const Source &screen, const Request &intent,
                                  bool desktop = false);
  static bool apply(const Source &screen, const Plan &plan);
  static bool restore(const Snapshot &snapshot);
  static std::optional<Source> locate(const Snapshot &snapshot);
  static bool valid(const Snapshot &snapshot);
};
