#pragma once
#include "catalog.h"
#include <chrono>
#include <filesystem>
#include <optional>

// A close notification carries only the op of a previously approved open.
// It cannot select a path, editor or Mac destination. Sampling the existing
// catalog avoids injecting hooks in Office and works with reused processes.
class DocumentWatch {
  using Clock = std::chrono::steady_clock;
  std::filesystem::path file;
  std::wstring name, stem;
  HWND editor{};
  DWORD pid{};
  bool locked{}, office{}, titleChanged{};
  int lockedSamples{};
  Clock::time_point started, stable{}, closed{};
  BY_HANDLE_FILE_INFORMATION previous{};
  static bool titleHas(const std::wstring &title, const std::wstring &file) {
    if (file.empty()) return false;
    constexpr std::wstring_view separators = L" \t*•●[]()（）【】–—";
    for (auto pos = title.find(file); pos != std::wstring::npos; pos = title.find(file, pos + 1)) {
      const auto end = pos + file.size();
      if ((!pos || separators.find(title[pos - 1]) != separators.npos) &&
          (end == title.size() || separators.find(title[end]) != separators.npos)) return true;
    }
    return false;
  }
public:
  uint64_t op{};
  std::wstring app;
  DocumentWatch(uint64_t ticket, std::wstring id, std::filesystem::path target,
                std::wstring profile, Clock::time_point now)
      : file(std::move(target)), name(lower(file.filename().wstring())),
        stem(lower(file.stem().wstring())),
        office(profile == L"word" || profile == L"sheet" || profile == L"slides"),
        started(now), op(ticket), app(std::move(id)) {}
  void observe(const Source &s) {
    if (!s.window || !s.pid || s.app != app || s.owner || s.menu || s.systemDialog) return;
    const auto title = lower(s.title);
    if (titleHas(title, name) || (office && titleHas(title, stem))) {
      editor = s.window;
      pid = s.pid;
      titleChanged = false;
      stable = closed = {};
    } else if (office && editor == s.window && pid == s.pid && !title.empty()) {
      titleChanged = true; // Word can keep the same empty application window.
    }
  }
  // true: closed and stable. false: ambiguous, leave manual retrieval available.
  // A disappearing catalog row, a minimization or a tab switch is not an exit.
  std::optional<bool> poll(Clock::time_point now) {
    using namespace std::chrono_literals;
    DWORD owner{};
    const bool alive = editor && GetWindowThreadProcessId(editor, &owner) && owner == pid;
    if (alive && (!titleChanged || IsIconic(editor))) return {};
    // Word can keep an empty frame. A changed title is only a candidate:
    // require exclusive access to a stable file before reporting closure.
    if (alive && now - started < 1s) return {};
    if (!editor && !locked && now - started > 30s) return false;
    if (closed != Clock::time_point{} && now - closed > 30s) return false;
    auto h = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      if (GetLastError() == ERROR_SHARING_VIOLATION) {
        if (++lockedSamples >= 2) locked = true;
      } else {
        lockedSamples = 0;
        if (locked && closed == Clock::time_point{}) closed = now;
      }
      stable = {};
      if (editor && !alive && closed == Clock::time_point{}) closed = now;
      return {};
    }
    BY_HANDLE_FILE_INFORMATION f{};
    const bool ok = GetFileInformationByHandle(h, &f) && f.nNumberOfLinks == 1 &&
        !(f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    CloseHandle(h);
    if (!ok) return false;
    lockedSamples = 0;
    if (!editor && !locked) return {};
    if (closed == Clock::time_point{}) closed = now;
    if (stable == Clock::time_point{} || previous.nFileIndexHigh != f.nFileIndexHigh ||
        previous.nFileIndexLow != f.nFileIndexLow || previous.nFileSizeHigh != f.nFileSizeHigh ||
        previous.nFileSizeLow != f.nFileSizeLow ||
        CompareFileTime(&previous.ftLastWriteTime, &f.ftLastWriteTime) != 0) {
      previous = f;
      stable = now;
      return {};
    }
    if (now - stable < 950ms) return {};
    return true;
  }
};
