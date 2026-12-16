// Only synthetic windows owned by this test. No desktop enumeration or logs
// of UI content. --live must be started in the interactive test desktop.
#include "../../../endpoints/windows/host/uia/uia.h"
#include <chrono>
#include <dwmapi.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

using namespace std::chrono_literals;
using namespace zeph::uia;
using winrt::Windows::Data::Json::JsonValue;

namespace {
void check(bool ok, const char *step) {
  if (!ok)
    throw std::runtime_error(step);
}
void pump(unsigned ms) {
  auto until = GetTickCount64() + ms;
  do {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    MsgWaitForMultipleObjectsEx(0, nullptr, 3, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
  } while (GetTickCount64() < until);
}
Json waitResult(std::future<Json> &f) {
  auto until = GetTickCount64() + 7500;
  while (f.wait_for(0ms) != std::future_status::ready) {
    check(GetTickCount64() < until, "supervisor did not finish");
    pump(3);
  }
  auto result = f.get();
  check(winrt::to_string(result.Stringify()).size() <= 144 * 1024, "result limit");
  return result;
}
void expect(const Json &j, const char *step, std::wstring_view error = {}) {
  bool ok = j.GetNamedBoolean(L"ok");
  auto actual = j.GetNamedString(L"error", L"");
  if (ok != error.empty() || std::wstring_view(actual) != error) {
    std::cerr << "failed step=" << step << " ok=" << ok
              << " error=" << winrt::to_string(actual) << "\n";
    throw std::runtime_error(step);
  }
}
Json action(std::wstring_view name, std::wstring_view token = {}) {
  Json j;
  j.Insert(L"action", JsonValue::CreateStringValue(name));
  if (!token.empty())
    j.Insert(L"element", JsonValue::CreateStringValue(token));
  return j;
}
Json replace(std::wstring_view token) {
  auto j = action(L"setValue", token);
  j.Insert(L"text", JsonValue::CreateStringValue(L"合成标记-UIA-42"));
  return j;
}
Json call(HWND root, const Json &request, Access access,
          DWORD pid = GetCurrentProcessId(), bool revoked = false) {
  winrt::handle cancel{CreateEventW(nullptr, TRUE, revoked, nullptr)};
  check(bool(cancel), "event");
  auto f = submit(root, pid, request, access, cancel.get());
  cancel.close(); // submit must already hold its own reference
  return waitResult(f);
}
void contracts() {
  check(!ordinaryProcess(0) && !ordinaryProcess(MAXDWORD), "unknown process");
  Access allow{true, true, 1, 2, 3};
  for (auto s : {LR"({})", LR"({"action":"find"})",
                 LR"({"action":"tree","hwnd":1})",
                 LR"({"action":"protection","input":true})",
                 LR"({"action":"tree","limit":0})",
                 LR"({"action":"tree","limit":257})",
                 LR"({"action":"tree","depth":25})",
                 LR"({"action":"tree","depth":"8"})",
                 LR"({"action":"tree","depth":1.25})",
                 LR"({"action":"tree","element":"x"})",
                 LR"({"action":"find","name":false})",
                 LR"({"action":"find","role":""})",
                 LR"({"action":"tree","focused":true})",
                 LR"({"action":"find","focused":"true"})",
                 LR"({"action":"find","focused":1})",
                 LR"({"action":"invoke","element":"bad"})",
                 LR"({"action":"setValue","text":"x"})",
                 LR"({"action":"focus","x":100,"y":100})",
                 LR"({"action":"shell","command":"test"})"}) {
    expect(call(nullptr, Json::Parse(s), allow), "validation", L"invalid-request");
  }
  auto token = std::wstring(64, L'0');
  auto longText = action(L"setValue", token);
  longText.Insert(L"text", JsonValue::CreateStringValue(std::wstring(4097, L'z')));
  expect(call(nullptr, longText, allow), "long input", L"invalid-request");
  expect(call(nullptr, action(L"tree"), Access{}), "permission", L"denied");
  expect(call(nullptr, action(L"invoke", token), {true, false, 1, 2, 3}),
         "input permission", L"denied");
  expect(call(nullptr, action(L"tree"), allow, 1, true), "pre-cancel", L"cancelled");
  expect(call(nullptr, action(L"tree"), allow), "null HWND", L"stale-target");
  std::cout << "UIA malformed requests, permissions and pre-cancel OK\n";
}

unsigned invoked{}, edits{};
LRESULT CALLBACK windowProc(HWND h, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_COMMAND && LOWORD(w) == 101 && HIWORD(w) == BN_CLICKED &&
      reinterpret_cast<HWND>(l) == GetDlgItem(h, 101))
    ++invoked;
  if (message == WM_COMMAND && LOWORD(w) == 102 && HIWORD(w) == EN_CHANGE &&
      reinterpret_cast<HWND>(l) == GetDlgItem(h, 102))
    ++edits;
  return DefWindowProcW(h, message, w, l);
}

struct Fixture {
  HWND root{}, other{}, button{}, edit{}, secret{}, toggle{}, list{}, combo{};
  Access access{true, true, 1, 2, 3};
  ~Fixture() {
    if (other && IsWindow(other))
      DestroyWindow(other);
    if (root && IsWindow(root))
      DestroyWindow(root);
  }

  void create(bool standalone = false, bool clear = false) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = windowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"ZephpaneSyntheticUIATest";
    cls.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    check(RegisterClassW(&cls) != 0, "fixture class");
    RECT area{};
    check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0), "work area");
    auto title = !standalone ? L"Zephpane UIA fixture" :
                 clear ? L"Zephpane UIA synthetic clear" : L"Zephpane UIA synthetic masked";
    auto window = [&](int x, int y, int w, int h) {
      return CreateWindowExW(0, cls.lpszClassName, title,
          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, x, y, w, h,
          nullptr, nullptr, cls.hInstance, nullptr);
    };
    if (!standalone)
      other = window(area.left + 560, area.top + 90, 260, 180);
    root = window(area.left + 30, area.top + 80, 510, 460);
    check(root && (standalone || other), "synthetic windows");
    auto control = [&](HWND owner, const wchar_t *kind, const wchar_t *label,
                       DWORD style, int y, int height, UINT_PTR id) {
      HWND h = CreateWindowExW(0, kind, label, WS_CHILD | style, 20, y,
          owner == root ? 370 : 160, height, owner, reinterpret_cast<HMENU>(id),
          cls.hInstance, nullptr);
      check(h != nullptr, "synthetic control");
      return h;
    };
    if (other)
      control(other, L"BUTTON", L"ExcludedSibling", WS_VISIBLE, 15, 30, 201);
    button = control(root, L"BUTTON", L"Synthetic Invoke",
                     WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 10, 34, 101);
    edit = control(root, L"EDIT", L"seed",
                   WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 52, 34, 102);
    if (!clear)
      secret = control(root, L"EDIT", L"SuppressedTestMarker",
                       WS_VISIBLE | WS_BORDER | ES_PASSWORD, 94, 34, 103);
    toggle = control(root, L"BUTTON", L"Synthetic Check",
                     WS_VISIBLE | BS_AUTOCHECKBOX, 136, 32, 104);
    list = control(root, L"LISTBOX", L"", WS_VISIBLE | WS_BORDER | LBS_NOTIFY,
                   176, 94, 105);
    combo = control(root, L"COMBOBOX", L"", WS_VISIBLE | CBS_DROPDOWNLIST,
                    285, 170, 106);
    control(root, L"BUTTON", L"ExcludedHidden", 0, 335, 28, 107);
    for (auto label : {L"Synthetic First", L"Synthetic Second"}) {
      check(SendMessageW(list, LB_ADDSTRING, 0, LPARAM(label)) >= 0, "list items");
      check(SendMessageW(combo, CB_ADDSTRING, 0, LPARAM(label)) >= 0, "combo items");
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    if (other)
      ShowWindow(other, SW_SHOWNOACTIVATE);
    ShowWindow(root, SW_SHOWNORMAL);
    SetForegroundWindow(root);
    SetFocus(button);
    pump(140);
    check(standalone || GetForegroundWindow() == root, "fixture needs foreground");
    check(SUCCEEDED(DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS,
        &access.frame, sizeof(RECT))), "physical frame");
    access.dpi = GetDpiForWindow(root);
  }

  Json run(const Json &q) const { return call(root, q, access); }
  Json find(std::wstring_view role, std::wstring_view name = {}) const {
    auto q = action(L"find");
    q.Insert(L"role", JsonValue::CreateStringValue(role));
    if (!name.empty())
      q.Insert(L"name", JsonValue::CreateStringValue(name));
    auto result = run(q);
    expect(result, "find");
    auto rows = result.GetNamedArray(L"nodes");
    if (rows.Size() != 1)
      std::cerr << "filter role=" << winrt::to_string(winrt::hstring(role))
                << " count=" << rows.Size() << "\n";
    check(rows.Size() == 1, "expected one visible control");
    return rows.GetObjectAt(0);
  }
  std::wstring token(std::wstring_view role, std::wstring_view name = {}) const {
    auto node = find(role, name);
    check(node.GetNamedNumber(L"x") >= 0 && node.GetNamedNumber(L"y") >= 0 &&
          node.GetNamedNumber(L"width") > 0 && node.GetNamedNumber(L"height") > 0 &&
          node.GetNamedNumber(L"x") + node.GetNamedNumber(L"width") <=
              access.frame.right - access.frame.left &&
          node.GetNamedNumber(L"y") + node.GetNamedNumber(L"height") <=
              access.frame.bottom - access.frame.top, "bounded coordinates");
    return std::wstring(node.GetNamedString(L"element"));
  }
  void verifyText(const wchar_t *expected) const {
    wchar_t value[128]{};
    GetWindowTextW(edit, value, 128);
    check(!wcscmp(value, expected), "synthetic edit mismatch");
  }
};

void checkTree(Fixture &w) {
  auto tree = w.run(action(L"tree"));
  expect(tree, "tree");
  auto raw = winrt::to_string(tree.Stringify());
  for (auto banned : {"SuppressedTestMarker", "ExcludedSibling", "ExcludedHidden",
                      "\"hwnd\"", "\"pid\"", "\"value\"", "\"runtimeId\""})
    check(raw.find(banned) == raw.npos, "tree scope or content");
  auto nodes = tree.GetNamedArray(L"nodes");
  check(nodes.Size() > 5 && nodes.GetObjectAt(0).GetNamedString(L"parent").empty(),
        "rooted tree");
  auto limited = w.run(Json::Parse(LR"({"action":"tree","limit":1})"));
  expect(limited, "tree limit");
  check(limited.GetNamedBoolean(L"truncated") &&
        limited.GetNamedString(L"truncatedBy") == L"limit" &&
        limited.GetNamedArray(L"nodes").Size() == 1, "node cap");
  auto shallow = w.run(Json::Parse(LR"({"action":"tree","depth":0})"));
  expect(shallow, "depth limit");
  check(shallow.GetNamedBoolean(L"truncated") &&
        shallow.GetNamedString(L"truncatedBy") == L"depth" &&
        shallow.GetNamedArray(L"nodes").Size() == 1, "depth cap");
  auto queryOnly = w.access;
  queryOnly.input = false;
  auto read = call(w.root, action(L"tree"), queryOnly);
  expect(read, "read-only tree");
  for (auto row : read.GetNamedArray(L"nodes"))
    check(!row.GetObject().GetNamedArray(L"actions").Size(), "read-only capability");
  auto safety = w.run(action(L"protection"));
  expect(safety, "password check");
  check(safety.GetNamedString(L"protection") == L"password" &&
        !safety.GetNamedBoolean(L"captureSafe") && !safety.HasKey(L"nodes"),
        "password veto");
  expect(call(w.root, action(L"tree"), w.access, GetCurrentProcessId() + 1),
         "wrong PID", L"stale-target");
  auto badFrame = w.access;
  ++badFrame.frame.left;
  expect(call(w.root, action(L"tree"), badFrame), "old frame", L"stale-target");
  std::cout << "UIA tree bounds, same-PID sibling isolation, password veto and caps OK\n";
}

void checkActions(Fixture &w) {
  auto id = w.token(L"Button", L"Synthetic Invoke");
  auto invoke = action(L"invoke", id);
  auto read = w.access;
  read.input = false;
  expect(call(w.root, invoke, read), "read-only invoke", L"denied");
  for (auto field : {&Access::epoch, &Access::sourceId, &Access::geometry}) {
    auto stale = w.access;
    ++(stale.*field);
    expect(call(w.root, invoke, stale), "old scope", L"stale-element");
  }
  auto bad = id;
  bad.back() = bad.back() == L'0' ? L'1' : L'0';
  expect(w.run(action(L"invoke", bad)), "forged token", L"stale-element");
  expect(call(w.other, invoke, {true, true, 1, 2, 3}), "same-PID wrong root",
         L"stale-element");
  MoveWindow(w.button, 21, 10, 370, 34, TRUE);
  expect(w.run(invoke), "drifted geometry", L"stale-element");
  MoveWindow(w.button, 20, 10, 370, 34, TRUE);
  EnableWindow(w.button, FALSE);
  check(!w.run(invoke).GetNamedBoolean(L"ok"), "disabled control");
  EnableWindow(w.button, TRUE);
  check(invoked == 0, "unexpected click");
  auto dispatched = w.run(invoke);
  expect(dispatched, "invoke");
  pump(90);
  check(dispatched.GetNamedBoolean(L"dispatched") && invoked == 1, "one invocation");

  auto box = w.token(L"CheckBox", L"Synthetic Check");
  expect(w.run(action(L"toggle", box)), "toggle");
  pump(60);
  auto checked = w.run(action(L"state", box));
  expect(checked, "toggle state");
  check(SendMessageW(w.toggle, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        checked.GetNamedObject(L"node").GetNamedNumber(L"toggleState") == 1,
        "toggle readback");

  auto item = w.token(L"ListItem", L"Synthetic Second");
  expect(w.run(action(L"select", item)), "select");
  pump(60);
  auto selected = w.run(action(L"state", item));
  expect(selected, "selection state");
  check(SendMessageW(w.list, LB_GETCURSEL, 0, 0) == 1 &&
        selected.GetNamedObject(L"node").GetNamedBoolean(L"selected"),
        "selection readback");
  auto combo = w.token(L"ComboBox");
  expect(w.run(action(L"expand", combo)), "expand");
  pump(60);
  check(SendMessageW(w.combo, CB_GETDROPPEDSTATE, 0, 0), "expanded");
  expect(w.run(action(L"collapse", w.token(L"ComboBox"))), "collapse");
  pump(60);
  check(!SendMessageW(w.combo, CB_GETDROPPEDSTATE, 0, 0), "collapsed");
  std::cout << "UIA stale targets, Invoke exactly once, Toggle, Select, Expand/Collapse OK\n";
}

void checkEdit(Fixture &w) {
  auto id = w.token(L"Edit");
  SetFocus(w.button);
  expect(w.run(replace(id)), "unfocused input", L"not-focused");
  w.verifyText(L"seed");
  expect(w.run(action(L"focus", id)), "focus");
  pump(60);
  check(GetFocus() == w.edit, "focus readback");
  auto queryOnly = w.access;
  queryOnly.input = false;
  auto focus = call(w.root, Json::Parse(
      LR"({"action":"find","focused":true,"role":"Edit"})"), queryOnly);
  expect(focus, "find focused");
  auto nodes = focus.GetNamedArray(L"nodes");
  check(nodes.Size() == 1 && nodes.GetObjectAt(0).GetNamedBoolean(L"focused") &&
            !nodes.GetObjectAt(0).HasKey(L"value") &&
            !nodes.GetObjectAt(0).GetNamedArray(L"actions").Size(),
        "focused result must be a read-only control, without text values");
  auto miss = w.run(Json::Parse(
      LR"({"action":"find","focused":true,"role":"Button"})"));
  expect(miss, "find unfocused button");
  check(!miss.GetNamedArray(L"nodes").Size(), "focus filter ignored");
  expect(w.run(replace(id)), "setValue");
  pump(60);
  w.verifyText(L"合成标记-UIA-42");
  id = w.token(L"Edit");
  auto changed = w.run(action(L"state", id));
  expect(changed, "value readback");
  check(changed.GetNamedObject(L"node").GetNamedString(L"value") ==
        L"合成标记-UIA-42", "value state");
  for (auto q : {action(L"caret", id), action(L"caret")}) {
    auto result = w.run(q);
    expect(result, "caret");
    auto box = result.GetNamedObject(L"caret");
    check(box.GetNamedNumber(L"width") > 0 &&
          box.GetNamedNumber(L"height") > 0, "caret bounds");
  }
  SendMessageW(w.edit, EM_SETREADONLY, TRUE, 0);
  check(!w.run(replace(id)).GetNamedBoolean(L"ok"), "read-only edit");
  SendMessageW(w.edit, EM_SETREADONLY, FALSE, 0);
  SendMessageW(w.edit, EM_SETPASSWORDCHAR, L'*', 0);
  check(!w.run(action(L"state", id)).GetNamedBoolean(L"ok"), "password after lookup");
  check(!w.run(replace(id)).GetNamedBoolean(L"ok"), "password write");
  SendMessageW(w.edit, EM_SETPASSWORDCHAR, 0, 0);
  w.verifyText(L"合成标记-UIA-42");
  std::cout << "UIA focused edit, Chinese replacement, caret, read-only and dynamic password OK\n";
}

void checkDenials(Fixture &w) {
  auto button = w.token(L"Button", L"Synthetic Invoke");
  auto invoke = action(L"invoke", button);
  RECT r{};
  check(GetWindowRect(w.button, &r), "occlusion coordinates");
  check(SetWindowPos(w.other, HWND_TOPMOST, r.left, r.top, r.right - r.left, 110,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW), "synthetic occlusion");
  pump(60);
  expect(w.run(invoke), "occlusion", L"occluded");
  SetForegroundWindow(w.other);
  pump(60);
  expect(w.run(invoke), "background", L"not-foreground");
  ShowWindow(w.other, SW_HIDE);
  ShowWindow(w.root, SW_MINIMIZE);
  pump(180);
  expect(w.run(action(L"tree")), "minimized", L"not-visible");
  ShowWindow(w.root, SW_RESTORE);
  SetForegroundWindow(w.root);
  pump(220);
  check(invoked == 1, "no extra click");
  DestroyWindow(w.secret);
  w.secret = nullptr;
  auto clear = w.run(action(L"protection"));
  expect(clear, "clean tree");
  check(clear.GetNamedString(L"protection") == L"clear" &&
        !clear.GetNamedBoolean(L"captureSafe"), "metadata is not pixel consent");
  if (SetWindowDisplayAffinity(w.root, WDA_EXCLUDEFROMCAPTURE)) {
    auto blocked = w.run(action(L"protection"));
    expect(blocked, "affinity probe");
    check(blocked.GetNamedString(L"protection") == L"protected",
          "display affinity denial");
    expect(w.run(action(L"tree")), "display affinity", L"protected");
    check(SetWindowDisplayAffinity(w.root, WDA_NONE), "restore affinity");
    std::cout << "UIA protected synthetic window denied\n";
  } else {
    std::cout << "UIA SetWindowDisplayAffinity unavailable (not tested)\n";
  }
  std::cout << "UIA occlusion, foreground loss, minimization and clear-tree veto OK\n";
}

void checkWatchdog(Fixture &w) {
  // Set only in this test executable. Stall before reading the input pipe.
  check(SetEnvironmentVariableW(L"ZP_UIA_TEST_STALL", L"1"), "test delay");
  winrt::handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
  auto start = GetTickCount64();
  auto f = submit(w.root, GetCurrentProcessId(), action(L"tree"), w.access, stop.get());
  expect(w.run(action(L"tree")), "no action backlog", L"busy");
  pump(150);
  check(SetEvent(stop.get()), "cancel");
  expect(waitResult(f), "cancel in flight", L"cancelled");
  check(GetTickCount64() - start < 2500, "late cancellation");
  start = GetTickCount64();
  expect(w.run(action(L"tree")), "provider timeout", L"timeout");
  auto elapsed = GetTickCount64() - start;
  check(elapsed >= 4800 && elapsed < 7000, "unexpected timeout");
  check(SetEnvironmentVariableW(L"ZP_UIA_TEST_STALL", nullptr), "clear delay");
  expect(w.run(action(L"tree")), "retry after timeout");
  std::cout << "UIA one in flight, mid-flight cancel and timeout recovery OK\n";
}
} // namespace

int wmain(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  if (argc == 2 && !wcscmp(argv[1], L"--uia-worker")) {
    if (GetEnvironmentVariableW(L"ZP_UIA_TEST_STALL", nullptr, 0))
      Sleep(10000);
    return worker();
  }
  try {
    if (argc == 2 && (!wcscmp(argv[1], L"--fixture") ||
                      !wcscmp(argv[1], L"--fixture-clear"))) {
      bool clear = !wcscmp(argv[1], L"--fixture-clear");
      Fixture fixture;
      fixture.create(true, clear);
      edits = 0;
      std::cout << std::unitbuf << "UIA fixture ready mode="
                << (clear ? "clear" : "masked") << "\n";
      auto until = GetTickCount64() + 180000;
      unsigned clicks = 0, changes = 0;
      while (IsWindow(fixture.root) && GetTickCount64() < until) {
        pump(25);
        if (clicks != invoked || changes != edits) {
          clicks = invoked;
          changes = edits;
          std::cout << "synthetic-invocations=" << clicks
                    << " edit-changes=" << changes << "\n";
        }
      }
      return 0;
    }
    if (argc > 2 || (argc == 2 && wcscmp(argv[1], L"--live")))
      return 2;
    std::cout << std::unitbuf;
    contracts();
    if (argc == 2) {
      check(ordinaryProcess(GetCurrentProcessId()),
            "interactive test requires ordinary user");
      Fixture fixture;
      fixture.create();
      checkTree(fixture);
      checkActions(fixture);
      checkEdit(fixture);
      checkDenials(fixture);
      checkWatchdog(fixture);
      std::cout << "Synthetic Win32 UIA integration OK\n";
    }
    return 0;
  } catch (const winrt::hresult_error &e) {
    std::cerr << "test HRESULT=" << std::hex << e.code().value << "\n";
  } catch (const std::exception &e) {
    std::cerr << "test failed: " << e.what() << "\n";
  }
  return 1;
}
