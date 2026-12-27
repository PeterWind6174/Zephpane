#pragma once
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct App;
namespace windowdrop {
// One row in the visible shell pane must cover the actual mouse point.
// A UIA provider's display label is not a path.
struct RowHit {
  POINT point;
  std::wstring label;
  bool ambiguous{};
  RECT area{};
  bool listBackground{};
  int inspectedRows{-1};
  // A failed provider query has no label either. Accept a background drop
  // only for a direct list hit, an empty folder, or a complete miss.
  bool blank(int shellRows) const {
    return !ambiguous && label.empty() &&
           (listBackground || shellRows == 0 || (shellRows > 0 && inspectedRows == shellRows));
  }
  static bool valid(const std::wstring &name) {
    return !name.empty() && name.size() <= 255 && name != L"." && name != L".." &&
           name.find_first_of(L"/\\:*?\"<>|") == name.npos && name.find(L'\0') == name.npos &&
           name.back() != L'.' && name.back() != L' ';
  }
  void unresolved() {
    ambiguous = true;
    label.clear();
    area = {};
  }
  void consider(const RECT &bounds, const std::wstring &name) {
    if (ambiguous || !PtInRect(&bounds, point))
      return;
    if (!valid(name) || (!label.empty() && label != name)) {
      unresolved();
    } else {
      label = name;
      area = bounds;
    }
  }
};
struct TabCandidate {
  HWND pane{};
  HWND tab{};
  bool pointMatchesPane{};
  bool pointMatchesTab{};
};
// Pick the single active Explorer tab view without relying on IShellWindows
// enumeration order. Return -1 whenever multiple tabs conflict or remain
// ambiguous so a drop or drag selection is aborted instead of hitting the
// wrong tab.
inline int pickActiveTab(const std::vector<TabCandidate> &candidates, HWND topTab,
                         bool hasPoint, HWND hitTab = nullptr) {
  if (candidates.empty() || (hitTab && topTab && hitTab != topTab))
    return -1;
  const HWND visibleTab = hitTab ? hitTab : topTab;
  auto uniqueMatch = [&](auto pred) {
    int found = -1;
    for (int i = 0; i < int(candidates.size()); ++i) {
      if (!pred(candidates[i]))
        continue;
      if (found >= 0)
        return -2; // ambiguous
      found = i;
    }
    return found;
  };
  if (hasPoint) {
    const int byPane = uniqueMatch([](const TabCandidate &c) { return c.pointMatchesPane; });
    if (byPane == -2)
      return -1;
    if (byPane >= 0) {
      if (visibleTab && candidates[byPane].tab != visibleTab)
        return -1;
      return byPane;
    }
    const int byTab = uniqueMatch([](const TabCandidate &c) { return c.pointMatchesTab; });
    if (byTab == -2)
      return -1;
    if (byTab >= 0) {
      if (visibleTab && candidates[byTab].tab != visibleTab)
        return -1;
      return byTab;
    }
  }
  // Only a legacy, untabbed frame may use a single pane without a tab hit.
  if (!visibleTab)
    return candidates.size() == 1 && !candidates.front().tab ? 0 : -1;
  const int byTop = uniqueMatch([visibleTab](const TabCandidate &c) { return c.tab == visibleTab; });
  return byTop >= 0 ? byTop : -1;
}
struct Target {
  std::filesystem::path directory;
  bool explorer{};
  const wchar_t *problem{};
  bool subfolder{};
  RECT row{}; // Screen coordinates of the matched row, never a pathname.
  HWND pane{};
  bool contains(POINT cursor) const {
    return subfolder && PtInRect(&row, cursor);
  }
  bool sameFolder(const Target &other) const {
    return explorer && other.explorer && !directory.empty() && !problem && !other.problem &&
           directory == other.directory && subfolder == other.subfolder &&
           pane && pane == other.pane;
  }
};
using Active = std::shared_ptr<std::atomic_bool>;
// Caller owns the view, authorization and epoch. Only OLE and Shell calls run
// off the capture loop. Workers never receive a path from the viewer.
bool explorer(HWND window);
struct Selection {
  std::vector<std::filesystem::path> files;
  bool ambiguous{};
};
std::future<Selection> selection(HWND window, DWORD pid, POINT origin, Active active);
std::future<bool> openText(HWND window, DWORD pid, App app, std::filesystem::path directory,
                           std::string name, std::string digest, Active active);
enum class Intent { Drop, CurrentFolder, Preview };
std::future<Target> resolve(HWND window, DWORD pid, POINT point, Active active, Intent intent);
std::future<bool> deliver(HWND window, DWORD pid, POINT point,
                          std::vector<std::filesystem::path> files, Active active);
// Bounded MTA UIA lookup used only when WM_NCHITTEST reports HTCAPTION on a
// left press. Distinguishes custom-chrome buttons/tabs from blank drag strips.
std::optional<LRESULT> refineCaption(HWND window, DWORD pid, POINT point);
} // namespace windowdrop
