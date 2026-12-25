#pragma once
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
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
  static bool valid(const std::wstring &name) {
    return !name.empty() && name.size() <= 255 && name != L"." && name != L".." &&
           name.find_first_of(L"/\\:") == name.npos && name.find(L'\0') == name.npos &&
           name.back() != L'.' && name.back() != L' ';
  }
  void consider(const RECT &bounds, const std::wstring &name) {
    if (ambiguous || !PtInRect(&bounds, point) || !valid(name))
      return;
    if (!label.empty() && label != name) {
      ambiguous = true;
      label.clear();
      area = {};
    } else {
      label = name;
      area = bounds;
    }
  }
};
struct Target {
  std::filesystem::path directory;
  bool explorer{};
  const wchar_t *problem{};
  bool subfolder{};
  RECT row{}; // Screen coordinates of the matched row, never a pathname.
  bool contains(POINT cursor) const {
    return subfolder && PtInRect(&row, cursor);
  }
  bool sameFolder(const Target &other) const {
    return explorer && other.explorer && !directory.empty() && !problem && !other.problem &&
           directory == other.directory && subfolder == other.subfolder;
  }
};
using Active = std::shared_ptr<std::atomic_bool>;
// Caller owns the view, authorization and epoch. Only OLE and Shell calls run
// off the capture loop. Workers never receive a path from the viewer.
bool explorer(HWND window);
std::future<std::vector<std::filesystem::path>> selection(HWND window, DWORD pid, POINT origin,
                                                          Active active);
std::future<bool> openText(HWND window, DWORD pid, App app, std::filesystem::path directory,
                           std::string name, std::string digest, Active active);
enum class Intent { Drop, CurrentFolder, Preview };
std::future<Target> resolve(HWND window, DWORD pid, POINT point, Active active, Intent intent);
std::future<bool> deliver(HWND window, DWORD pid, POINT point,
                          std::vector<std::filesystem::path> files, Active active);
} // namespace windowdrop
