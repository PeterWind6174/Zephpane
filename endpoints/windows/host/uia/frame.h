#pragma once
#include <windows.h>

namespace zeph::uia {
// The catalog and input target are the outer frame. Only the single visible
// packaged child may be used as the root of an accessibility query.
struct Content {
  HWND window{};
  DWORD pid{};
  bool operator==(const Content &) const = default;
};
inline bool hasClass(HWND window, const wchar_t *expected) {
  wchar_t name[128]{};
  return GetClassNameW(window, name, 128) && !wcscmp(name, expected);
}
inline Content framedContent(HWND root) {
  struct Search {
    HWND root;
    Content found;
    unsigned count;
  } search{root, {}, 0};
  if (hasClass(root, L"ApplicationFrameWindow")) {
    EnumChildWindows(
        root,
        [](HWND h, LPARAM context) -> BOOL {
          auto &s = *reinterpret_cast<Search *>(context);
          if (IsWindowVisible(h) &&
              hasClass(h, L"Windows.UI.Core.CoreWindow") &&
              GetAncestor(h, GA_ROOT) == s.root) {
            ++s.count;
            s.found.window = h;
            GetWindowThreadProcessId(h, &s.found.pid);
          }
          return s.count < 2;
        },
        reinterpret_cast<LPARAM>(&search));
  }
  return search.count == 1 && search.found.pid ? search.found : Content{};
}
} // namespace zeph::uia
