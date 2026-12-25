#pragma once
#include "catalog.h"
#include "virtual-display.h"
#include <filesystem>
#include <map>
#include <memory>
#include <optional>

class LayoutRecovery;

// Per-desktop, per-session. A window is never selected by its remote caption.
// All journal identifiers and placements remain on this machine.
class WindowLayout {
  struct State;
  struct Change;
  std::shared_ptr<State> state;
  LayoutRecovery *recovery;
  std::unique_ptr<Change> pending;
  std::unique_ptr<Change> snapshotChange() const;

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
  // Null target returns the full HD layout. A true start is not an
  // acknowledgement. Only pollChange() returns the actual outcome.
  bool startChange(const Source *screen = nullptr, VirtualDisplay::Request request = {});
  // Null target here returns only the chosen application to its original display.
  bool startWindow(const Source &window, const Source *screen,
                   const std::wstring &name);
  bool changing() const { return bool(pending); }
  std::optional<bool> pollChange();
  bool returnPending() const;
  unsigned remaining() const;
  bool matchDesktop(const Source &screen, const VirtualDisplay::Request &request);
  bool desktopMode() const;
  bool matchedDisplay() const;
  bool follow(const std::vector<Source> &rows,
              const std::vector<Source> &screens,
              const std::set<std::wstring> &blocked, bool allowMoves);
  bool restore(std::wstring app = {});
  bool pollReturns();
  void userResized(HWND window);
  void onTransportLoss(unsigned seconds);
  bool contains(HWND window) const;
  bool resize(HWND window, int width, int height) const;
  bool active() const;
  // Local sharing panel only. Return by the original app key, never by caption.
  std::map<std::wstring, std::wstring> movedApps() const;
  std::wstring display() const;
};
