// Real guard process, isolated directory. No user windows, display writes
// or network changes. The parent must remain alive through both returns.
#include "layout.h"
#include <fstream>
#include <iostream>
#include <winrt/base.h>

namespace fs = std::filesystem;
using winrt::handle;

static bool release(const fs::path &file, bool pending) {
  const auto parent = std::to_wstring(GetCurrentProcessId());
  const auto name = L"Local\\Zephpane.Layout.Test." + parent + L"." + std::to_wstring(pending);
  handle ready{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
  if (!ready || GetLastError() == ERROR_ALREADY_EXISTS)
    return false;
  handle done{CreateEventW(nullptr, TRUE, FALSE, (name + L".done").c_str())};
  if (!done || GetLastError() == ERROR_ALREADY_EXISTS)
    return false;
  wchar_t exe[MAX_PATH]{};
  const auto length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!length || length >= MAX_PATH)
    return false;
  auto command = L"\"" + std::wstring(exe) + L"\" --layout-guard \"" + file.wstring() +
                 L"\" " + parent + L" " + name;
  PROCESS_INFORMATION process{};
  STARTUPINFOW info{sizeof(info)};
  if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                      nullptr, nullptr, &info, &process))
    return false;
  handle child{process.hProcess}, thread{process.hThread};
  if (WaitForSingleObject(ready.get(), 3000) != WAIT_OBJECT_0)
    return false;
  if (pending) {
    std::ofstream marker(file, std::ios::binary);
    if (!(marker << "fixture"))
      return false;
  }
  if (!SetEvent(done.get()))
    return false;
  if (pending) {
    // The session ended, but the guard still has work until recovery.
    if (WaitForSingleObject(child.get(), 150) != WAIT_TIMEOUT || !fs::remove(file))
      return false;
  }
  DWORD code{};
  return WaitForSingleObject(child.get(), 3000) == WAIT_OBJECT_0 &&
         GetExitCodeProcess(child.get(), &code) && code == 0;
}
int wmain(int argc, wchar_t **argv) {
  if (argc == 5 && std::wstring_view(argv[1]) == L"--layout-guard")
    return WindowLayout::guard(argv[2], wcstoul(argv[3], nullptr, 10), argv[4]);
  const auto dir = fs::temp_directory_path() /
      (L"Zephpane-guard-" + std::to_wstring(GetCurrentProcessId()) +
       L"-" + std::to_wstring(GetTickCount64()));
  if (argc != 1 || !fs::create_directory(dir))
    return 6;
  const auto file = dir / L"layout-state.dpapi";
  DWORD before{}, after{};
  const bool ok = release(file, false) && GetProcessHandleCount(GetCurrentProcess(), &before) &&
                  release(file, true) && GetProcessHandleCount(GetCurrentProcess(), &after);
  std::error_code ec;
  fs::remove(file, ec);
  fs::remove(dir, ec);
  std::cout << "guard shutdown=" << ok << " handles=" << before << "->" << after << "\n";
  return ok && !ec && after <= before ? 0 : 7;
}
