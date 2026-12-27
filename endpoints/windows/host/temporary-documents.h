#pragma once
#include "document-types.h"
#include "transfer.h"
#include <array>
#include <vector>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <windows.h>
#include <winrt/base.h>

// The index is local, outside Exchange and separate for each paired Mac.
// Only this host's receipts for newly received temporary documents qualify.
// No recursive deletion, path supplied by the remote, or scan of user files.
class TemporaryDocuments {
  struct Close {
    void operator()(HANDLE h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
  };
  using Handle = std::unique_ptr<void, Close>;
  using Path = std::filesystem::path;
  Path root, index;

  static Handle open(const Path &path, DWORD access, DWORD sharing, bool dir = false,
                     DWORD creation = OPEN_EXISTING) {
    HANDLE h = CreateFileW(path.c_str(), access, sharing, nullptr, creation,
                           FILE_FLAG_OPEN_REPARSE_POINT | (dir ? FILE_FLAG_BACKUP_SEMANTICS : 0),
                           nullptr);
    Handle result(h == INVALID_HANDLE_VALUE ? nullptr : h);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!result || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != dir ||
        (!dir && info.nNumberOfLinks != 1))
      return {};
    return result;
  }
  static std::wstring id(const BY_HANDLE_FILE_INFORMATION &f) {
    return std::to_wstring(f.dwVolumeSerialNumber) + L"-" +
           std::to_wstring(f.nFileIndexHigh) + L"-" + std::to_wstring(f.nFileIndexLow) +
           L"-" + std::to_wstring(f.ftCreationTime.dwHighDateTime) + L"-" +
           std::to_wstring(f.ftCreationTime.dwLowDateTime) + L".tmpref";
  }
  static bool managed(const std::string &path) {
    constexpr std::string_view prefix = "Temporary/Zephpane-";
    return path.starts_with(prefix) && path.size() < 4096 &&
        path.find_first_not_of("0123456789abcdef", prefix.size()) == prefix.size() + 32 &&
        path[prefix.size() + 32] == '/' && path.find('\0') == path.npos &&
        zp_file_valid(path.c_str());
  }
  // Hold every ancestor against rename until the final handle is closed.
  static bool pin(const Path &path, std::vector<Handle> &dirs, bool create = false) {
    if (create) CreateDirectoryW(path.c_str(), nullptr);
    auto h = open(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, true);
    if (!h) return false;
    dirs.push_back(std::move(h));
    return true;
  }
  Path locate(const std::string &name, std::vector<Handle> &dirs, bool create) const {
    if (index.empty() || !managed(name) || !pin(root.parent_path(), dirs) ||
        !pin(index.parent_path(), dirs, create) || !pin(index, dirs, create) ||
        !pin(root, dirs)) return {};
    Path relative = std::wstring(winrt::to_hstring(name));
    if (relative.has_root_path()) return {};
    Path file = root;
    for (const auto &dir : relative.parent_path()) {
      file /= dir;
      if (!pin(file, dirs)) return {};
    }
    return file / relative.filename();
  }
  static bool discard(HANDLE file) {
    FILE_DISPOSITION_INFO info{TRUE};
    return SetFileInformationByHandle(file, FileDispositionInfo, &info, sizeof(info));
  }
  static uint64_t ticks(FILETIME t) {
    return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
  }
public:
  TemporaryDocuments(Path exchange, const std::string &owner) : root(std::move(exchange)) {
    if (root.is_absolute() && root.filename() == L"Exchange" && owner.size() == 64 &&
        owner.find_first_not_of("0123456789abcdef") == owner.npos)
      index = root.parent_path() / L"TemporaryReceipts" / owner;
  }
  void record(const std::string &name) const noexcept {
    if (!name.starts_with("Temporary/Zephpane-")) return;
    try {
      std::vector<Handle> dirs;
      auto file = locate(name, dirs, true);
      if (file.empty()) return;
      auto h = open(file, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
      BY_HANDLE_FILE_INFORMATION info{};
      if (!h || !GetFileInformationByHandle(h.get(), &info)) return;
      auto receipt = open(index / id(info), GENERIC_WRITE | DELETE, 0, false, CREATE_NEW);
      if (!receipt) return;
      DWORD wrote{};
      if (!WriteFile(receipt.get(), name.data(), DWORD(name.size()), &wrote, nullptr) ||
          wrote != name.size()) discard(receipt.get());
    } catch (...) {} // Failure to index is never permission to delete.
  }
  unsigned clean(unsigned days, std::stop_token stop = {}) const noexcept {
    if (!days || !zeph::document::retentionDays(days) || index.empty()) return 0;
    unsigned removed = 0;
    try {
      std::vector<Handle> base;
      if (!pin(root.parent_path(), base) || !pin(index.parent_path(), base) ||
          !pin(index, base)) return 0;
      FILETIME now{};
      GetSystemTimeAsFileTime(&now);
      const auto cutoff = ticks(now) - uint64_t(days) * 864000000000ULL;
      for (auto &entry : std::filesystem::directory_iterator(index)) {
        if (stop.stop_requested()) break;
        if (entry.path().extension() != L".tmpref") continue;
        auto receipt = open(entry.path(), GENERIC_READ | DELETE, 0);
        std::array<char, 4096> bytes;
        DWORD size{};
        if (!receipt || !ReadFile(receipt.get(), bytes.data(), DWORD(bytes.size()), &size, nullptr) ||
            !size || size == bytes.size()) continue;
        std::vector<Handle> dirs;
        auto file = locate(std::string(bytes.data(), size), dirs, false);
        if (file.empty()) continue;
        auto h = open(file, GENERIC_READ | DELETE, 0);
        if (!h) {
          if (GetLastError() == ERROR_FILE_NOT_FOUND) discard(receipt.get());
          continue;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h.get(), &info) || entry.path().filename() != id(info) ||
            ticks(info.ftLastWriteTime) >= cutoff || !ticks(info.ftLastWriteTime) ||
            stop.stop_requested()) continue;
        if (discard(h.get())) {
          discard(receipt.get());
          h.reset();
          ++removed;
          // A single-file send owns one random subdirectory. Windows
          // refuses to remove a nonempty directory. Do not descend into
          // folders imported from the Mac, or touch other user's files.
          if (file.parent_path().parent_path() == root / L"Temporary") {
            dirs.pop_back();
            auto empty = open(file.parent_path(), DELETE | FILE_READ_ATTRIBUTES, 0, true);
            if (empty) discard(empty.get());
          }
        }
      }
    } catch (...) {}
    return removed;
  }
};
