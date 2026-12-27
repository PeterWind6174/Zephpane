#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
struct App {
  std::wstring id, name, exe, launch, icon;
  // Old versions matched File Explorer windows by exe rather than by the
  // shell namespace. Preserve restrictions set against that older key.
  std::wstring legacyId{};
  // A shell entry may contain only an AppUserModelID. A matching exclusion
  // learned from a live window must never become a launch or allow identity.
  std::wstring deniedImage{};
  bool listedIn(const std::set<std::wstring> &rules) const {
    return rules.contains(id) ||
           (!legacyId.empty() && rules.contains(legacyId));
  }
};
struct IShellItem;
// One per approved session. Only the directory thread touches App entries.
// The worker receives a copy of an absolute shell ID or executable path.
class AppIcons {
  struct Queue;
  std::unique_ptr<Queue> queue;

public:
  AppIcons();
  ~AppIcons();
  void request(const App &, IShellItem *item = nullptr);
  void collect(std::map<std::wstring, App> &);
  void finish(); // Only the diagnostic probe waits for all icons.
};
// One per session. Only the owner enumerates actual windows, and only
// after the Shell identities and their aliases have been assembled.
class SessionCatalog {
  struct Pending;
  std::unique_ptr<Pending> pending;
  std::chrono::steady_clock::time_point retryAt{};
  bool loaded{};

public:
  SessionCatalog();
  ~SessionCatalog();
  std::map<std::wstring, App> apps;
  std::unique_ptr<AppIcons> icons;
  // Plain desktop sessions may publish the monitor while the optional
  // launch list is loading. Fusion, inspection and layout need it now.
  bool prepare(bool needWindows, bool allowFusion);
  void cancelPending();
};
struct Source {
  HWND window{};
  HMONITOR monitor{};
  HWND owner{};
  DWORD pid{};
  std::wstring app, title, display;
  RECT rect{};
  UINT dpi = 96;
  bool primary = false, menu = false, systemDialog = false;
  int dialogCaptionPixels{};
};
// Report only a real non-client title on a classic dialog. DWM capture can
// exclude the ordinary resize frame, so measure from the capture rectangle.
inline int nativeDialogTitle(std::wstring_view cls, LONG_PTR style, UINT dpi,
                             LONG clientY, const RECT &capture) {
  if (cls != L"#32770" || (style & WS_CAPTION) != WS_CAPTION ||
      (style & (WS_CHILD | WS_MINIMIZE | WS_MAXIMIZE)) || dpi < 48 || dpi > 768 ||
      clientY >= capture.bottom || capture.right <= capture.left)
    return 0;
  const auto height = int64_t(clientY) - capture.top;
  return height >= MulDiv(14, int(dpi), 96) && height <= MulDiv(48, int(dpi), 96)
             ? int(height) : 0;
}
// A visible frame may survive a DPI transition. A capture handle must not.
inline bool sameWindowIdentity(const Source &before, const Source &after) {
  return before.window && after.window == before.window &&
         before.pid == after.pid && before.app == after.app &&
         before.owner == after.owner && before.menu == after.menu &&
         before.systemDialog == after.systemDialog &&
         !IsRectEmpty(&before.rect) && !IsRectEmpty(&after.rect);
}
inline bool sameWindowTarget(const Source &before, const Source &after) {
  return sameWindowIdentity(before, after) &&
         before.display == after.display && before.dpi == after.dpi;
}
inline bool sameWindowGrid(const Source &before, const Source &after) {
  return sameWindowTarget(before, after) &&
         (int64_t(before.rect.right) - before.rect.left ==
          int64_t(after.rect.right) - after.rect.left) &&
         (int64_t(before.rect.bottom) - before.rect.top ==
          int64_t(after.rect.bottom) - after.rect.top);
}
std::wstring lower(std::wstring);
std::vector<Source> displays();
std::map<std::wstring, App> applications(AppIcons *icons = nullptr);
std::vector<Source> windows(std::map<std::wstring, App> &apps,
                            const std::set<std::wstring> &blacklist,
                            AppIcons *icons = nullptr);
bool blocked(const App &, const std::set<std::wstring> &);
void checkWindowImage(App &, const std::wstring &,
                      const std::set<std::wstring> &);
void matchExplorer(std::map<std::wstring, App> &apps, const std::wstring &exe);
bool interactiveDesktop();
// An owned XAML flyout can have a one-pixel WS_BORDER. WS_CAPTION is a
// combination of two bits. Treating either bit as a full caption bypasses
// backdrop composition and turns transparent margins black in video.
inline bool popupBackdropStyle(LONG_PTR style, LONG_PTR extra) {
  if ((style & WS_CHILD) ||
      ((style & WS_CAPTION) == WS_CAPTION && !(extra & WS_EX_TOOLWINDOW)))
    return false;
  return (style & WS_POPUP) ||
         (extra & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
}
inline bool passivePopupStyle(LONG_PTR style, LONG_PTR extra) {
  return (style & WS_POPUP) && !(style & WS_CHILD) &&
         (extra & WS_EX_NOACTIVATE);
}
// Lower-case class and executable names. Independent selectors are still
// subject to the same image and owner exclusions as normal windows.
bool shellChrome(std::wstring_view cls, std::wstring_view image);
bool systemSelector(std::wstring_view cls, std::wstring_view image,
                    LONG_PTR style, LONG_PTR extra, int width, int height,
                    bool enabled, bool foreground, bool hiddenOwner);
// A visible editor and its own modal dialog share a Fusion application.
// Shell pickers and dialogs with a different or missing owner stay separate.
inline bool nativeAppModal(const Source &dialog, const Source &editor) {
  return dialog.systemDialog && dialog.owner && dialog.owner == editor.window &&
         dialog.window && dialog.window != editor.window && !editor.menu &&
         !editor.systemDialog && dialog.pid && dialog.pid == editor.pid &&
         !dialog.app.empty() && dialog.app == editor.app;
}
bool ownsForegroundPopup(HWND window, HWND owner, DWORD pid);
inline bool ownsForegroundPopup(const Source &s) {
  return ownsForegroundPopup(s.window, s.owner, s.pid);
}
// A nonactivating popup keeps the keyboard on its existing foreground
// owner. Never route text, paste, or arbitrary shortcuts via this exception.
inline bool popupEscape(const Source &s, HWND focus, std::wstring_view action,
                        uint64_t key) {
  return action == L"key" && key == VK_ESCAPE && focus && focus == s.owner &&
         !s.systemDialog && ownsForegroundPopup(s);
}
bool activeOwnedDialog(const Source &source);
inline bool ribbonPopupStyle(LONG_PTR style, LONG_PTR extra) {
  return (style & WS_POPUP) && !(style & WS_CHILD) &&
         (style & WS_CAPTION) != WS_CAPTION &&
         !(extra & (WS_EX_NOACTIVATE | WS_EX_APPWINDOW));
}
bool activeRibbonPopup(const Source &source);
bool launchApp(const App &);
// Request the Shell's normal "Run as administrator" verb. Only a Windows
// catalog entry is accepted. The session and UI threads must stay responsive
// while Windows waits for consent, even if the caller disconnects.
enum class AdminResult { Waiting, Submitted, Cancelled, Unsupported, Failed };
using AdminRequest = std::shared_ptr<const std::atomic<AdminResult>>;
bool adminCandidate(const App &);
AdminRequest requestAdminLaunch(const App &);
