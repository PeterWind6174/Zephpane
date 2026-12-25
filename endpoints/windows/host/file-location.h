#pragma once
#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <windows.h>
#include <winrt/base.h>

// Publish only names relative to an existing, pinned grant. The receiver
// cannot supply a local root or cause a different drive to be opened.
inline std::string grantedFileName(const std::filesystem::path &root,
                                   const std::map<std::string, std::string> &locations,
                                   const std::wstring &path) {
  std::wstring alias;
  size_t matched{};
  auto match = [&](std::wstring dir, const std::string &key) {
    if (dir.empty())
      return;
    if (!dir.ends_with(L'\\'))
      dir.push_back(L'\\');
    if (dir.size() > matched && path.size() > dir.size() &&
        CompareStringOrdinal(path.c_str(), int(dir.size()), dir.c_str(), int(dir.size()),
                             TRUE) == CSTR_EQUAL) {
      matched = dir.size();
      alias = key.empty() ? L"" : std::wstring(winrt::to_hstring(key)) + L"/";
    }
  };
  match(root.wstring(), {});
  if (!matched)
    for (const auto &[key, value] : locations)
      match(std::wstring(winrt::to_hstring(value)), key);
  if (!matched)
    return {};
  auto relative = alias + path.substr(matched);
  std::replace(relative.begin(), relative.end(), L'\\', L'/');
  return winrt::to_string(relative);
}
