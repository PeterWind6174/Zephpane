#pragma once
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <string_view>
#include <windows.h>

namespace zeph {
// A device-less absolute report can come from a real touchpad too. Ignore
// only a pure position update that agrees with BOTH independently sampled
// cursor positions. Use the same pixel bins as dragMove, including desktops
// with a negative origin. Ambiguous inputs always retain local priority.
inline bool stationaryReport(const RAWMOUSE &m, bool device, POINT before,
                             POINT now, RECT bounds) {
  if (device || !(m.usFlags & MOUSE_MOVE_ABSOLUTE) ||
      (m.usFlags & ~(MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP |
                     MOUSE_MOVE_NOCOALESCE)) ||
      m.ulButtons || m.ulRawButtons || before.x != now.x || before.y != now.y)
    return false;
  auto matches = [](LONG raw, LONG pixel, LONG start, LONG end) {
    const auto span = int64_t(end) - start;
    return raw >= 0 && raw <= 65535 && span > 0 && span <= 65536 &&
           start + int64_t(raw) * span / 65536 == pixel;
  };
  return matches(m.lLastX, now.x, bounds.left, bounds.right) &&
         matches(m.lLastY, now.y, bounds.top, bounds.bottom);
}
inline RECT pointerBounds(bool all) {
  if (!all)
    return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
  const LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN);
  const LONG y = GetSystemMetrics(SM_YVIRTUALSCREEN);
  return {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN),
          y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

// A desktop capture has no single process owner. A hosted child can even
// belong to a different process from its top-level window. Bind both to
// this press or wheel only, never cache permission across input events.
struct DesktopHit {
  HWND root{}, leaf{};
  DWORD owner{}, child{};

  DesktopHit() = default;
  DesktopHit(HWND top, HWND under) : root(top), leaf(under) {
    if (root && leaf) {
      GetWindowThreadProcessId(root, &owner);
      GetWindowThreadProcessId(leaf, &child);
    }
  }
  bool matches(HWND under) const {
    if (!owner || !child || !under || leaf != under ||
        GetAncestor(under, GA_ROOT) != root)
      return false;
    DWORD a{}, b{};
    return GetWindowThreadProcessId(root, &a) && a == owner &&
           GetWindowThreadProcessId(leaf, &b) && b == child;
  }
  template <class Inspect> const wchar_t *failure(Inspect inspect) const {
    if (!owner || !child)
      return L"hit-changed";
    if (auto reason = inspect(owner))
      return reason;
    return child == owner ? nullptr : inspect(child);
  }
};

// Windows 11 applications can put the actual non-client drag area in a
// child HWND. A positive response is required. Never infer caption from
// height: a tab, its close button and a search box can share the same row.
inline bool captionControl(LRESULT hit) {
  return hit == HTCAPTION || hit == HTMINBUTTON || hit == HTMAXBUTTON;
}
inline bool captionPassThrough(LRESULT hit) {
  return hit == HTCLIENT || hit == HTTRANSPARENT || hit == HTNOWHERE;
}
// Refine an HTCAPTION hit on custom-chrome title bars (Windows Terminal XAML
// Islands, Office NetUI, WinUI 3) using UIA control metadata. Returns:
//   HTMINBUTTON / HTMAXBUTTON for window minimize / maximize-restore buttons,
//   HTCLIENT for interactive controls (close, tab, new tab, close tab, edit),
//   HTCAPTION for non-interactive labels/containers (keep searching or drag).
inline LRESULT classifyCaptionControl(int controlType, std::wstring_view autoId,
                                      std::wstring_view name) {
  auto eqI = [](std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size())
      return false;
    for (size_t i = 0; i < a.size(); ++i)
      if (std::towlower(a[i]) != std::towlower(b[i]))
        return false;
    return true;
  };
  constexpr int kButton = 50000;
  constexpr int kCheckBox = 50002;
  constexpr int kComboBox = 50003;
  constexpr int kEdit = 50004;
  constexpr int kHyperlink = 50005;
  constexpr int kListItem = 50007;
  constexpr int kMenuItem = 50011;
  constexpr int kRadioButton = 50013;
  constexpr int kTabItem = 50019;
  constexpr int kSplitButton = 50031;
  if (controlType == kButton) {
    if (eqI(autoId, L"Minimize") || eqI(autoId, L"MinimizeButton") ||
        eqI(autoId, L"WindowMinimize") || eqI(name, L"最小化") ||
        eqI(name, L"最小化窗口") || eqI(name, L"Minimize") ||
        eqI(name, L"Minimize Window") || eqI(name, L"將視窗最小化"))
      return HTMINBUTTON;
    if (eqI(autoId, L"Maximize") || eqI(autoId, L"MaximizeButton") ||
        eqI(autoId, L"Restore") || eqI(autoId, L"RestoreButton") ||
        eqI(autoId, L"MaximizeRestore") || eqI(autoId, L"Maximize-Restore") ||
        eqI(autoId, L"WindowMaximize") || eqI(name, L"最大化") ||
        eqI(name, L"向下还原") || eqI(name, L"还原") ||
        eqI(name, L"向下還原") || eqI(name, L"還原") ||
        eqI(name, L"Maximize") || eqI(name, L"Restore") ||
        eqI(name, L"Restore Down"))
      return HTMAXBUTTON;
    return HTCLIENT;
  }
  switch (controlType) {
  case kTabItem:
  case kMenuItem:
  case kSplitButton:
  case kEdit:
  case kComboBox:
  case kCheckBox:
  case kHyperlink:
  case kListItem:
  case kRadioButton:
    return HTCLIENT;
  default:
    return HTCAPTION;
  }
}
struct CaptionResult {
  LRESULT root{HTCLIENT}, child{HTCLIENT};
  bool responsive{true}, ribbon{};
  bool ribbonCaption() const {
    return responsive && ribbon && root == HTCAPTION && child == HTCAPTION;
  }
  LRESULT effective() const {
    if (!responsive || child == HTERROR)
      return HTERROR;
    if (ribbon && root == HTCAPTION && child != HTCAPTION &&
        child != HTTRANSPARENT && child != HTNOWHERE)
      return child;
    if (captionPassThrough(root) && child == HTCAPTION)
      return HTCAPTION;
    return root;
  }
};
inline CaptionResult captionAt(HWND root, HWND leaf, POINT point) {
  CaptionResult result;
  if (!root || !leaf || GetAncestor(leaf, GA_ROOT) != root ||
      point.x < -32768 || point.x > 32767 || point.y < -32768 ||
      point.y > 32767)
    return {HTERROR};
  const auto param = MAKELPARAM(point.x, point.y);
  // Share the root's budget across the entire path. A slow child can
  // consume the remaining time, but cannot multiply the maximum wait.
  const auto start = GetTickCount64();
  auto probe = [param, start](HWND h, LRESULT &out) {
    const auto elapsed = GetTickCount64() - start;
    if (elapsed >= 80)
      return false;
    DWORD_PTR value{};
    if (!SendMessageTimeoutW(h, WM_NCHITTEST, 0, param,
                             SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                             UINT(80 - elapsed), &value))
      return false;
    out = LRESULT(value);
    return true;
  };
  result.responsive = probe(root, result.root);
  if (!result.responsive)
    return result;
  if (result.root == HTCAPTION && leaf != root) {
    // Office's ribbon spans the draggable title, quick access buttons and
    // search field. The frame reports HTCAPTION even on Undo. Only the
    // actual, same-process NetUI child may refine this particular hit.
    DWORD owner{}, child{};
    wchar_t cls[32]{};
    if (GetWindowThreadProcessId(root, &owner) &&
        GetWindowThreadProcessId(leaf, &child) && owner == child &&
        IsChild(root, leaf) && GetClassNameW(leaf, cls, 32) &&
        !std::wcscmp(cls, L"NetUIHWND")) {
      result.ribbon = true;
      result.responsive = probe(leaf, result.child);
    }
    return result;
  }
  if (!captionPassThrough(result.root))
    return result;
  DWORD pid{};
  GetWindowThreadProcessId(root, &pid);
  for (int depth = 0; leaf && leaf != root && depth < 6; ++depth) {
    DWORD current{};
    if (!GetWindowThreadProcessId(leaf, &current) || current != pid ||
        !IsChild(root, leaf))
      break;
    // Never reinterpret a failed probe as a successful client hit. The
    // control could have disappeared or started a modal transition.
    result.responsive = probe(leaf, result.child);
    if (!result.responsive || !captionPassThrough(result.child))
      break;
    leaf = GetAncestor(leaf, GA_PARENT);
  }
  return result;
}

// The search box itself can return HTCAPTION, just like the empty strip.
// An unmoved, unmodified first click is delivered only at release. A drag,
// even one which returned to the original pixel, always stays on the Mac.
struct RibbonTap {
  HWND leaf{};
  POINT point{};
  ULONGLONG tick{};
  bool unclassified{};
  bool stillCaption(const CaptionResult &hit) const {
    return unclassified ? hit.effective() == HTCAPTION : hit.ribbonCaption();
  }
  bool matches(HWND child, POINT at, ULONGLONG now) const {
    return leaf && child == leaf && at.x == point.x && at.y == point.y &&
           now >= tick && now - tick <= 500;
  }
};

// These modifiers belong only to the left press. Do not release a modifier
// owned by the keyboard (e.g. Ctrl+click following Ctrl+A).
struct ClickModifiers {
  bool shift{}, ctrl{};
  bool any() const { return shift || ctrl; }
};
inline ClickModifiers clickModifiers(unsigned button, bool shift, bool ctrl,
                                     bool heldShift, bool heldCtrl) {
  return {!button && shift && !heldShift, !button && ctrl && !heldCtrl};
}
// Use the centre of the pixel in the virtual desktop's [0,65536) grid.
// Coordinates can be negative on secondary displays. A larger desktop is
// not addressable exactly. Never wrap an out-of-range drag to another screen.
inline bool dragMove(POINT p, RECT desktop, INPUT &input) {
  const auto width = int64_t(desktop.right) - desktop.left;
  const auto height = int64_t(desktop.bottom) - desktop.top;
  if (width <= 0 || height <= 0 || width > 65536 || height > 65536 ||
      p.x < desktop.left || p.x >= desktop.right || p.y < desktop.top ||
      p.y >= desktop.bottom)
    return false;
  auto absolute = [](int64_t delta, int64_t span) {
    // Round up the lower edge for a span > 32768 where the midpoint
    // rounded down could otherwise land on the preceding pixel.
    return LONG(span <= 32768 ? (2 * delta + 1) * 32768 / span
                              : (delta * 65536 + span - 1) / span);
  };
  input = {};
  input.type = INPUT_MOUSE;
  input.mi.dx = absolute(int64_t(p.x) - desktop.left, width);
  input.mi.dy = absolute(int64_t(p.y) - desktop.top, height);
  input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE |
                     MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  return true;
}
inline bool pointerMove(POINT point, INPUT &move) {
  RECT clip{};
  if (!GetClipCursor(&clip) || !PtInRect(&clip, point) ||
      !MonitorFromPoint(point, MONITOR_DEFAULTTONULL))
    return false;
  return dragMove(point, pointerBounds(true), move);
}
inline bool outsideDragThreshold(POINT start, POINT point) {
  const int64_t dx = int64_t(point.x) - start.x;
  const int64_t dy = int64_t(point.y) - start.y;
  const int64_t x = GetSystemMetrics(SM_CXDRAG);
  const int64_t y = GetSystemMetrics(SM_CYDRAG);
  return x > 0 && y > 0 && (dx >= x || dx <= -x || dy >= y || dy <= -y);
}
// Only for an already completed, coalesced long gesture. Choose a point
// on the supplied line just past the system threshold. The caller checks
// the same child window at the start, this point, and the destination.
inline bool dragThresholdPoint(POINT from, POINT to, POINT &result) {
  const int64_t dx = int64_t(to.x) - from.x, dy = int64_t(to.y) - from.y;
  const int64_t ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
  const int64_t span = ax > ay ? ax : ay;
  const int64_t threshold = GetSystemMetrics(ax > ay ? SM_CXDRAG : SM_CYDRAG);
  if (threshold <= 0 || threshold > 16 || span < 64)
    return false;
  const int64_t step = threshold + 6;
  result = {LONG(from.x + dx * step / span), LONG(from.y + dy * step / span)};
  return outsideDragThreshold(from, result);
}
inline bool buttonInput(bool down, unsigned which, INPUT &i) {
  constexpr DWORD flags[][2] = {{MOUSEEVENTF_LEFTUP, MOUSEEVENTF_LEFTDOWN},
                                {MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_RIGHTDOWN},
                                {MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_MIDDLEDOWN},
                                {MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN},
                                {MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN}};
  if (which >= 5)
    return false;
  i = {};
  i.type = INPUT_MOUSE;
  i.mi.dwFlags = flags[which][down];
  if (which >= 3)
    i.mi.mouseData = which == 3 ? XBUTTON1 : XBUTTON2;
  return true;
}
struct ButtonBatch {
  INPUT items[3]{};
  UINT count{};
  bool build(const INPUT *move, bool down, unsigned which) {
    count = 0;
    if (move) {
      if (move->type != INPUT_MOUSE ||
          move->mi.dwFlags != (MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE |
                               MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK))
        return false;
      items[0] = *move;
    }
    if (!buttonInput(down, which, items[move ? 1 : 0]))
      return false;
    count = move ? 2 : 1;
    return true;
  }
  bool tap(const INPUT *move) {
    if (!build(move, true, 0))
      return false;
    buttonInput(false, 0, items[count++]);
    return true;
  }
};
} // namespace zeph
