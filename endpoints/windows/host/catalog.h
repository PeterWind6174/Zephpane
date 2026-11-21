#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>
#include <windows.h>
struct App {
  std::wstring id, name, exe, launch, icon;
};
struct Source {
  HWND window{};
  HMONITOR monitor{};
  HWND owner{};
  DWORD pid{};
  std::wstring app, title, display;
  RECT rect{};
  UINT dpi = 96;
  bool primary = false, menu = false;
};
std::wstring lower(std::wstring);
std::vector<Source> displays();
std::map<std::wstring, App> applications();
std::vector<Source> windows(std::map<std::wstring, App> &apps,
                            const std::set<std::wstring> &blacklist);
bool blocked(const App &, const std::set<std::wstring> &);
bool interactiveDesktop();
bool launchApp(const App &);
