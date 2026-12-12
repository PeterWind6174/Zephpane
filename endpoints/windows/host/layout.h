#pragma once
#include "catalog.h"
#include <filesystem>
#include <memory>
#include <optional>

// Per-desktop, per-session. A window is never selected by its remote caption.
// All journal identifiers and placements remain on this machine.
class WindowLayout {
  struct State;
  std::unique_ptr<State> state;

public:
  static std::wstring adapter(const Source &display);
  static bool eligible(const Source &display);
  static bool ordinary(const Source &window);
  static int guard(const wchar_t *file, DWORD parent, const wchar_t *ready);
  static bool recover(const std::filesystem::path &file);
  explicit WindowLayout(const std::filesystem::path &directory);
  ~WindowLayout();
  bool begin(const Source &window, const Source &screen,
             const std::wstring &name);
  bool follow(const std::vector<Source> &rows,
              const std::vector<Source> &screens,
              const std::set<std::wstring> &blocked, bool allowMoves);
  bool restore(std::wstring app = {});
  void onTransportLoss(unsigned seconds);
  bool contains(HWND window) const;
  bool active() const;
  std::wstring summary() const;
  std::wstring display() const;
};
