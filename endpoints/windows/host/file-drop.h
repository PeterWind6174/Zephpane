#pragma once
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>

namespace windowdrop {
struct Target {
  std::filesystem::path directory;
  bool explorer{};
};
using Active = std::shared_ptr<std::atomic_bool>;
// Caller owns the view, authorization and epoch. Only OLE and Shell calls run
// off the capture loop. Workers never receive a path from the viewer.
std::future<Target> resolve(HWND window, DWORD pid, POINT point, Active active);
std::future<bool> deliver(HWND window, DWORD pid, POINT point,
                          std::vector<std::filesystem::path> files, Active active);
} // namespace windowdrop
