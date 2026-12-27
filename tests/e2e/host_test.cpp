#include "../../endpoints/windows/host/catalog.h"
#include "../../endpoints/windows/host/capture-lifetime.h"
#include "../../endpoints/windows/host/file-drop.h"
#include "../../endpoints/windows/host/input-follow.h"
#include "../../endpoints/windows/host/key-input.h"
#include "../../endpoints/windows/host/mouse-input.h"
#include "../../endpoints/windows/host/trust-store.h"
#include "../../endpoints/windows/host/workspace.h"
#include "session.h"
#include <fstream>
#include <iostream>
#include <string_view>
#include <winrt/base.h>
static bool menuPlan() {
  using namespace zeph;
  Source editor, font;
  editor.window = reinterpret_cast<HWND>(uintptr_t(0x501));
  font.window = reinterpret_cast<HWND>(uintptr_t(0x502));
  editor.pid = font.pid = 9;
  editor.app = font.app = L"editor";
  font.owner = editor.window;
  font.systemDialog = true;
  if (!nativeAppModal(font, editor)) return false;
  ++font.pid;
  if (nativeAppModal(font, editor)) return false;
  font.pid = editor.pid;
  font.app = L"picker";
  if (nativeAppModal(font, editor)) return false;
  font.app = editor.app;
  editor.systemDialog = true;
  if (nativeAppModal(font, editor)) return false;
  const RECT dialog{-604, -250, -104, 110};
  if (nativeDialogTitle(L"#32770", WS_CAPTION, 96, -224, dialog) != 26 ||
      nativeDialogTitle(L"#32770", WS_CAPTION, 192, -198, dialog) != 52 ||
      nativeDialogTitle(L"#32770", WS_BORDER, 96, -224, dialog) ||
      nativeDialogTitle(L"#32770", WS_CAPTION | WS_MAXIMIZE, 96, -224, dialog) ||
      nativeDialogTitle(L"#32770", WS_CAPTION, 96, -250, dialog) ||
      nativeDialogTitle(L"other", WS_CAPTION, 96, -224, dialog))
    return false;
  if (!ribbonPopupStyle(WS_POPUP, WS_EX_TOOLWINDOW) ||
      ribbonPopupStyle(WS_POPUP | WS_CHILD, 0) ||
      ribbonPopupStyle(WS_POPUP | WS_CAPTION, 0) ||
      ribbonPopupStyle(WS_POPUP, WS_EX_NOACTIVATE) ||
      ribbonPopupStyle(WS_POPUP, WS_EX_APPWINDOW) || ribbonPopupStyle(0, 0) ||
      activeRibbonPopup({}))
    return false;
  InputSurface owner{7, 3, 9, 4, 2}, child{7, 13, 14, 2, 2};
  RibbonFollow permit{owner, 12, 100};
  if (permit.follows(owner, child, 101) ||
      permit.claim(owner, {7, 12, 14, 2, 2}, 100) ||
      permit.claim(owner, {7, 13, 14, 2, 3}, 100) ||
      permit.claim(owner, {7, 13, 0, 2, 2}, 100) ||
      permit.claim(owner, child, 99) || permit.claim(owner, child, 1101) ||
      !permit.claim(owner, child, 101) || !permit.follows(owner, child, 1100) ||
      permit.follows(owner, child, 1101) ||
      permit.claim(owner, {7, 14, 15, 2, 2}, 103))
    return false;
  PointerPresses pressed;
  const PointerEdge edge{3, 0, 6};
  pressed.press(edge);
  ReleaseReceipt receipt{owner, 55, pressed};
  for (auto field :
       {&InputSurface::epoch, &InputSurface::source, &InputSurface::track,
        &InputSurface::geometry, &InputSurface::version}) {
    auto before = owner, after = child;
    ++(before.*field);
    ++(after.*field);
    if (permit.follows(before, child, 130) ||
        permit.follows(owner, after, 130) ||
        receipt.take(before, 56, edge))
      return false;
  }
  if (receipt.take(owner, 54, edge) ||
      receipt.take(owner, 1056, edge) ||
      receipt.take(owner, 56, {4, 0, 6}) ||
      receipt.take(owner, 56, {3, 1, 6}) ||
      receipt.take(owner, 56, {3, 0, 7}) ||
      receipt.take(owner, 56, {3, 0, 0}) ||
      receipt.takeKey(owner, 56, 27) ||
      !receipt.take(owner, 56, edge) ||
      receipt.take(owner, 56, edge))
    return false;
  ReleaseReceipt esc{child, 90, {}};
  esc.keys.set(27);
  PointerPresses local;
  local.press(edge, true);
  ReleaseReceipt caption{owner, 90, local};
  pressed.press({3, 1, 7});
  ReleaseReceipt multi{owner, 90, pressed};
  if (caption.take(owner, 92, edge) ||
      multi.take(owner, 92, edge))
    return false;
  if (esc.takeKey(owner, 92, 27) || esc.take(child, 92, edge) ||
      !esc.takeKey(child, 92, 27) || esc.takeKey(child, 92, 27))
    return false;
  // Escape was pressed in the parent while the non-activating menu owned
  // the gesture. Retiring that menu accounts only for the parent's key-up.
  const MenuDismissal menu{owner, child};
  if (!menu.matches(child) || menu.matches(owner) || MenuDismissal{}.matches(child))
    return false;
  for (auto field : {&InputSurface::epoch, &InputSurface::source, &InputSurface::track,
                     &InputSurface::geometry, &InputSurface::version}) {
    auto changed = child;
    ++(changed.*field);
    if (menu.matches(changed))
      return false;
  }
  auto stale = menu;
  ++stale.keyboard.version;
  ReleaseReceipt closed{menu.keyboard, 110, {}};
  closed.keys.set(VK_ESCAPE);
  if (stale.matches(child) || closed.takeKey(child, 111, VK_ESCAPE) ||
      !closed.takeKey(owner, 112, VK_ESCAPE) || closed.takeKey(owner, 113, VK_ESCAPE))
    return false;
  ReleaseReceipt chord{owner, 100, {}};
  chord.keys.set(17).set(49);
  return !chord.takeKey(child, 100, 17) && !chord.takeKey(owner, 99, 49) &&
         !chord.takeKey(owner, 1101, 49) && !chord.takeKey(owner, 110, 512) &&
         !chord.takeKey(owner, 110, 27) && chord.takeKey(owner, 111, 49) &&
         !chord.takeKey(owner, 112, 49) && chord.takeKey(owner, 113, 17);
}
static bool pointerPlan() {
  using namespace zeph;
  for (auto root : {HTCLIENT, HTTRANSPARENT, HTNOWHERE}) {
    if (CaptionResult{root, HTCAPTION}.effective() != HTCAPTION ||
        CaptionResult{root, HTMINBUTTON}.effective() != root ||
        CaptionResult{root, HTCLIENT}.effective() != root)
      return false;
  }
  for (auto root : {HTCLOSE, HTMINBUTTON, HTMAXBUTTON, HTCAPTION, HTSYSMENU,
                    HTLEFT, HTRIGHT})
    if (CaptionResult{root, HTCAPTION}.effective() != root ||
        CaptionResult{root, HTCAPTION, false}.effective() != HTERROR)
      return false;
  // Office NetUI child controls must refine an HTCAPTION frame hit for close,
  // min/max and client controls without swallowing clicks as drags.
  if (CaptionResult{HTCAPTION, HTCLIENT, true, true}.effective() != HTCLIENT ||
      CaptionResult{HTCAPTION, HTCLOSE, true, true}.effective() != HTCLOSE ||
      CaptionResult{HTCAPTION, HTMINBUTTON, true, true}.effective() != HTMINBUTTON ||
      CaptionResult{HTCAPTION, HTMAXBUTTON, true, true}.effective() != HTMAXBUTTON ||
      CaptionResult{HTCAPTION, HTTRANSPARENT, true, true}.effective() != HTCAPTION ||
      CaptionResult{HTCAPTION, HTCAPTION, true, true}.effective() != HTCAPTION)
    return false;
  // Custom-chrome UIA caption refinement (Windows Terminal / Office / WinUI 3).
  if (classifyCaptionControl(50000, L"Minimize", L"最小化") != HTMINBUTTON ||
      classifyCaptionControl(50000, L"", L"Minimize") != HTMINBUTTON ||
      classifyCaptionControl(50000, L"Maximize", L"最大化") != HTMAXBUTTON ||
      classifyCaptionControl(50000, L"", L"向下还原") != HTMAXBUTTON ||
      classifyCaptionControl(50000, L"Close", L"关闭") != HTCLIENT ||
      classifyCaptionControl(50000, L"AddButton", L"新建标签页") != HTCLIENT ||
      classifyCaptionControl(50000, L"CloseButton", L"关闭标签页") != HTCLIENT ||
      classifyCaptionControl(50000, L"", L"最小化功能区") != HTCLIENT ||
      classifyCaptionControl(50019, L"", L"Windows PowerShell") != HTCLIENT ||
      classifyCaptionControl(50004, L"", L"搜索") != HTCLIENT ||
      classifyCaptionControl(50037, L"", L"") != HTCAPTION ||
      classifyCaptionControl(50033, L"", L"") != HTCAPTION ||
      classifyCaptionControl(50020, L"", L"文档1 - Word") != HTCAPTION)
    return false;
  // Multi-tab Explorer active view selection: never fall back to tab 0.
  {
    using namespace windowdrop;
    HWND tab1 = reinterpret_cast<HWND>(uintptr_t(0x101));
    HWND tab2 = reinterpret_cast<HWND>(uintptr_t(0x102));
    HWND tab3 = reinterpret_cast<HWND>(uintptr_t(0x103));
    HWND pane1 = reinterpret_cast<HWND>(uintptr_t(0x201));
    HWND pane2 = reinterpret_cast<HWND>(uintptr_t(0x202));
    HWND pane3 = reinterpret_cast<HWND>(uintptr_t(0x203));
    std::vector<TabCandidate> tabs{
        {pane1, tab1, false, false},
        {pane2, tab2, false, false},
        {pane3, tab3, true, true},
    };
    if (pickActiveTab(tabs, tab3, true) != 2 ||
        pickActiveTab(tabs, tab3, false) != 2 ||
        pickActiveTab(tabs, tab2, false) != 1 ||
        pickActiveTab(tabs, tab1, false) != 0 ||
        pickActiveTab(tabs, tab1, true) != -1 ||  // hit tab3 vs topTab tab1 conflict
        pickActiveTab(tabs, nullptr, false) != -1) // no topTab & no hit: abort
      return false;
    Target a{L"C:\\Users\\Test\\Downloads", true, nullptr, false, {}, pane3};
    Target b{L"C:\\Users\\Test\\Downloads", true, nullptr, false, {}, pane1};
    Target c{L"C:\\Users\\Test\\Downloads", true, nullptr, false, {}, pane3};
    const std::vector<TabCandidate> background{{pane1, tab1}};
    if (pickActiveTab(background, tab3, false) != -1 ||
        pickActiveTab(background, tab1, true, tab3) != -1 ||
        pickActiveTab(background, nullptr, true, tab3) != -1 ||
        pickActiveTab(background, nullptr, false) != -1 ||
        pickActiveTab({{pane1, nullptr}}, nullptr, false) != 0 ||
        pickActiveTab(background, tab1, false) != 0 ||
        pickActiveTab(tabs, tab3, true, tab1) != -1 ||
        RowHit::valid(L"*.docx") || RowHit::valid(L"Report?") ||
        a.sameFolder(b) || !a.sameFolder(c))
      return false;
    c.pane = nullptr;
    if (c.sameFolder(a) || a.sameFolder(c))
      return false;
  }
  if (captionControl(HTCLOSE) || captionControl(HTCLIENT) ||
      !captionControl(HTCAPTION))
    return false;
  INPUT move{};
  if (!dragMove({-50, 38}, {-100, -200, 100, 100}, move))
    return false;
  ButtonBatch batch;
  for (unsigned which = 0; which < 5; ++which)
    for (bool down : {true, false}) {
      if (!batch.build(nullptr, down, which) || batch.count != 1)
        return false;
      INPUT original = batch.items[0];
      if (original.type != INPUT_MOUSE ||
          (which == 0 && original.mi.dwFlags != (down ? MOUSEEVENTF_LEFTDOWN
                                                      : MOUSEEVENTF_LEFTUP)) ||
          (original.mi.dwFlags & MOUSEEVENTF_MOVE) ||
          !batch.build(&move, down, which) || batch.count != 2 ||
          batch.items[0].mi.dwFlags != move.mi.dwFlags ||
          batch.items[0].mi.dx != move.mi.dx ||
          batch.items[0].mi.dy != move.mi.dy ||
          batch.items[1].mi.dwFlags != original.mi.dwFlags ||
          batch.items[1].mi.mouseData != original.mi.mouseData)
        return false;
    }
  if (!batch.tap(nullptr) || batch.count != 2 ||
      batch.items[0].mi.dwFlags != MOUSEEVENTF_LEFTDOWN ||
      batch.items[1].mi.dwFlags != MOUSEEVENTF_LEFTUP || !batch.tap(&move) ||
      batch.count != 3 || batch.items[0].mi.dwFlags != move.mi.dwFlags ||
      batch.items[1].mi.dwFlags != MOUSEEVENTF_LEFTDOWN ||
      batch.items[2].mi.dwFlags != MOUSEEVENTF_LEFTUP)
    return false;
  const RibbonTap tap{HWND_MESSAGE, {-50, 38}, 1000};
  const RibbonTap pending{HWND_MESSAGE, {-50, 38}, 1000, true};
  if (!pending.stillCaption({HTCAPTION}) ||
      pending.stillCaption({HTCLIENT}) ||
      pending.stillCaption({HTCAPTION, HTCLIENT, false}) ||
      tap.stillCaption({HTCAPTION}))
    return false;
  if (!tap.matches(HWND_MESSAGE, {-50, 38}, 1500) ||
      tap.matches(HWND_MESSAGE, {-50, 38}, 1501) ||
      tap.matches(HWND_MESSAGE, {-50, 38}, 999) ||
      tap.matches(HWND_MESSAGE, {-49, 38}, 1020) ||
      tap.matches(HWND_MESSAGE, {-50, 39}, 1020) ||
      tap.matches(nullptr, {-50, 38}, 1020) ||
      RibbonTap{}.matches(nullptr, {}, 0))
    return false;
  move.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN;
  return !batch.tap(&move) && !batch.count && !batch.build(&move, true, 0) &&
         !batch.count && !batch.build(nullptr, true, 5) && !batch.count;
}
static bool localPreferences() {
  namespace fs = std::filesystem;
  auto state = fs::temp_directory_path() /
               (L"Zephpane-test-" + std::to_wstring(GetCurrentProcessId()));
  if (!fs::create_directory(state))
    return false;
  struct Cleanup {
    fs::path directory;
    ~Cleanup() {
      std::error_code err;
      fs::remove(directory / L"workspace.dat", err);
      fs::remove(directory / L"lan-device.dat", err);
      fs::remove(directory / L"lan-trust.dat", err);
      fs::remove(directory, err);
    }
  } cleanup{state};
  auto key = loadHostKey(state);
  auto id = key->publicId();
  if (id != loadHostKey(state)->publicId())
    return false;
  auto trust = loadTrust(state);
  auto now = zeph::utcSeconds();
  if (!trust.entries.empty() || !trust.remember(id, zeph::knownRights, now) ||
      !saveTrust(state, trust) ||
      loadTrust(state).allows(id, now) != zeph::standard)
    return false;
  trust.revoke(id);
  if (!saveTrust(state, trust) || loadTrust(state).allows(id, now))
    return false;
  if (!writePrivate(state / L"lan-trust.dat", "ZP-LAN-2\ninvalid\n"))
    return false;
  try {
    loadTrust(state);
    return false;
  } catch (...) {
  }
  const App app{L"one", L"Demo", {}, L"one", {}};
  auto prefs = HostOptions::load(state);
  if (!prefs.allowsLaunch(app) || !prefs.agentAllow.empty() ||
      prefs.delay != 3000)
    return false;
  prefs.noLaunch.insert(L"one");
  prefs.hide.insert(L"C:\\Windows\\Explorer.EXE");
  prefs.agentAllow.insert(L"c:\\test\\样例.exe");
  prefs.delay = 5000;
  prefs.tr.value = 2;
  if (!prefs.store(state) || !prefs.store(state))
    return false;
  auto second = HostOptions::load(state);
  const App explorer{L"shell",    L"Files", {},
                     L"explorer", {},       L"c:\\windows\\explorer.exe"};
  Source folder;
  folder.app = explorer.id;
  folder.window = reinterpret_cast<HWND>(uintptr_t{1});
  if (second.allowsView(explorer) || second.allowsLaunch(explorer) ||
      second.allowsFusionWindow(folder, {{explorer.id, explorer}}, {}))
    return false;
  if (second.allowsLaunch(app) || !second.allowsView(app) ||
      second.agentAllow != prefs.agentAllow || second.delay != 5000 ||
      second.tr.value != 2)
    return false;
  std::ofstream(state / L"workspace.dat", std::ios::binary | std::ios::trunc)
      << "corrupt";
  try {
    HostOptions::load(state);
  } catch (...) {
    return true;
  }
  return false;
}
static bool deferredCatalog() {
  // Display-only access never starts an icon queue. When inspection is
  // allowed the full identities must already be available on first use.
  SessionCatalog inspect;
  if (inspect.prepare(false, false) || inspect.icons || !inspect.apps.empty() ||
      !inspect.prepare(true, false) || inspect.icons)
    return false;
  {
    SessionCatalog early;
    if (early.prepare(false, true) || !early.apps.empty() || early.icons)
      return false;
    // A mode change cannot see a partially enumerated namespace.
    if (!early.prepare(true, true) || !early.icons)
      return false;
    auto &known = early.apps[L"test:restricted"];
    known.deniedImage = L"private.exe";
    early.cancelPending();
    if (!early.prepare(false, true) ||
        !blocked(early.apps.at(L"test:restricted"), {L"private.exe"}))
      return false;
  }
  {
    // Discard a pre-switch result even if the worker finished just before
    // cancellation. A later inspection-only scope gets no icon queue.
    SessionCatalog interrupted;
    if (interrupted.prepare(false, true))
      return false;
    interrupted.cancelPending();
    if (interrupted.prepare(false, false) || interrupted.icons ||
        !interrupted.apps.empty() || !interrupted.prepare(true, false) ||
        interrupted.icons)
      return false;
  }
  // No state survives in a second connection, even on immediate shutdown.
  SessionCatalog next;
  return !next.prepare(false, true) && next.apps.empty() && !next.icons;
}
static bool lateIcons() {
  wchar_t path[32768];
  const auto n = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  if (!n || n >= std::size(path))
    return false;
  std::map<std::wstring, App> apps;
  AppIcons icons;
  for (auto key :
       {L"current", L"removed", L"renamed", L"retargeted", L"other-file"}) {
    auto &a = apps[key];
    a = {key, L"Test", path, L"original", {}};
    icons.request(a);
  }
  apps.erase(L"removed");
  apps.at(L"renamed").name = L"Another name";
  apps.at(L"retargeted").launch = L"another";
  apps.at(L"other-file").exe = L"other";
  auto &entry = apps.at(L"current");
  // Learning a process exclusion while Shell is loading must not be undone.
  entry.deniedImage = L"secret.exe";
  entry.legacyId = L"legacy";
  icons.finish();
  if (!entry.icon.empty())
    return false;
  icons.collect(apps);
  icons.collect(apps);
  if (apps.size() != 4 || entry.icon.size() != 5464 ||
      !blocked(entry, {L"secret.exe"}) || !blocked(entry, {L"legacy"}))
    return false;
  for (const auto &[key, app] : apps)
    if (key != L"current" && !app.icon.empty())
      return false;
  // A quick disconnect must not wait for the entire pending list.
  AppIcons interrupted;
  for (int i = 0; i < 12; ++i)
    interrupted.request(entry);
  return true;
}
// Explicitly opt in on a logged-in test desktop with File Explorer open.
// Examine live shell associations without changing preferences, publishing
// a track or writing any window titles or application paths to the log.
static int explorerScope() {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  wchar_t dir[MAX_PATH]{};
  auto n = GetWindowsDirectoryW(dir, MAX_PATH);
  if (!n || n >= MAX_PATH)
    return 108;
  auto old = lower(std::wstring(dir, n) + L"\\explorer.exe");
  auto catalog = applications();
  const auto rows = windows(catalog, {});
  HostOptions policy;
  unsigned checked = 0, remapped = 0;
  for (const auto &source : rows) {
    wchar_t cls[256]{};
    if (source.owner || !GetClassNameW(source.window, cls, 256) ||
        wcscmp(cls, L"CabinetWClass"))
      continue;
    if (!policy.allowsFusionWindow(source, catalog, {}))
      return 109;
    const auto &app = catalog.at(source.app);
    policy.hide.insert(old);
    if (policy.allowsView(app) ||
        policy.allowsFusionWindow(source, catalog, {}) ||
        policy.allowsLaunch(app))
      return 110;
    policy.hide.clear();
    if (!policy.allowsFusionWindow(source, catalog, {}))
      return 111;
    if (source.app != old)
      ++remapped;
    ++checked;
  }
  std::cout << "explorer_windows=" << checked << " remapped=" << remapped
            << " excluded_and_restored=" << checked << "\n";
  return checked ? 0 : 112;
}
int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--explorer-scope")
    return explorerScope();
  if (argc != 1)
    return 2;
  {
    zeph::CaptureLifetime canceled, started;
    if (!canceled.opening() || canceled.retire() || canceled.publish() ||
        canceled.ready() || canceled.opening() || !started.publish() ||
        !started.ready() || !started.retire() || started.publish() || started.ready())
      return 131;
  }
  if (!systemSelector(L"openwith", L"openwith.exe", WS_POPUP, WS_EX_TOOLWINDOW,
                      640, 480, true, true, false) ||
      !systemSelector(L"#32770", L"sample.exe", WS_POPUP, 0, 240, 180, true, false, true) ||
      !systemSelector(L"shell_dialog", L"explorer.exe", WS_POPUP, 0, 120, 80, true, true, true) ||
      !systemSelector(L"windows.ui.core.corewindow", L"app.exe", WS_POPUP, WS_EX_TOOLWINDOW,
                      300, 200, true, true, true) ||
      !systemSelector(L"windows.ui.core.corewindow", L"openwith.exe", WS_POPUP,
                      WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, 500, 420, true, true, true) ||
      !systemSelector(L"applicationframewindow", L"pickerhost.exe", 0, 0,
                      500, 420, true, true, false) ||
      !systemSelector(L"shell_dialog", L"shellhost.exe", WS_POPUP,
                      WS_EX_TOOLWINDOW, 500, 420, true, true, true) ||
      systemSelector(L"shell_dialog", L"openwith.exe", 0, WS_EX_NOACTIVATE,
                     500, 420, true, false, true) ||
      systemSelector(L"windows.ui.core.corewindow", L"shellhost.exe", WS_POPUP,
                     WS_EX_TOOLWINDOW, 500, 420, true, true, true) ||
      systemSelector(L"toastwindow", L"openwith.exe", WS_POPUP, 0, 400, 300, true, true, true) ||
      systemSelector(L"#32770", L"textinputhost.exe", WS_POPUP, 0, 400, 300, true, true, true) ||
      systemSelector(L"#32770", L"app.exe", WS_POPUP, WS_EX_NOACTIVATE, 500, 400, true, true, false) ||
      systemSelector(L"tool", L"app.exe", WS_POPUP, WS_EX_TOOLWINDOW, 500, 400, true, true, true) ||
      systemSelector(L"#32770", L"app.exe", WS_POPUP, 0, 100, 60, true, true, false) ||
      !shellChrome(L"workerw", {}) || !shellChrome(L"progman", {}) ||
      !shellChrome(L"shell_traywnd", {}) || !shellChrome(L"ime", {}) ||
      !shellChrome(L"windows.ui.core.corewindow", L"searchhost.exe") ||
      !shellChrome(L"windows.ui.core.corewindow", L"startmenuexperiencehost.exe") ||
      !shellChrome(L"windows.ui.core.corewindow", L"explorer.exe") ||
      !shellChrome(L"xamlexplorerhostislandwindow", L"explorer.exe") ||
      !shellChrome(L"toplevelwindowforoverflowxamlisland", L"explorer.exe") ||
      !shellChrome(L"multitaskingviewframe", L"explorer.exe") ||
      !shellChrome(L"foregroundstaging", L"explorer.exe") ||
      systemSelector(L"windows.ui.core.corewindow", L"searchhost.exe", WS_POPUP,
                     WS_EX_TOOLWINDOW, 640, 720, true, true, true) ||
      systemSelector(L"xamlexplorerhostislandwindow", L"explorer.exe", WS_POPUP,
                     WS_EX_TOOLWINDOW, 640, 720, true, true, true))
    return 120;
  // Build the actual events without sending input to any live desktop.
  if (!popupBackdropStyle(WS_POPUP | WS_BORDER, WS_EX_NOACTIVATE) ||
      !popupBackdropStyle(WS_POPUP | WS_DLGFRAME, 0) ||
      popupBackdropStyle(WS_POPUP | WS_CAPTION, 0) ||
      popupBackdropStyle(WS_CHILD | WS_BORDER, WS_EX_NOACTIVATE) ||
      !passivePopupStyle(WS_POPUP, WS_EX_NOACTIVATE) ||
      passivePopupStyle(WS_POPUP, 0) ||
      passivePopupStyle(WS_CHILD, WS_EX_NOACTIVATE) ||
      passivePopupStyle(WS_OVERLAPPEDWINDOW, WS_EX_NOACTIVATE) ||
      ownsForegroundPopup({}) || activeOwnedDialog({}))
    return 28;
  const LONG dragX = GetSystemMetrics(SM_CXDRAG);
  const LONG dragY = GetSystemMetrics(SM_CYDRAG);
  if (dragX <= 0 || dragY <= 0 ||
      zeph::outsideDragThreshold({0, 0}, {dragX - 1, 1 - dragY}) ||
      !zeph::outsideDragThreshold({0, 0}, {-dragX, 0}) ||
      !zeph::outsideDragThreshold({-10, -12}, {-10, -12 + dragY}) ||
      !zeph::outsideDragThreshold({LONG_MIN, LONG_MAX}, {LONG_MAX, LONG_MIN}))
    return 97;
  POINT step{};
  if (zeph::dragThresholdPoint({12, 16}, {12, 16}, step) ||
      zeph::dragThresholdPoint({-5, 9}, {58, -54}, step))
    return 98;
  if (dragX <= 16 && dragY <= 16) {
    for (LONG dx : {-350, -64, 0, 64, 375})
      for (LONG dy : {-410, -64, 0, 64, 406}) {
        if (!dx && !dy)
          continue;
        if (!zeph::dragThresholdPoint({-110, 250}, {-110 + dx, 250 + dy},
                                      step) ||
            !zeph::outsideDragThreshold({-110, 250}, step) ||
            (step.x + 110) * dx < 0 || (step.y - 250) * dy < 0 ||
            abs(step.x + 110) >= 32 || abs(step.y - 250) >= 32)
          return 99;
      }
    if (!zeph::dragThresholdPoint({LONG_MAX, LONG_MIN}, {LONG_MIN, LONG_MAX},
                                  step) ||
        step.x >= LONG_MAX || step.y <= LONG_MIN)
      return 100;
  }
  auto both = zeph::clickModifiers(0, true, true, false, false);
  if (!both.shift || !both.ctrl ||
      zeph::clickModifiers(0, true, true, true, true).any() ||
      zeph::clickModifiers(1, true, true, false, false).any() ||
      zeph::clickModifiers(0, false, false, false, false).any() ||
      zeph::clickModifiers(0, true, true, true, false).shift ||
      !zeph::clickModifiers(0, true, true, true, false).ctrl)
    return 27;
  if (!pointerPlan() || !menuPlan())
    return 31;
  INPUT move{};
  for (LONG span :
       {1, 1440, 1890, 2560, 3024, 3330, 32767, 32768, 35999, 65536}) {
    RECT screens{-2560, -1890, -2560 + span, -1890 + span};
    for (LONG i = 0; i < span; ++i) {
      if (!zeph::dragMove({screens.left + i, screens.bottom - 1 - i}, screens,
                          move) ||
          move.type != INPUT_MOUSE ||
          move.mi.dwFlags != (MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE |
                              MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK) ||
          int64_t(move.mi.dx) * span / 65536 != i ||
          int64_t(move.mi.dy) * span / 65536 != span - 1 - i)
        return 21;
    }
    if (zeph::dragMove({screens.right, screens.top}, screens, move) ||
        zeph::dragMove({screens.left, screens.bottom}, screens, move) ||
        zeph::dragMove({screens.left - 1, screens.top}, screens, move))
      return 22;
  }
  if (zeph::dragMove({0, 0}, {}, move) ||
      zeph::dragMove({0, 0}, {0, 0, 65537, 1}, move))
    return 23;
  for (bool down : {false, true}) {
    DWORD flags = down ? 0 : KEYEVENTF_KEYUP;
    for (WORD vk : {VK_LEFT, VK_RIGHT, VK_END, VK_HOME, VK_PRIOR, VK_NEXT,
                    VK_DELETE, VK_INSERT, VK_RMENU, VK_RCONTROL}) {
      auto i = zeph::keyInput(vk, down);
      if (i.type != INPUT_KEYBOARD || i.ki.wVk != vk ||
          i.ki.dwFlags != (flags | KEYEVENTF_EXTENDEDKEY))
        return 19;
    }
    for (WORD vk : {VK_NUMPAD4, VK_LMENU, VK_LCONTROL, VK_TAB, VK_F3, int('C')})
      if (zeph::keyInput(vk, down).ki.dwFlags != flags)
        return 20;
  }
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  if (!deferredCatalog())
    return 103;
  if (!lateIcons())
    return 34;
  if (!localPreferences())
    return 18;
  App desktop{L"c:\\windows\\notepad.exe",
              L"Notepad",
              L"C:\\Windows\\NOTEPAD.exe",
              L"Windows.Notepad",
              {}};
  if (!blocked(desktop, {L"notepad.exe"}) ||
      !blocked(desktop, {L"windows.notepad"}) || blocked(desktop, {L"note"}))
    return 1;
  App packaged{L"app!calculator", L"Calculator", {}, L"App!Calculator", {}};
  if (!adminCandidate(desktop) || !adminCandidate(packaged))
    return 112;
  auto invalid = desktop;
  invalid.launch.clear();
  if (adminCandidate(invalid) || requestAdminLaunch(invalid))
    return 113;
  invalid = desktop;
  invalid.exe = L"C:\\Other\\NOTEPAD.exe";
  if (adminCandidate(invalid))
    return 114;
  for (const auto path : {L"\\\\host\\share\\tool.exe", L"tool.exe",
                          L"https://example.org/tool.exe", L"C:\\temp\\task.cmd",
                          L"C:\\a\\..\\b.exe", L"C:\\Windows\\explorer.exe"}) {
    invalid.exe = path;
    invalid.id = lower(path);
    if (adminCandidate(invalid))
      return 115;
  }
  if (!blocked(packaged, {L"app!calculator"}) || blocked(packaged, {}))
    return 2;
  checkWindowImage(packaged, L"C:\\Apps\\CALC.Exe", {L"calc.exe"});
  checkWindowImage(packaged, L"C:\\Other\\Shell.exe", {L"calc.exe"});
  if (adminCandidate(packaged))
    return 116;
  if (!blocked(packaged, {L"calc.exe"}) ||
      !blocked(packaged, {L"c:\\apps\\calc.exe"}) ||
      blocked(packaged, {L"c:\\other\\calc.exe"}) || blocked(packaged, {}) ||
      blocked(packaged, {L"calc"}) || !packaged.exe.empty() ||
      packaged.launch != L"App!Calculator" || packaged.listedIn({L"calc.exe"}))
    return 101;
  auto byPath = desktop;
  checkWindowImage(byPath, L"D:\\New\\Host.EXE", {L"d:\\new\\host.exe"});
  if (!blocked(byPath, {L"d:\\new\\host.exe"}) ||
      !blocked(byPath, {L"notepad.exe"}) || blocked(byPath, {L"new.exe"}))
    return 102;
  const std::wstring shell = L"c:\\windows\\explorer.exe";
  std::map<std::wstring, App> catalog{
      {shell, {shell, L"SDK", shell, L"Microsoft.AutoGenerated.SDK", {}}},
      {L"::{folder}",
       {L"::{folder}",
        L"Files",
        L"::{folder}",
        L"Microsoft.Windows.Explorer",
        {}}}};
  matchExplorer(catalog, L"C:\\Windows\\Explorer.EXE");
  const auto &files = catalog.at(L"::{folder}");
  HostOptions shellPolicy;
  if (files.legacyId != shell || !catalog.at(shell).legacyId.empty() ||
      !blocked(files, {L"explorer.exe"}) || !blocked(files, {shell}) ||
      !blocked(files, {L"microsoft.windows.explorer"}) ||
      !shellPolicy.allowsLaunch(files))
    return 24;
  shellPolicy.noLaunch.insert(shell);
  if (shellPolicy.allowsLaunch(files) || !shellPolicy.allowsView(files))
    return 25;
  shellPolicy.hide.insert(shell);
  if (shellPolicy.allowsView(files) ||
      shellPolicy.allowsView(catalog.at(shell)))
    return 26;
  // Explorer used to be identified by its executable. A host may still
  // have that preference while discovery now returns the shell namespace.
  Source explorer;
  explorer.window = reinterpret_cast<HWND>(uintptr_t{77});
  explorer.app = files.id;
  auto dialog = explorer;
  dialog.owner = explorer.window;
  dialog.window = reinterpret_cast<HWND>(uintptr_t{78});
  if (shellPolicy.allowsFusionWindow(explorer, catalog, {}) ||
      shellPolicy.allowsFusionWindow(dialog, catalog, {}))
    return 103;
  shellPolicy.hide.clear();
  if (!shellPolicy.allowsFusionWindow(explorer, catalog, {}) ||
      !shellPolicy.allowsFusionWindow(dialog, catalog, {}) ||
      shellPolicy.allowsLaunch(files) ||
      shellPolicy.allowsFusionWindow(explorer, catalog, {L"explorer.exe"}) ||
      shellPolicy.allowsFusionWindow(explorer, {}, {}))
    return 104;
  shellPolicy.hide.insert(files.id);
  if (shellPolicy.allowsFusionWindow(dialog, catalog, {}))
    return 105;
  shellPolicy.hide.clear();
  auto bad = catalog;
  bad.at(files.id).id = shell;
  if (shellPolicy.allowsFusionWindow(explorer, bad, {}))
    return 106;
  explorer.window = nullptr;
  if (shellPolicy.allowsFusionWindow(explorer, catalog, {}))
    return 107;
  auto s = zp_session();
  Source win;
  win.window = reinterpret_cast<HWND>(uintptr_t{1});
  win.pid = 56;
  win.app = L"fixture";
  win.display = L"display1";
  win.rect = {-100, -50, 640, 530};
  auto moved = win;
  OffsetRect(&moved.rect, 235, -480);
  if (!sameWindowGrid(win, moved) || sameWindowGrid({}, {}))
    return 28;
  for (int i = 0; i < 11; ++i) {
    auto next = moved;
    switch (i) {
    case 0:
      ++next.rect.right;
      break;
    case 1:
      --next.rect.top;
      break;
    case 2:
      next.dpi = 144;
      break;
    case 3:
      next.display += L"2";
      break;
    case 4:
      ++next.pid;
      break;
    case 5:
      next.app += L"B";
      break;
    case 6:
      next.window = nullptr;
      break;
    case 7:
      next.menu = true;
      break;
    case 8:
      next.owner = win.window;
      break;
    case 9:
      next.rect = {};
      break;
    case 10:
      next.systemDialog = !win.systemDialog;
      break;
    }
    if (sameWindowGrid(win, next) || sameWindowTarget(win, next) != (i < 2) ||
        sameWindowIdentity(win, next) != (i < 4))
      return 29;
  }
  auto generation = zp_reset(s, true);
  auto a = zp_bind(s, 1, 1), b = zp_bind(s, 2, 1);
  if (zp_accept(s, generation, 1, 1, b, 1) ||
      !zp_accept(s, generation, 1, 1, a, 2))
    return 3;
  zp_remove(s, 1);
  if (zp_accept(s, generation, 1, 1, a, 3) ||
      !zp_accept(s, generation, 2, 1, b, 4))
    return 4;
  auto t = zp_bind(s, 1, 1);
  if (t == a)
    return 5;
  if (!zp_reposition(s, generation, 1, t, 2) ||
      zp_accept(s, generation, 1, 1, t, 5) ||
      !zp_accept(s, generation, 1, 2, t, 6))
    return 30;
  zp_reset(s, false);
  if (zp_accept(s, generation, 1, 2, t, 7))
    return 6;
  zp_session_free(s);
  std::cout
      << "Desktop and packaged app rules; scoped invalidation and re-open OK\n";
}
