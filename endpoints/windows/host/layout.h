#pragma once
#include "catalog.h"
#include <filesystem>
#include <memory>
#include <optional>

class LayoutRecovery;

// Per-desktop, per-session. A window is never selected by its remote caption.
// All journal identifiers and placements remain on this machine.
class WindowLayout {
  struct State;
  std::shared_ptr<State> state;
  LayoutRecovery *recovery;

public:
  static std::wstring adapter(const Source &display);
  static bool eligible(const Source &display);
  static bool ordinary(const Source &window);
  static int guard(const wchar_t *file, DWORD parent, const wchar_t *ready);
  static void recoverOnStart(const std::filesystem::path &directory,
                             LayoutRecovery &recovery);
  explicit WindowLayout(const std::filesystem::path &directory,
                        LayoutRecovery *recovery = nullptr);
  WindowLayout(const WindowLayout &) = delete;
  WindowLayout &operator=(const WindowLayout &) = delete;
  void prepareShare();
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
