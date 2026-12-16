// Only message-only HWNDs, never a desktop window. No focus change, input
// injection, pointer reads or messages sent to other applications.
#include "mouse-input.h"
#include <array>
#include <future>
#include <iostream>
#include <thread>
#include <windowsx.h>

namespace {
bool stationaryReports() {
  const RECT area{-2560, -480, 2560, 1440};
  for (POINT point : {POINT{-2560, -480}, POINT{-15, 1}, POINT{0, 0},
                      POINT{202, 925}, POINT{2559, 1439}}) {
    INPUT move{};
    if (!zeph::dragMove(point, area, move))
      return false;
    RAWMOUSE m{};
    m.usFlags = MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP;
    m.lLastX = move.mi.dx;
    m.lLastY = move.mi.dy;
    auto same = [&](RAWMOUSE report) {
      return zeph::stationaryReport(report, false, point, point, area);
    };
    const POINT other{point.x + 1, point.y};
    if (!same(m) || zeph::stationaryReport(m, true, point, point, area) ||
        zeph::stationaryReport(m, false, point, other, area) ||
        zeph::stationaryReport(m, false, other, point, area) ||
        zeph::stationaryReport(m, false, other, other, area) ||
        zeph::stationaryReport(m, false, point, point, {}))
      return false;
    for (auto flag : {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_LEFT_BUTTON_UP,
                      RI_MOUSE_WHEEL, RI_MOUSE_HWHEEL}) {
      auto changed = m;
      changed.usButtonFlags = USHORT(flag);
      if (same(changed))
        return false;
    }
    auto changed = m;
    changed.usFlags = MOUSE_MOVE_RELATIVE;
    if (same(changed))
      return false;
    changed = m;
    changed.usFlags |= MOUSE_ATTRIBUTES_CHANGED;
    if (same(changed))
      return false;
    changed = m;
    changed.lLastX = -1;
    if (same(changed))
      return false;
    changed.lLastX = 65536;
    if (same(changed))
      return false;
    changed = m;
    changed.ulRawButtons = 1;
    if (same(changed))
      return false;
  }
  return true;
}
constexpr wchar_t type[] = L"ZephpaneHitTestFixture";
constexpr wchar_t ribbon[] = L"NetUIHWND";
struct Hit {
  LRESULT value{HTCLIENT};
  unsigned calls{};
  POINT point{};
};
LRESULT CALLBACK responder(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_NCCREATE) {
    const auto *setup = reinterpret_cast<const CREATESTRUCTW *>(l);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(setup->lpCreateParams));
  }
  const auto hit =
      reinterpret_cast<Hit *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (hit && msg == WM_NCHITTEST) {
    ++hit->calls;
    hit->point = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    return hit->value;
  }
  return DefWindowProcW(hwnd, msg, w, l);
}
HWND create(Hit &hit, HWND parent = HWND_MESSAGE) {
  return CreateWindowExW(0, type, L"", parent == HWND_MESSAGE ? 0 : WS_CHILD, 0,
                         0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr),
                         &hit);
}
struct Tree {
  Hit top, bar, tab;
  HWND root{create(top)};
  HWND title{root ? create(bar, root) : nullptr};
  HWND button{title ? create(tab, title) : nullptr};
  ~Tree() {
    if (root)
      DestroyWindow(root);
  }
  bool valid() const {
    return root && title && button && !IsWindowVisible(root) &&
           !IsWindowVisible(title) && !IsWindowVisible(button) &&
           GetAncestor(button, GA_ROOT) == root;
  }
};
bool stalledTarget() {
  // Deliberately never pump this private queue. A late hit-test result
  // cannot start a local drag or fall through as an ordinary click.
  std::promise<HWND> ready;
  std::promise<void> done;
  std::thread worker([&] {
    Hit blocked{HTCAPTION};
    auto root = create(blocked);
    ready.set_value(root);
    done.get_future().wait();
    if (root)
      DestroyWindow(root);
  });
  const auto h = ready.get_future().get();
  const auto hit = zeph::captionAt(h, h, {0, 0});
  done.set_value();
  worker.join();
  return h && !hit.responsive && hit.effective() == HTERROR;
}
bool desktopHits(const Tree &app, const Tree &modal) {
  using zeph::DesktopHit;
  const auto self = GetCurrentProcessId();
  DesktopHit target{app.root, app.button};
  unsigned queries{};
  auto check = [&](DWORD pid) -> const wchar_t * {
    ++queries;
    return pid == self ? nullptr : L"restricted";
  };
  if (!target.matches(app.button) || target.matches(app.title) ||
      target.matches(modal.button) || target.matches(nullptr) ||
      DesktopHit(modal.root, app.button).matches(app.button) ||
      target.failure(check) || queries != 1)
    return false;
  // Simulate a hosted child at a different integrity level. No access to
  // another process or actual elevated window is needed for this check.
  target.child = self + 1;
  if (target.matches(app.button) || !target.failure(check) || queries != 3)
    return false;
  target.owner = self + 2;
  if (!target.failure(check) || queries != 4)
    return false;
  target.child = 0;
  if (!target.failure(check) || queries != 4 ||
      !DesktopHit{}.failure(check) || queries != 4)
    return false;
  Hit temporary;
  const auto child = create(temporary, app.root);
  DesktopHit removed{app.root, child};
  return child && removed.matches(child) && DestroyWindow(child) &&
         !removed.matches(child);
}
int verify() {
  Tree owner, modal;
  if (!owner.valid() || !modal.valid()) {
    std::cerr << "message-only tree creation failed\n";
    return 2;
  }
  using namespace zeph;
  if (!desktopHits(owner, modal))
    return 18;
  unsigned cases{};
  for (const auto &point :
       std::array<POINT, 3>{{{-1600, 87}, {94, -600}, {32767, -32768}}}) {
    for (auto root : {HTCLIENT, HTNOWHERE, HTTRANSPARENT}) {
      // The title strip and tab share a height. Some frameworks return
      // HTCAPTION on the leaf, some on an intermediate child.
      owner.top = {root};
      owner.tab = {HTCAPTION};
      owner.bar = {HTCLIENT};
      auto hit = captionAt(owner.root, owner.button, point);
      if (!hit.responsive || hit.effective() != HTCAPTION ||
          owner.tab.calls != 1 || owner.top.calls != 1 || owner.bar.calls ||
          owner.tab.point.x != point.x || owner.tab.point.y != point.y)
        return 3;
      ++cases;
      owner.tab = {HTTRANSPARENT};
      owner.bar = {HTCAPTION};
      hit = captionAt(owner.root, owner.button, point);
      if (!hit.responsive || hit.effective() != HTCAPTION ||
          owner.tab.calls != 1 || owner.bar.calls != 1)
        return 4;
      ++cases;
      for (auto code :
           {HTCLIENT, HTCLOSE, HTSYSMENU, HTMINBUTTON, HTMAXBUTTON}) {
        owner.tab = {code};
        owner.bar = {HTCLIENT};
        hit = captionAt(owner.root, owner.button, point);
        if (!hit.responsive || captionControl(hit.effective()) ||
            owner.tab.calls != 1 ||
            owner.bar.calls != unsigned(code == HTCLIENT))
          return 5;
        ++cases;
      }
    }
    for (auto root :
         {HTCAPTION, HTMINBUTTON, HTMAXBUTTON, HTCLOSE, HTLEFT, HTRIGHT}) {
      owner.top = {root};
      owner.tab = {HTCAPTION};
      auto hit = captionAt(owner.root, owner.button, point);
      if (!hit.responsive || hit.effective() != root || owner.top.calls != 1 ||
          owner.tab.calls)
        return 6;
      ++cases;
    }
    owner.top = {HTCAPTION};
    modal.tab = {HTCAPTION};
    const auto unrelated = captionAt(owner.root, modal.button, point);
    if (owner.top.calls || modal.tab.calls || unrelated.effective() != HTERROR)
      return 7;
    ++cases;
    for (auto error : {&owner.top, &owner.bar, &owner.tab}) {
      owner.top = {HTCLIENT};
      owner.bar = {HTTRANSPARENT};
      owner.tab = {HTCLIENT};
      error->value = HTERROR;
      const auto hit = captionAt(owner.root, owner.button, point);
      if (hit.effective() != HTERROR || error->calls != 1)
        return 9;
      ++cases;
    }
  }
  const auto strip =
      CreateWindowExW(0, ribbon, L"", WS_CHILD, 0, 0, 0, 0, owner.title,
                      nullptr, GetModuleHandleW(nullptr), &owner.tab);
  if (!strip)
    return 12;
  for (auto root : {HTCAPTION, HTMINBUTTON, HTMAXBUTTON, HTCLOSE, HTLEFT}) {
    for (auto leaf : {HTCAPTION, HTCLIENT, HTERROR, HTTRANSPARENT}) {
      owner.top = {root};
      owner.tab = {leaf};
      auto hit = captionAt(owner.root, strip, {-101, 351});
      const auto expected =
          root == HTCAPTION && (leaf == HTCLIENT || leaf == HTERROR) ? leaf
                                                                     : root;
      if (!hit.responsive || hit.effective() != expected ||
          hit.ribbon != (root == HTCAPTION) ||
          hit.ribbonCaption() != (root == HTCAPTION && leaf == HTCAPTION) ||
          owner.tab.calls != unsigned(root == HTCAPTION))
        return 13;
      ++cases;
    }
  }
  if (!DestroyWindow(strip))
    return 14;
  owner.top = {HTCAPTION};
  for (auto p : std::array<POINT, 4>{
           {{-32769, 10}, {32768, 0}, {0, -32769}, {0, 32768}}}) {
    if (captionAt(owner.root, owner.root, p).effective() != HTERROR ||
        owner.top.calls)
      return 10;
    ++cases;
  }
  if (!stalledTarget())
    return 11;
  ++cases;
  std::cout << "message-only hits=" << cases
            << " signed axes, title, tab, modal\n";
  return 0;
}
} // namespace
int main() {
  if (!stationaryReports())
    return 17;
  WNDCLASSW wc{};
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpfnWndProc = responder;
  wc.lpszClassName = type;
  if (!RegisterClassW(&wc))
    return 1;
  wc.lpszClassName = ribbon;
  if (!RegisterClassW(&wc))
    return 15;
  const int result = verify();
  if (!UnregisterClassW(ribbon, wc.hInstance))
    return 16;
  if (!UnregisterClassW(type, wc.hInstance))
    return 8;
  return result;
}
