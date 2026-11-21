#include "capture.h"
#include "catalog.h"
#include "peer.h"
#include "session.h"
#include <chrono>
#include <cmath>
#include <conio.h>
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <objbase.h>
#include <thread>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
using namespace winrt;
using namespace Windows::Data::Json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using J = JsonObject;
static void str(J &j, const wchar_t *k, std::wstring_view v) {
  j.Insert(k, JsonValue::CreateStringValue(v));
}
static void num(J &j, const wchar_t *k, double v) {
  j.Insert(k, JsonValue::CreateNumberValue(v));
}
static uint64_t number(const J &j, const wchar_t *k) {
  double v = j.GetNamedNumber(k, 0);
  return v >= 0 && v <= 9007199254740991. && v == floor(v) ? uint64_t(v) : 0;
}
static J message(const wchar_t *kind) {
  J j;
  str(j, L"type", kind);
  return j;
}
static std::set<HWND> destroyed;
static void CALLBACK lifecycle(HWINEVENTHOOK, DWORD, HWND h, LONG obj,
                               LONG child, DWORD, DWORD) {
  if (obj == OBJID_WINDOW && child == CHILDID_SELF)
    destroyed.insert(h);
}
struct Live {
  Source source;
  uint64_t id{}, geometry = 1, track = 0;
  std::unique_ptr<Capture> capture;
  Clock::time_point retry{}, lastFrame{};
  bool presented = false, closePending = false;
  Clock::time_point repeat{};
};
static bool button(bool down, bool right) {
  INPUT i{};
  i.type = INPUT_MOUSE;
  i.mi.dwFlags = right ? (down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP)
                       : (down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP);
  return SendInput(1, &i, sizeof(i)) == 1;
}
static bool keyEvent(WORD k, bool down) {
  INPUT i{};
  i.type = INPUT_KEYBOARD;
  i.ki.wVk = k;
  i.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  return SendInput(1, &i, sizeof(i)) == 1;
}
static bool textInput(const std::wstring &text) {
  if (text.empty() || text.size() > 4096)
    return false;
  std::vector<INPUT> batch;
  for (auto c : text) {
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wScan = c;
    i.ki.dwFlags = KEYEVENTF_UNICODE;
    batch.push_back(i);
    i.ki.dwFlags |= KEYEVENTF_KEYUP;
    batch.push_back(i);
  }
  return SendInput(UINT(batch.size()), batch.data(), sizeof(INPUT)) ==
         batch.size();
}
class Host {
  zeph::Peer peer;
  std::unique_ptr<Session, decltype(&zp_session_free)> state{zp_session(),
                                                             zp_session_free};
  std::map<std::wstring, App> apps;
  std::set<std::wstring> rules;
  std::map<uint64_t, Live> live;
  std::map<std::wstring, std::wstring> cache;
  uint64_t serial = 0, epoch = 0, lastControl = 0, revision = 0;
  bool approved = false, fusion = false, dirty = true;
  std::wstring display, device;
  std::filesystem::path ruleFile;
  HWND focus{};
  HWND localGesture{};
  std::set<WORD> keys;
  bool left = false, right = false;
  struct Launch {
    uint64_t operation;
    std::wstring app;
    std::set<uint64_t> existing;
    Clock::time_point deadline;
  };
  std::vector<Launch> launches;
  Clock::time_point scan{};
  void send(J j) {
    num(j, L"revision", ++revision);
    num(j, L"epoch", epoch);
    if (!peer.send(to_string(j.Stringify())))
      throw std::runtime_error("control delivery failed");
  }
  void release() {
    for (auto key : keys)
      keyEvent(key, false);
    keys.clear();
    if (left)
      button(false, false);
    if (right)
      button(false, true);
    left = right = false;
    focus = nullptr;
    localGesture = nullptr;
  }
  void stopTrack(Live &l) {
    if (l.source.window && l.source.window == focus)
      release();
    if (l.track) {
      peer.remove(l.track);
      zp_remove(state.get(), l.id);
    }
    l.track = 0;
    l.capture.reset();
    l.presented = false;
  }
  void reset() {
    release();
    for (auto &[id, l] : live)
      stopTrack(l);
    epoch = zp_reset(state.get(), approved);
    launches.clear();
    cache.clear();
    dirty = true;
  }
  std::set<std::wstring> readRules() {
    std::set<std::wstring> r;
    std::ifstream f(ruleFile, std::ios::binary);
    if (!f && std::filesystem::exists(ruleFile))
      throw std::runtime_error("cannot read blacklist");
    for (std::string s; std::getline(f, s);) {
      if (s.starts_with("\xEF\xBB\xBF"))
        s.erase(0, 3);
      auto first = s.find_first_not_of(" \t\r");
      if (first == s.npos)
        continue;
      s = s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
      if (!s.empty() && s[0] != '#')
        r.insert(lower(std::wstring(to_hstring(s))));
    }
    return r;
  }
  void delta(const std::wstring &key, J j, std::set<std::wstring> &seen) {
    seen.insert(key);
    auto wire = std::wstring(j.Stringify());
    if (cache[key] != wire) {
      send(j);
      cache[key] = std::move(wire);
    }
  }
  void refresh() {
    auto fresh = readRules();
    if (fresh != rules)
      rules = std::move(fresh);
    auto screens = displays();
    if (screens.empty())
      throw std::runtime_error("no display in this desktop");
    if (std::none_of(screens.begin(), screens.end(),
                     [&](auto &s) { return s.display == display; })) {
      display = screens.front().display;
      reset();
    }
    auto rows = windows(apps, rules);
    rows.insert(rows.end(), screens.begin(), screens.end());
    std::set<uint64_t> alive;
    for (auto &s : rows) {
      auto it = std::find_if(live.begin(), live.end(), [&](auto &kv) {
        auto &old = kv.second.source;
        return old.window == s.window && old.monitor == s.monitor &&
               old.pid == s.pid && old.app == s.app &&
               !destroyed.contains(s.window);
      });
      if (it == live.end()) {
        uint64_t id = ++serial;
        it = live.try_emplace(id).first;
        it->second.id = id;
      }
      auto &l = it->second;
      alive.insert(l.id);
      if (!EqualRect(&s.rect, &l.source.rect) || l.source.dpi != s.dpi) {
        if (l.track)
          stopTrack(l);
        ++l.geometry;
      }
      l.source = std::move(s);
    }
    destroyed.clear();
    for (auto it = live.begin(); it != live.end();) {
      if (!alive.contains(it->first)) {
        stopTrack(it->second);
        it = live.erase(it);
      } else
        ++it;
    }
    if (dirty) {
      auto j = message(L"reset");
      num(j, L"epoch", epoch);
      str(j, L"device", device);
      str(j, L"mode", fusion ? L"fusion" : L"desktop");
      str(j, L"display", display);
      send(j);
      dirty = false;
    }
    std::set<std::wstring> seen;
    JsonArray batch;
    auto flush = [&] {
      if (batch.Size()) {
        auto group = message(L"apps");
        group.Insert(L"rows", batch);
        send(group);
        batch = JsonArray();
      }
    };
    for (auto &[id, a] : apps) {
      if (!fusion || blocked(a, rules))
        continue;
      auto j = message(L"app");
      str(j, L"app", id);
      str(j, L"title", a.name);
      str(j, L"icon", a.icon);
      j.Insert(L"launchable", JsonValue::CreateBooleanValue(!a.launch.empty()));
      auto key = L"a" + id;
      seen.insert(key);
      auto value = std::wstring(j.Stringify());
      if (cache[key] != value) {
        batch.Append(j);
        cache[key] = std::move(value);
        if (batch.Size() >= 12)
          flush();
      }
    }
    flush();
    for (auto &[id, l] : live) {
      auto &s = l.source;
      bool visible =
          fusion ? bool(s.window) : (!s.window && s.display == display);
      if (!s.window) {
        auto j = message(L"display");
        str(j, L"display", s.display);
        delta(L"d" + s.display, j, seen);
      }
      if (!visible) {
        stopTrack(l);
        continue;
      }
      if (!l.capture && Clock::now() >= l.retry) {
        try {
          l.capture = std::make_unique<Capture>(s.window, s.monitor);
          l.track = zp_bind(state.get(), id, l.geometry);
          if (!peer.publish(l.track))
            throw std::runtime_error("video track");
          l.lastFrame = Clock::now();
        } catch (...) {
          stopTrack(l);
          l.retry = Clock::now() + 2s;
        }
      }
      auto j = message(L"source");
      num(j, L"id", id);
      num(j, L"track", l.track);
      num(j, L"geometry", l.geometry);
      num(j, L"epoch", epoch);
      str(j, L"app", s.app);
      str(j, L"title", s.title);
      str(j, L"display", s.display);
      num(j, L"x", s.rect.left);
      num(j, L"y", s.rect.top);
      num(j, L"width", s.rect.right - s.rect.left);
      num(j, L"height", s.rect.bottom - s.rect.top);
      num(j, L"dpi", s.dpi);
      uint64_t owner = 0;
      for (auto &[oid, o] : live)
        if (s.owner && o.source.window == s.owner)
          owner = oid;
      num(j, L"owner", owner);
      if (!cache.contains(L"s" + std::to_wstring(id)) ||
          cache[L"s" + std::to_wstring(id)] != std::wstring(j.Stringify()))
        std::cout << "source=" << id << " track=" << l.track
                  << " geometry=" << l.geometry << " rect=" << s.rect.left
                  << "," << s.rect.top << "," << s.rect.right << ","
                  << s.rect.bottom << " dpi=" << s.dpi << "\n";
      delta(L"s" + std::to_wstring(id), j, seen);
    }
    for (auto it = cache.begin(); it != cache.end();) {
      if (seen.contains(it->first)) {
        ++it;
        continue;
      }
      auto j = message(L"remove");
      str(j, L"key", it->first);
      send(j);
      it = cache.erase(it);
    }
    for (auto it = launches.begin(); it != launches.end();) {
      uint64_t target = 0;
      for (const auto &[id, l] : live)
        if (l.source.app == it->app && l.source.window &&
            (!it->existing.contains(id) ||
             GetForegroundWindow() == l.source.window)) {
          target = id;
          break;
        }
      if (!target && Clock::now() < it->deadline &&
          !blocked(apps.at(it->app), rules)) {
        ++it;
        continue;
      }
      auto result = message(L"launchResult");
      num(result, L"op", it->operation);
      num(result, L"id", target);
      send(result);
      it = launches.erase(it);
    }
    scan = Clock::now() + 200ms;
  }
  bool operate(Live &l, const J &j, std::wstring action) {
    auto &s = l.source;
    const HWND h = s.window;
    if (h) {
      DWORD pid = 0;
      GetWindowThreadProcessId(h, &pid);
      RECT now{};
      if (!IsWindowVisible(h) || IsIconic(h) || pid != s.pid ||
          destroyed.contains(h) ||
          FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &now,
                                       sizeof(now))) ||
          !EqualRect(&now, &s.rect))
        return false;
      if (action == L"activate") {
        release();
        HWND target = s.menu ? s.owner : h;
        SetForegroundWindow(target);
        focus = GetForegroundWindow() == target ? target : nullptr;
        return focus != nullptr;
      }
      if (action == L"close") {
        if (l.closePending || !IsWindowEnabled(h))
          return false;
        l.closePending = PostMessageW(h, WM_CLOSE, 0, 0);
        return l.closePending;
      }
      if (action == L"resize") {
        int w = int(number(j, L"width")), height = int(number(j, L"height"));
        if (w < 32 || height < 24 || w > 8192 || height > 8192)
          return false;
        RECT outer{};
        GetWindowRect(h, &outer);
        return SetWindowPos(
            h, nullptr, 0, 0,
            w + (outer.right - outer.left) - (s.rect.right - s.rect.left),
            height + (outer.bottom - outer.top) - (s.rect.bottom - s.rect.top),
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
      }
    }
    if (localGesture && localGesture == h &&
        (action == L"up" || action == L"move")) {
      if (action == L"up")
        localGesture = nullptr;
      return true;
    }
    if (action == L"blur") {
      release();
      return true;
    }
    if (action == L"down" || action == L"up" || action == L"move" ||
        action == L"wheel") {
      double x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
      // A held drag can leave a window to detach a browser tab.
      bool dragging = left && h && focus == h && GetForegroundWindow() == h;
      if (!std::isfinite(x) || !std::isfinite(y) || x < -1 || x > 2 || y < -1 ||
          y > 2)
        return false;
      if (!dragging && (x < 0 || x >= 1 || y < 0 || y >= 1))
        return false;
      POINT point{s.rect.left + LONG(x * (s.rect.right - s.rect.left)),
                  s.rect.top + LONG(y * (s.rect.bottom - s.rect.top))};
      if (h && !s.menu && action == L"down" && GetForegroundWindow() != h)
        SetForegroundWindow(h);
      HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
      if (!dragging && h && hit != h) {
        release();
        return false;
      }
      if (h && action == L"down" && !j.GetNamedBoolean(L"right", false)) {
        DWORD_PTR hitCode = 0;
        if (!SendMessageTimeoutW(h, WM_NCHITTEST, 0,
                                 MAKELPARAM(point.x, point.y), SMTO_ABORTIFHUNG,
                                 80, &hitCode))
          return false;
        if (hitCode == HTCAPTION || hitCode == HTMINBUTTON) {
          localGesture = h;
          auto local = message(L"local");
          num(local, L"id", l.id);
          str(local, L"kind", hitCode == HTCAPTION ? L"move" : L"minimize");
          send(local);
          return true;
        }
      }
      if (!SetCursorPos(point.x, point.y))
        return false;
      if (action == L"down" && (!h || IsWindowEnabled(h)))
        l.closePending = false;
      if (action == L"move")
        return true;
      if (action == L"wheel") {
        INPUT i{};
        i.type = INPUT_MOUSE;
        i.mi.dwFlags = MOUSEEVENTF_WHEEL;
        i.mi.mouseData =
            DWORD(std::clamp(j.GetNamedNumber(L"delta", 0), -1200., 1200.));
        return SendInput(1, &i, sizeof(i)) == 1;
      }
      bool secondary = j.GetNamedBoolean(L"right", false);
      bool down = action == L"down";
      if (!button(down, secondary))
        return false;
      (secondary ? right : left) = down;
      if (down)
        focus = s.menu ? s.owner : (h ? h : hit);
      return true;
    }
    if (!focus || GetForegroundWindow() != focus ||
        (h && focus != (s.menu ? s.owner : h))) {
      release();
      return false;
    }
    if (h && IsWindowEnabled(h))
      l.closePending = false;
    if (action == L"text")
      return textInput(std::wstring(j.GetNamedString(L"text", L"")));
    if (action == L"key") {
      auto vk = number(j, L"vk");
      if (vk < 1 || vk > 254)
        return false;
      bool down = j.GetNamedBoolean(L"down", false);
      if (!keyEvent(WORD(vk), down))
        return false;
      if (down)
        keys.insert(WORD(vk));
      else
        keys.erase(WORD(vk));
      return true;
    }
    return false;
  }
  void control(const J &j) {
    if (!approved || !interactiveDesktop())
      return;
    auto action = std::wstring(j.GetNamedString(L"action", L""));
    auto op = number(j, L"op"), e = number(j, L"epoch");
    bool ok = false;
    if (op > lastControl && e == epoch) {
      lastControl = op;
      if (action == L"mode" || action == L"display") {
        if (action == L"mode")
          fusion = j.GetNamedString(L"mode", L"") == L"fusion";
        else {
          display = j.GetNamedString(L"display", L"");
          fusion = false;
        }
        reset();
        refresh();
        ok = true;
      } else if (action == L"launch" && fusion) {
        auto app = apps.find(std::wstring(j.GetNamedString(L"app", L"")));
        ok = app != apps.end() && !blocked(app->second, rules) &&
             launchApp(app->second);
        if (ok) {
          Launch launch{
              op, app->first, {}, Clock::now() + std::chrono::seconds(12)};
          for (const auto &[id, l] : live)
            if (l.source.app == launch.app)
              launch.existing.insert(id);
          launches.push_back(std::move(launch));
        }
      } else {
        auto id = number(j, L"id");
        auto it = live.find(id);
        if (it != live.end() && it->second.presented &&
            zp_accept(state.get(), e, id, number(j, L"geometry"),
                      number(j, L"track"), op))
          ok = operate(it->second, j, action);
      }
    }
    auto ack = message(L"ack");
    num(ack, L"op", op);
    str(ack, L"action", action);
    ack.Insert(L"ok", JsonValue::CreateBooleanValue(ok));
    send(ack);
    std::cout << "op=" << op << " source=" << number(j, L"id")
              << " geom=" << number(j, L"geometry")
              << " action=" << to_string(action) << " ok=" << ok << "\n";
  }

public:
  Host(const std::string &address, const std::filesystem::path &rules)
      : peer(true, address), ruleFile(rules) {
    auto file = ruleFile.parent_path() / L"device-id.txt";
    std::ifstream prior(file);
    std::string id;
    std::getline(prior, id);
    if (id.empty()) {
      GUID g{};
      check_hresult(CoCreateGuid(&g));
      wchar_t guid[40]{};
      StringFromGUID2(g, guid, 40);
      id = to_string(guid);
      std::ofstream out(file, std::ios::trunc);
      out << id;
      if (!out)
        throw std::runtime_error("cannot save local device ID");
    }
    device = to_hstring(id);
  }
  ~Host() { release(); }
  int run() {
    auto hook = SetWinEventHook(
        EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, nullptr, lifecycle, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!hook)
      throw std::runtime_error("window lifecycle hook unavailable");
    struct Hook {
      HWINEVENTHOOK h;
      ~Hook() { UnhookWinEvent(h); }
    } guard{hook};
    for (;;) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (_kbhit() && tolower(_getch()) == 'q')
        return 0;
      if (approved && !interactiveDesktop()) {
        release();
        std::cout << "desktop locked; consent ended\n";
        return 0;
      }
      if (approved && focus && GetForegroundWindow() != focus)
        release();
      if (approved && (Clock::now() >= scan || !destroyed.empty()))
        refresh();
      for (auto &e : peer.poll()) {
        if (e.kind == zeph::Event::Fault) {
          std::cerr << e.text << "\n";
          return 1;
        }
        if (e.kind == zeph::Event::Route)
          std::cout << "ICE " << e.text << "\n";
        if (e.kind == zeph::Event::Pair) {
          auto prompt = L"Compare BOTH codes on the Mac:\n" +
                        std::wstring(to_hstring(e.text)) +
                        L"\n\nAllow this Mac to view your desktop and control "
                        L"apps?\nPress Q in the host console to end sharing.";
          if (MessageBoxW(nullptr, prompt.c_str(), L"Zephpane — local approval",
                          MB_YESNO | MB_DEFBUTTON2 | MB_TOPMOST) != IDYES)
            return 0;
          if (!interactiveDesktop())
            return 1;
          approved = true;
          apps = applications();
          reset();
          refresh();
        }
        if (e.kind == zeph::Event::Control && approved) {
          if (readRules() != rules)
            refresh();
          control(J::Parse(to_hstring(e.text)));
        }
      }
      if (approved)
        for (auto &[id, l] : live)
          if (l.capture) {
            auto r = l.source.rect;
            try {
              if (l.capture->frame(r.right - r.left, r.bottom - r.top,
                                   [&](auto p, int stride) {
                                     peer.push(l.track, r.right - r.left,
                                               r.bottom - r.top, p, stride);
                                   })) {
                l.presented = true;
                l.lastFrame = Clock::now();
                l.repeat = l.lastFrame + 500ms;
              } else if (l.presented && Clock::now() >= l.repeat) {
                peer.repeat(l.track);
                l.repeat = Clock::now() + 500ms;
              } else if (!l.presented && Clock::now() - l.lastFrame > 3s) {
                stopTrack(l);
                l.retry = Clock::now() + 1s;
                scan = {};
              }
            } catch (...) {
              stopTrack(l);
              l.retry = Clock::now() + 1s;
              scan = {};
            }
          }
      std::this_thread::sleep_for(15ms);
    }
  }
};
int wmain(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  init_apartment(apartment_type::multi_threaded);
  try {
    if (argc == 2 && !wcscmp(argv[1], L"--version")) {
      std::cout << "Zephpane " << ZP_BUILD << "\n";
      return 0;
    }
    if (argc == 2 && !wcscmp(argv[1], L"--displays")) {
      for (auto &s : displays())
        std::wcout << s.display << L" " << s.rect.left << L"," << s.rect.top
                   << L" " << s.rect.right - s.rect.left << L"x"
                   << s.rect.bottom - s.rect.top << L" primary=" << s.primary
                   << L"\n";
      return 0;
    }
    if (argc == 2 && !wcscmp(argv[1], L"--probe")) {
      auto apps = applications();
      auto count = apps.size();
      auto rows = windows(apps, {});
      std::cout << "displays=" << displays().size()
                << " launch_catalog=" << count << " windows=" << rows.size()
                << "\n";
      for (auto &[id, a] : apps)
        if (id.find(L"calculator") != id.npos ||
            id.find(L"notepad") != id.npos || id.find(L"msedge") != id.npos)
          std::cout << "sample=" << to_string(a.name)
                    << " has_icon=" << !a.icon.empty()
                    << " launchable=" << !a.launch.empty() << "\n";
      return count ? 0 : 3;
    }
    if (argc == 2 && !wcscmp(argv[1], L"--apps")) {
      auto apps = applications();
      windows(apps, {});
      for (const auto &[id, a] : apps)
        std::wcout << a.name << L" | " << id << L" | " << a.exe << L"\n";
      return 0;
    }
    if (argc < 2) {
      std::cerr << "Usage: ZephpaneHost 192.168.x.x:48730 [blacklist.txt]\n";
      return 2;
    }
    if (!interactiveDesktop()) {
      std::cerr << "Start the host in the logged-in Windows desktop.\n";
      return 2;
    }
    std::cout << "Zephpane " << ZP_BUILD
              << " | Q in this console ends sharing\n";
    winrt::handle exclusive(
        CreateMutexW(nullptr, FALSE, L"Local\\ZephpanePhaseOneHost"));
    if (!exclusive || GetLastError() == ERROR_ALREADY_EXISTS) {
      std::cerr << "A host already owns this Windows session.\n";
      return 2;
    }
    std::cout << std::unitbuf;
    Host host(to_string(argv[1]), argc > 2 ? argv[2] : L"blacklist.txt");
    return host.run();
  } catch (const hresult_error &e) {
    std::cerr << to_string(e.message()) << "\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
  }
  return 1;
}
