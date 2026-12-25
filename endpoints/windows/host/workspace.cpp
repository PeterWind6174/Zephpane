// IP_ADAPTER_ADDRESSES requires Winsock declarations before iphlpapi.h.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "application-scope.h"
#include "build-id.h"
#include "trust-store.h"
#include "lan-presence.h"
#include "workspace.h"
#include <algorithm>
#include <array>
#include <commctrl.h>
#include <future>
#include <iostream>
#include <iphlpapi.h>
#include <netioapi.h>
#include <netlistmgr.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdexcept>
#include <winrt/base.h>

namespace fs = std::filesystem;
namespace {
void set(HWND h, int id, const std::wstring &str) {
  if (!id)
    SetWindowTextW(h, str.c_str());
  else
    SetDlgItemTextW(h, id, str.c_str());
}
std::wstring get(HWND h, int id) {
  wchar_t buffer[1024]{};
  GetDlgItemTextW(h, id, buffer, 1024);
  return buffer;
}
void mark(HWND h, int id, bool value) {
  CheckDlgButton(h, id, value ? BST_CHECKED : BST_UNCHECKED);
}
bool checked(HWND h, int id) {
  return IsDlgButtonChecked(h, id) == BST_CHECKED;
}
void icon(HWND h) {
  HICON image = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  SendMessageW(h, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(image));
  SendMessageW(h, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(image));
}
void add(HWND h, int id, const wchar_t *text) {
  SendDlgItemMessageW(h, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
}
std::wstring localAddress(GUID *selected = nullptr) {
  ULONG bytes = 16384;
  std::vector<unsigned char> data(bytes);
  for (unsigned i = 0; i < 3; ++i) {
    auto first = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(data.data());
    auto err = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS,
        nullptr, first, &bytes);
    if (err == ERROR_BUFFER_OVERFLOW) {
      data.resize(bytes);
      continue;
    }
    if (err)
      break;
    std::wstring fallback;
    int best{};
    for (auto item = first; item; item = item->Next) {
      if (item->OperStatus != IfOperStatusUp ||
          (item->IfType != IF_TYPE_ETHERNET_CSMACD &&
           item->IfType != IF_TYPE_IEEE80211))
        continue;
      MIB_IF_ROW2 row{};
      row.InterfaceIndex = item->IfIndex;
      const bool physical = GetIfEntry2(&row) == NO_ERROR &&
                            row.InterfaceAndOperStatusFlags.HardwareInterface;
      for (auto ip = item->FirstUnicastAddress; ip; ip = ip->Next) {
        auto addr = reinterpret_cast<sockaddr_in *>(ip->Address.lpSockaddr);
        wchar_t buf[INET_ADDRSTRLEN]{};
        if (!addr || addr->sin_family != AF_INET ||
            !InetNtopW(AF_INET, &addr->sin_addr, buf, INET_ADDRSTRLEN))
          continue;
        std::wstring result(buf);
        if (result.starts_with(L"169.254.") || result.starts_with(L"127."))
          continue;
        const auto &bytes = addr->sin_addr.S_un.S_un_b;
        const bool privateAddress =
            bytes.s_b1 == 10 ||
            (bytes.s_b1 == 172 && bytes.s_b2 >= 16 && bytes.s_b2 < 32) ||
            (bytes.s_b1 == 192 && bytes.s_b2 == 168);
        if (!privateAddress)
          continue;
        int score =
            1 + (physical ? 4 : 0) + (item->FirstGatewayAddress ? 2 : 0);
        if (score > best) {
          fallback = result + L":48730";
          if (selected && ConvertInterfaceLuidToGuid(&item->Luid, selected) != NO_ERROR)
            *selected = {};
          best = score;
        }
      }
    }
    return fallback;
  }
  return {};
}
bool normalize(std::wstring &text) {
  if (text.find_first_not_of(L"0123456789.:") != text.npos || text.empty() ||
      text.size() > 21)
    return false;
  auto n = text.find(L':');
  if (n == text.npos) {
    n = text.size();
    text += L":48730";
  }
  if (text.find(L':', n + 1) != text.npos || text.size() - n > 6)
    return false;
  wchar_t *end{};
  auto port = wcstoul(text.c_str() + n + 1, &end, 10);
  if (!end || *end)
    return false;
  IN_ADDR ip{};
  if (!port || port > 65535 ||
      InetPtonW(AF_INET, text.substr(0, n).c_str(), &ip) != 1)
    return false;
  // Match the direct signaling socket's IPv4 gate in session-core.
  const auto &b = ip.S_un.S_un_b;
  return b.s_b1 == 10 || b.s_b1 == 127 ||
         (b.s_b1 == 172 && b.s_b2 >= 16 && b.s_b2 <= 31) ||
         (b.s_b1 == 192 && b.s_b2 == 168) ||
         (b.s_b1 == 169 && b.s_b2 == 254);
}

} // namespace

ScopeCatalog scopeApplications(const HostOptions &working) {
  return scopeLibrary(working, nullptr);
}
ScopeCatalog scopeLibrary(const HostOptions &working, ScopeArtwork *images) {
  auto *icons = images ? &images->icons : nullptr;
  auto catalog = applications(icons);
  auto rows = windows(catalog, {}, icons);
  ScopeCatalog apps;
  std::set<std::wstring> added, keys, paths;
  auto picked = [&](auto &path) {
    return working.agentAllow.contains(path) ||
           working.agentDeny.contains(path) ||
           working.agentCapture.contains(path);
  };
  for (const auto &s : rows) {
    if (s.owner || s.menu || !catalog.contains(s.app))
      continue;
    auto &entry = catalog.at(s.app);
    auto real = applicationImage(s, entry);
    if (!real || !added.insert(s.app + L"\n" + real->path).second)
      continue;
    keys.insert(s.app);
    paths.insert(real->path);
    apps.push_back({s.app, entry.name, real->path, true,
                    real->content.window != nullptr, picked(real->path),
                    entry.legacyId, !entry.launch.empty()});
  }
  for (const auto &[id, a] : catalog)
    if (!a.launch.empty() && keys.insert(id).second)
      apps.push_back({id,
                      a.name,
                      {},
                      false,
                      false,
                      a.listedIn(working.hide) || a.listedIn(working.noLaunch),
                      a.legacyId, true});
  // Keep grants for removed apps visible and revocable, with no ability to
  // grant new access via arbitrary paths or an unverified old selection.
  for (auto source :
       {&working.agentAllow, &working.agentDeny, &working.agentCapture})
    for (auto &path : *source)
      if (paths.insert(path).second)
        apps.push_back({{},
                        fs::path(path).filename().wstring(),
                        path,
                        false,
                        false,
                        true});
  for (auto source : {&working.hide, &working.noLaunch})
    for (auto &id : *source)
      if (keys.insert(id).second)
        apps.push_back({id, id, {}, false, false, true});
  std::stable_sort(apps.begin(), apps.end(), [](auto &a, auto &b) {
    if (a.live != b.live)
      return a.live;
    if (a.configured != b.configured)
      return a.configured;
    return lower(a.label) < lower(b.label);
  });
  if (images)
    images->apps = std::move(catalog);
  return apps;
}

namespace {
class ApplicationDialog {
  HostOptions working;
  std::vector<ScopeApplication> apps;
  std::vector<size_t> visible;
  HWND hwnd{};
  Workspace &owner;
  const Language tr;
  ScopeApplication *choice() {
    auto i = SendDlgItemMessageW(hwnd, 322, LB_GETCURSEL, 0, 0);
    if (i < 0 || size_t(i) >= visible.size())
      return nullptr;
    return &apps[visible[size_t(i)]];
  }
  void refresh() {
    apps = scopeApplications(working);
    filter();
  }
  void filter() {
    visible.clear();
    SendDlgItemMessageW(hwnd, 322, LB_RESETCONTENT, 0, 0);
    auto query = lower(get(hwnd, 321));
    for (size_t index = 0; index < apps.size(); ++index) {
      const auto &app = apps[index];
      if (!app.matches(query))
        continue;
      std::wstring label = app.live         ? L"●  "
                           : app.configured ? L"◇  "
                                            : L"    ";
      label += app.label;
      if (SendDlgItemMessageW(hwnd, 322, LB_ADDSTRING, 0,
                              reinterpret_cast<LPARAM>(label.c_str())) >= 0)
        visible.push_back(index);
    }
    if (!visible.empty())
      SendDlgItemMessageW(hwnd, 322, LB_SETCURSEL, 0, 0);
    populate();
  }
  void populate() {
    auto item = choice();
    for (int i = 325; i <= 329; ++i) {
      EnableWindow(GetDlgItem(hwnd, i), FALSE);
      mark(hwnd, i, false);
    }
    set(hwnd, 323,
        item ? item->label
             : tr(L"无匹配项", L"無相符項目", L"No matching apps"));
    set(hwnd, 324, item ? (!item->path.empty() ? item->path : item->key) : L"");
    if (!item) {
      set(hwnd, 330, L"");
      return;
    }
    const auto state = item->access(working);
    for (unsigned i = 0; i < ScopeApplication::Count; ++i) {
      mark(hwnd, 325 + i, state.flags[i].checked);
      EnableWindow(GetDlgItem(hwnd, 325 + i), state.flags[i].editable);
    }
    if (state.inherited) {
      set(hwnd, 330,
          tr(L"旧版限制仍适用。请先在以下路径对应的条目中修改 ",
             L"舊版限制仍適用。請先在以下路徑對應的項目中修改 ",
             L"An older restriction applies. Edit the entry for ") +
              item->legacyId);
      return;
    }
    set(hwnd, 330,
        !item->live
            ? tr(L"先打开应用并刷新以验证进程。已保存的旧授权可在此撤销。",
                 L"先開啟程式並重新整理以驗證程序。在此可撤銷舊授權。",
                 L"Open the app and refresh to verify it. You can revoke "
                 L"existing grants here.")
        : item->framed
            ? tr(L"系统外框不提供截图。每次连接仍需确认 Agent 权限。",
                 L"系統外框不提供截圖。每次連線仍須確認 Agent 權限。",
                 L"Shared frame capture is off. Each session still requires "
                 L"approval.")
            : tr(L"按实际程序路径授权。下次连接仍需确认。禁止优先，整屏仍显示实"
                 L"际桌面。",
                 L"依實際程式路徑授權。下次連線仍須確認。禁止優先，整個桌面仍可"
                 L"見。",
                 L"Matches the actual executable. Deny wins. The desktop "
                 L"remains visible. Each session requires consent."));
  }
  void change(int control) {
    auto app = choice();
    if (!app || !IsWindowEnabled(GetDlgItem(hwnd, control)))
      return;
    app->set(working, unsigned(control - 325), checked(hwnd, control));
    populate();
  }
  static INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM w,
                               LPARAM param) noexcept {
    auto self =
        reinterpret_cast<ApplicationDialog *>(GetWindowLongPtrW(h, DWLP_USER));
    try {
      if (msg == WM_INITDIALOG) {
        self = reinterpret_cast<ApplicationDialog *>(param);
        SetWindowLongPtrW(h, DWLP_USER, param);
        self->hwnd = h;
        const auto tr = self->tr;
        icon(h);
        set(h, 0,
            tr(L"Zephpane · 应用范围", L"Zephpane · 應用程式範圍",
               L"Zephpane · App scope"));
        SendDlgItemMessageW(h, 321, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(
                                tr(L"搜索应用或文件名", L"搜尋應用程式或檔名",
                                   L"Search app or filename")));
        set(h, 325,
            tr(L"从融合中排除", L"從融合中排除", L"Exclude from Fusion"));
        set(h, 326,
            tr(L"禁止远程启动", L"禁止遠端啟動", L"Block remote launch"));
        set(h, 327,
            tr(L"禁止 Agent 访问", L"禁止 Agent 存取", L"Block agent access"));
        set(h, 328,
            tr(L"允许 Agent 查询", L"允許 Agent 查詢",
               L"Allow agent inspection"));
        set(h, 329,
            tr(L"允许 Agent 窗口截图", L"允許 Agent 視窗截圖",
               L"Allow agent window capture"));
        set(h, 331, tr(L"刷新应用", L"重新整理", L"Refresh"));
        set(h, IDOK, tr(L"保存", L"儲存", L"Save"));
        set(h, IDCANCEL, tr(L"取消", L"取消", L"Cancel"));
        self->refresh();
        return TRUE;
      }
      if (!self)
        return FALSE;
      auto id = LOWORD(w);
      if (msg == WM_CLOSE || (msg == WM_COMMAND && id == IDCANCEL)) {
        EndDialog(h, IDCANCEL);
        return TRUE;
      }
      if (msg != WM_COMMAND)
        return FALSE;
      if (id == 321 && HIWORD(w) == EN_CHANGE)
        self->filter();
      else if (id == 322 && HIWORD(w) == LBN_SELCHANGE)
        self->populate();
      else if (id >= 325 && id <= 329 && HIWORD(w) == BN_CLICKED)
        self->change(id);
      else if (id == 331)
        self->refresh();
      else if (id == IDOK) {
        if (!scopeVerified(self->owner.prefs, self->working, {}) &&
            !scopeVerified(self->owner.prefs, self->working,
                           scopeApplications(self->working)))
          throw std::runtime_error("application no longer available");
        if (!self->working.store(self->owner.state))
          throw std::runtime_error("store");
        self->owner.prefs = self->working;
        self->owner.saved();
        EndDialog(h, IDOK);
      } else
        return FALSE;
      return TRUE;
    } catch (...) {
      EndDialog(h, -1);
      return TRUE;
    }
  }

public:
  explicit ApplicationDialog(Workspace &host)
      : working(host.prefs), owner(host), tr(working.tr) {}
  INT_PTR show(HWND h) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(106), h,
                           proc, reinterpret_cast<LPARAM>(this));
  }
};

class TrustedDialog {
  Workspace &owner;
  Language tr;
  HWND dialog{};
  zeph::LocalTrust trust;
  std::vector<std::string> keys;
  std::string choice() {
    auto i = SendDlgItemMessageW(dialog, 341, LB_GETCURSEL, 0, 0);
    return i < 0 || size_t(i) >= keys.size() ? std::string{}
                                             : keys.at(size_t(i));
  }
  void populate() {
    const auto k = choice();
    EnableWindow(GetDlgItem(dialog, 343), !k.empty());
    if (k.empty()) {
      set(dialog, 342,
          tr(L"没有本地受信设备。", L"沒有本機受信裝置。",
             L"No trusted devices."));
      return;
    }
    auto rights = trust.allows(k, zeph::utcSeconds());
    std::wstring s;
    if (rights & zeph::Desktop)
      s += tr(L"整屏  ", L"整個桌面  ", L"Desktop  ");
    if (rights & zeph::Fusion)
      s += tr(L"融合  ", L"融合  ", L"Fusion  ");
    if (rights & zeph::Input)
      s += tr(L"键盘鼠标  ", L"鍵盤滑鼠  ", L"Input  ");
    if (rights & zeph::Launch)
      s += tr(L"启动应用", L"啟動程式", L"Launch");
    set(dialog, 342, s.empty() ? tr(L"已过期", L"已到期", L"Expired") : s);
  }
  void refresh() {
    trust = loadTrust(owner.state);
    keys.clear();
    SendDlgItemMessageW(dialog, 341, LB_RESETCONTENT, 0, 0);
    for (auto &[k, g] : trust.entries) {
      std::wstring label = L"Mac   " + std::wstring(k.begin(), k.begin() + 16);
      auto now = zeph::utcSeconds();
      label += L"     ·     ";
      if (g.valid(now)) {
        auto days =
            (g.since + zeph::LocalGrant::lifetime - now + 86399) / 86400;
        label += std::to_wstring(days) +
                 tr(L" 天内有效", L" 天內有效", L" days remaining");
      } else
        label += tr(L"已过期", L"已到期", L"Expired");
      if (SendDlgItemMessageW(dialog, 341, LB_ADDSTRING, 0,
                              reinterpret_cast<LPARAM>(label.c_str())) >= 0)
        keys.push_back(k);
    }
    if (!keys.empty())
      SendDlgItemMessageW(dialog, 341, LB_SETCURSEL, 0, 0);
    populate();
  }
  static INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM p) noexcept {
    try {
      auto self =
          reinterpret_cast<TrustedDialog *>(GetWindowLongPtrW(h, DWLP_USER));
      if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(h, DWLP_USER, p);
        self = reinterpret_cast<TrustedDialog *>(p);
        self->dialog = h;
        auto tr = self->tr;
        icon(h);
        set(h, 0,
            tr(L"Zephpane · 受信任的设备", L"Zephpane · 受信任的裝置",
               L"Zephpane · Trusted devices"));
        set(h, 340,
            tr(L"仅在本机等待连接、双方设备身份有效时免确认。撤销后，下次需要重"
               L"新配对。",
               L"僅於等待連線且兩端裝置身分有效時免確認。撤銷後下次需重新配對"
               L"。",
               L"Quick connect requires a waiting host and two verified device "
               L"keys. Revoking requires pairing again."));
        set(h, 343, tr(L"撤销信任", L"撤銷信任", L"Revoke"));
        set(h, IDCANCEL, tr(L"关闭", L"關閉", L"Close"));
        self->refresh();
        return TRUE;
      }
      if (!self)
        return FALSE;
      if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(h, IDCANCEL);
        return TRUE;
      }
      if (msg != WM_COMMAND)
        return FALSE;
      if (LOWORD(w) == 341 && HIWORD(w) == LBN_SELCHANGE) {
        self->populate();
        return TRUE;
      }
      if (LOWORD(w) != 343 || HWND(p) != GetDlgItem(h, 343))
        return FALSE;
      auto k = self->choice();
      if (k.empty())
        return TRUE;
      if (MessageBoxW(h,
                      self->tr(L"撤销所选 Mac 的信任？",
                               L"撤銷選取的 Mac 信任？",
                               L"Revoke trust for this Mac?"),
                      L"Zephpane",
                      MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES) {
        auto live = loadTrust(self->owner.state);
        live.revoke(k);
        if (!saveTrust(self->owner.state, live))
          throw std::runtime_error("revoke");
        self->refresh();
      }
      return TRUE;
    } catch (...) {
      EndDialog(h, -1);
      return TRUE;
    }
  }

public:
  explicit TrustedDialog(Workspace &w) : owner(w), tr(w.prefs.tr) {}
  INT_PTR show(HWND parent) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(108),
                           parent, proc, reinterpret_cast<LPARAM>(this));
  }
};


constexpr std::array<unsigned, 5> delays{1, 3, 5, 10, 30};
void homeText(HWND h, Workspace &model) {
  const auto tr = model.prefs.tr;
  const bool listening = checked(h, 312);
  set(h, 346, tr(L"本次共享目录…", L"本次共享目錄…", L"Share folder…"));
  set(h, 347, model.folder ? model.folder.path().native() : L"Exchange");
  set(h, 348, tr(L"重置", L"重設", L"Reset"));
  EnableWindow(GetDlgItem(h, 348), bool(model.folder));
  set(h, 345,
      model.prefs.tr(L"自建服务与协助…", L"自建服務與協助…",
                     L"Server & assistance…"));
  set(h, 309,
      tr(L"共享已登录的桌面", L"共享已登入的桌面",
         L"Share this Windows desktop"));
  set(h, 310, tr(L"局域网连接", L"區域網路連線", L"Local network"));
  set(h, 311, tr(L"连接到 Mac", L"連線至 Mac", L"Connect to Mac"));
  set(h, 312, tr(L"等待 Mac 连接", L"等候 Mac 連線", L"Listen for a Mac"));
  set(h, 314,
      listening ? tr(L"这是本机地址。点「等待连接」后在 Mac "
                     L"输入这个地址。连接前要核对两组代码。",
                     L"這是本機位址。點「等候連線」後在 Mac "
                     L"輸入此位址，並核對兩組代碼。",
                     L"This is your Windows address. Click Listen and enter it "
                     L"on the Mac. Verify both codes before sharing.")
                : tr(L"先在 Mac 点「等待连接」，再输入 Mac "
                     L"显示的局域网地址。默认端口 48730。",
                     L"先在 Mac 點「等候連線」，再輸入 Mac "
                     L"顯示的區域網路位址。預設連接埠 48730。",
                     L"Select Listen on the Mac, then enter its local address. "
                     L"The default port is 48730."));
  set(h, 315,
      tr(L"本机操作后暂停远程输入", L"本機操作後暫停遠端輸入",
         L"Pause remote input after local activity"));
  set(h, 317, tr(L"应用范围…", L"應用程式範圍…", L"App scope…"));
  set(h, 332, tr(L"受信任的设备…", L"受信任的裝置…", L"Trusted devices…"));
  set(h, 318, tr(L"保存设置", L"儲存設定", L"Save settings"));
  set(h, IDOK,
      listening ? tr(L"等待连接", L"等候連線", L"Listen")
                : tr(L"连接", L"連線", L"Connect"));
  set(h, 320, tr(L"退出", L"結束", L"Quit"));
  if (model.folder) {
    set(h, 319,
        tr(L"所选目录只用于本次连接。核对代码时，另选发送、接收或写回。",
           L"所選目錄只用於本次連線。核對代碼時，另選傳送、接收或寫回。",
           L"One connection only. Choose read, receive or writeback when "
           L"verifying the codes."));
    return;
  }
  set(h, 319,
      model.failed
          ? tr(L"连接已结束，请检查两端地址和版本。",
               L"連線已結束，請檢查兩端位址與版本。",
               L"Connection failed. Check addresses and versions.")
          : tr(L"默认不授权 Agent。应用范围和每次连接的权限同时生效。",
               L"預設不授權 Agent。應用程式範圍與每次連線的權限同時生效。",
               L"Agents are off by default. App scope and session grants both "
               L"apply."));
}
INT_PTR CALLBACK home(HWND h, UINT msg, WPARAM w, LPARAM param) noexcept {
  auto model = reinterpret_cast<Workspace *>(GetWindowLongPtrW(h, DWLP_USER));
  try {
    if (msg == WM_INITDIALOG) {
      SetWindowLongPtrW(h, DWLP_USER, param);
      model = reinterpret_cast<Workspace *>(param);
      icon(h);
      set(h, 308, L"Zephpane   ·   " + std::wstring(zeph::wideBuildId()));
      add(h, 301, L"简体中文");
      add(h, 301, L"繁體中文");
      add(h, 301, L"English");
      SendDlgItemMessageW(h, 301, CB_SETCURSEL, model->prefs.tr.value, 0);
      for (size_t i = 0; i < delays.size(); ++i) {
        add(h, 316, (std::to_wstring(delays[i]) + L" s").c_str());
        if (model->prefs.delay == delays[i] * 1000)
          SendDlgItemMessageW(h, 316, CB_SETCURSEL, i, 0);
      }
      CheckRadioButton(h, 311, 312, 311);
      SendDlgItemMessageW(h, 313, EM_SETLIMITTEXT, 64, 0);
      set(h, 313, model->prefs.mac);
      homeText(h, *model);
      SetFocus(GetDlgItem(h, 313));
      return FALSE;
    }
    if (!model)
      return FALSE;
    int id = LOWORD(w);
    // The workspace is the top-level window. Esc can be generated while
    // leaving a composing edit or by a remote keyboard. Only an explicit
    // Quit or WM_CLOSE should dismiss it.
    if (msg == WM_COMMAND && id == IDCANCEL) {
      std::cout << "workspace=escape\n";
      return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && id == 320)) {
      auto mac = checked(h, 312) ? model->prefs.mac : get(h, 313);
      if (!mac.empty())
        normalize(mac);
      bool dirty = mac != model->savedMac ||
                   model->prefs.delay != model->savedDelay ||
                   model->prefs.tr.value != model->savedLanguage;
      if (dirty &&
          MessageBoxW(h,
                      model->prefs.tr(L"放弃未保存的设置并退出？",
                                      L"捨棄未儲存的設定並結束？",
                                      L"Quit and discard unsaved settings?"),
                      L"Zephpane",
                      MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return TRUE;
      std::cout << "workspace=quit button="
                << (msg == WM_COMMAND && param != 0 &&
                    HWND(param) == GetDlgItem(h, 320))
                << " close=" << (msg == WM_CLOSE) << "\n";
      EndDialog(h, IDCANCEL);
      return TRUE;
    }
    if (msg != WM_COMMAND)
      return FALSE;
    if (id == 301 && HIWORD(w) == CBN_SELCHANGE) {
      model->prefs.tr.value =
          int(SendDlgItemMessageW(h, 301, CB_GETCURSEL, 0, 0));
      homeText(h, *model);
      return TRUE;
    }
    if (id == 316 && HIWORD(w) == CBN_SELCHANGE) {
      auto i = SendDlgItemMessageW(h, 316, CB_GETCURSEL, 0, 0);
      if (i >= 0 && size_t(i) < delays.size())
        model->prefs.delay = 1000 * delays[i];
      return TRUE;
    }
    if (id == 311 || id == 312) {
      if (id == 312 && !GetPropW(h, L"Listening")) {
        auto mac = get(h, 313);
        if (normalize(mac))
          model->prefs.mac = mac;
        set(h, 313, localAddress());
        SetPropW(h, L"Listening", reinterpret_cast<HANDLE>(1));
      } else if (id == 311 && RemovePropW(h, L"Listening"))
        set(h, 313, model->prefs.mac);
      homeText(h, *model);
      return TRUE;
    }
    const auto tr = model->prefs.tr;
    if (id == 346) {
      const auto choice = model->folder.choose(h, tr, model->state);
      if (choice == SessionFolder::Result::Selected)
        homeText(h, *model);
      if (choice == SessionFolder::Result::Invalid)
        set(h, 319,
            tr(L"未更改目录。请选择本地普通文件夹，避开系统目录、用户根目录、应"
               L"用配置和链接。",
               L"未更改目錄。請選取本機一般資料夾，避開系統、使用者根目錄、應用"
               L"設定和連結。",
               L"Folder unchanged. Select a local folder outside system and "
               L"settings folders. No links or profile roots."));
      return TRUE;
    }
    if (id == 348) {
      model->folder = {};
      homeText(h, *model);
      return TRUE;
    }
    if (id == 345) {
      if (connectAccount(h, *model)) {
        model->address = L"selfhost";
        EndDialog(h, IDOK);
      }
      return TRUE;
    }
    if (id == 332) {
      if (TrustedDialog(*model).show(h) < 0)
        set(h, 319,
            tr(L"无法读取或更新信任记录。", L"無法讀取或更新信任記錄。",
               L"Could not read or update trusts."));
      return TRUE;
    }
    if (id == 317) {
      auto result = ApplicationDialog(*model).show(h);
      if (result == IDOK)
        set(h, 319,
            tr(L"应用范围已保存。", L"應用程式範圍已儲存。",
               L"App scope saved."));
      if (result < 0)
        set(h, 319,
            tr(L"无法加载或保存应用范围。", L"無法載入或儲存應用程式範圍。",
               L"Cannot load or save app scope."));
      return TRUE;
    }
    if (id != IDOK && id != 318)
      return FALSE;
    auto address = get(h, 313);
    if ((id == IDOK || !address.empty()) && !normalize(address)) {
      set(h, 319,
          tr(L"请输入有效的局域网 IPv4 地址和端口。",
             L"請輸入有效的區域網路 IPv4 位址與連接埠。",
             L"Enter a valid local IPv4 address and port."));
      SetFocus(GetDlgItem(h, 313));
      return TRUE;
    }
    if (!checked(h, 312))
      model->prefs.mac = address;
    if (!model->prefs.store(model->state)) {
      set(h, 319,
          tr(L"无法保存本机设置。", L"無法儲存本機設定。",
             L"Could not save settings."));
      return TRUE;
    }
    model->saved();
    if (id == 318) {
      set(h, 313, address);
      std::cout << "workspace=saved\n";
      set(h, 319, tr(L"设置已保存。", L"設定已儲存。", L"Settings saved."));
      return TRUE;
    }
    model->address = checked(h, 312) ? address : L"dial@" + address;
    EndDialog(h, IDOK);
    return TRUE;
  } catch (const winrt::hresult_error &e) {
    std::cerr << "workspace=hresult code=" << e.code().value << "\n";
    set(h, 319, L"无法应用设置 / Settings unavailable");
    return TRUE;
  } catch (const std::exception &e) {
    std::cerr << "workspace=exception " << e.what() << "\n";
    set(h, 319, L"无法应用设置 / Settings unavailable");
    return TRUE;
  } catch (...) {
    std::cerr << "workspace=unknown-error\n";
    set(h, 319, L"无法应用设置 / Settings unavailable");
    return TRUE;
  }
}
// Send a fixed LAN hint on the interface the host explicitly selected.
// Public discovery carries only the endpoint. Trusted-only mode keeps the signed hint.
bool announce(const std::wstring &address, const zeph::DeviceKey *key = nullptr,
              bool standby = false) {
  const auto colon = address.find(L':');
  if (colon == address.npos)
    return false;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  if (InetPtonW(AF_INET, address.substr(0, colon).c_str(), &local.sin_addr) !=
      1)
    return false;
  auto a = ntohl(local.sin_addr.s_addr);
  if ((a >> 24) != 10 && (a >> 20) != 0xac1 && (a >> 16) != 0xc0a8)
    return false;
  auto port = std::stoul(address.substr(colon + 1));
  if (port < 1024 || port > 65535)
    return false;
  const char bytes[6] = {'Z',
                         'P',
                         'L',
                         '2',
                         static_cast<char>(port >> 8),
                         static_cast<char>(port & 255)};
  if (standby && !key)
    return false;
  auto sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET)
    return false;
  BOOL yes = TRUE;
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(48733);
  to.sin_addr.s_addr = INADDR_BROADCAST;
  int ttl = 1;
  bool ok =
      bind(sock, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) ==
          0 &&
      setsockopt(sock, SOL_SOCKET, SO_BROADCAST,
                 reinterpret_cast<const char *>(&yes), sizeof(yes)) == 0 &&
      setsockopt(sock, IPPROTO_IP, IP_TTL, reinterpret_cast<const char *>(&ttl),
                 sizeof(ttl)) == 0;
  auto send = [&](const char *data, int length) {
    return sendto(sock, data, length, 0, reinterpret_cast<const sockaddr *>(&to),
                  sizeof(to)) == length;
  };
  if (ok && !standby)
    ok = send(bytes, sizeof(bytes));
  if (ok && key) {
    const auto packet = zeph::lan::presence(*key, a, uint16_t(port),
                                            zeph::utcSeconds());
    ok = send(reinterpret_cast<const char *>(packet.data()), int(packet.size()));
  }
  closesocket(sock);
  return ok;
}
INT_PTR CALLBACK waitDialog(HWND h, UINT msg, WPARAM w, LPARAM param) noexcept {
  auto model = reinterpret_cast<Workspace *>(GetWindowLongPtrW(h, DWLP_USER));
  try {
    if (msg == WM_INITDIALOG) {
      SetWindowLongPtrW(h, DWLP_USER, param);
      model = reinterpret_cast<Workspace *>(param);
      icon(h);
      const auto tr = model->prefs.tr;
      set(h, 342,
          model->address.starts_with(L"dial@")
              ? tr(L"正在连接 Mac", L"正在連線至 Mac", L"Connecting to Mac")
              : tr(L"等待 Mac 连接", L"等候 Mac 連線", L"Listening for a Mac"));
      set(h, 343,
          model->address.substr(model->address.starts_with(L"dial@") ? 5 : 0));
      set(h, IDCANCEL, tr(L"停止等待", L"停止等候", L"Stop"));
      set(h, 344,
          tr(L"等待时允许局域网发现", L"等候時允許區域網路探索",
             L"Discoverable on LAN while waiting"));
      ShowWindow(GetDlgItem(h, 344),
                 model->address.starts_with(L"dial@") ? SW_HIDE : SW_SHOW);
      return TRUE;
    }
    if (model && !model->address.starts_with(L"dial@") &&
        ((msg == WM_COMMAND && LOWORD(w) == 344) ||
         (msg == WM_TIMER && w == 344))) {
      if (!checked(h, 344))
        KillTimer(h, 344);
      else if (!announce(model->address) ||
               (msg == WM_COMMAND && !SetTimer(h, 344, 1300, nullptr))) {
        KillTimer(h, 344);
        mark(h, 344, false);
        set(h, 344,
            model->prefs.tr(L"发现不可用，请手动输入",
                            L"探索無法使用，請手動輸入",
                            L"Discovery failed. Enter the IP manually."));
      }
      return TRUE;
    }
    if (model &&
        (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL))) {
      model->cancel = true;
      return TRUE;
    }
  } catch (...) {
    if (model)
      model->cancel = true;
  }
  return FALSE;
}
} // namespace
Workspace::Workspace(const fs::path &directory) : state(directory) {
  isolated = !directory.empty();
  if (state.empty()) {
    PWSTR raw{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)))
      throw std::runtime_error("Windows profile unavailable");
    state = fs::path(raw) / L"Zephpane" / L"Host";
    CoTaskMemFree(raw);
  }
  state = fs::absolute(state).lexically_normal();
  fs::create_directories(state);
  if (GetFileAttributesW(state.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
    throw std::runtime_error("host state must be local");
  prefs = HostOptions::load(state);
  saved();
}
Workspace::~Workspace() { paired(); }
bool Workspace::reloadIfChanged() {
  auto current = HostOptions::load(state);
  if (current == prefs)
    return false;
  prefs = std::move(current);
  saved();
  return true;
}
std::wstring Workspace::localEndpoint() { return localAddress(); }
bool Workspace::publicNetwork(const std::wstring &endpoint) {
  // Inspect only the adapter that supplied the displayed LAN address. A public
  // VPN or virtual network should not warn users on a private home Wi-Fi.
  GUID selected{};
  if (endpoint.empty() || localAddress(&selected) != endpoint ||
      IsEqualGUID(selected, GUID_NULL) || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    return false;
  struct Apartment {
    ~Apartment() { CoUninitialize(); }
  } apartment;
  winrt::com_ptr<INetworkListManager> manager;
  winrt::com_ptr<IEnumNetworkConnections> entries;
  if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(manager.put()))) ||
      FAILED(manager->GetNetworkConnections(entries.put())))
    return false;
  winrt::com_ptr<INetworkConnection> item;
  ULONG fetched{};
  while (entries->Next(1, item.put(), &fetched) == S_OK && fetched == 1) {
    GUID id{};
    winrt::com_ptr<INetwork> network;
    NLM_NETWORK_CATEGORY type{};
    VARIANT_BOOL active{};
    if (SUCCEEDED(item->GetAdapterId(&id)) && IsEqualGUID(id, selected) &&
        SUCCEEDED(item->get_IsConnected(&active)) && active == VARIANT_TRUE &&
        SUCCEEDED(item->GetNetwork(network.put())) &&
        SUCCEEDED(network->GetCategory(&type)))
      return type == NLM_NETWORK_CATEGORY_PUBLIC;
    item = nullptr;
  }
  return false;
}
bool Workspace::validateEndpoint(std::wstring &address) {
  return normalize(address);
}
bool Workspace::discover() const {
  if (!unified || stage != Stage::Waiting || cancel || account ||
      address.starts_with(L"dial@"))
    return false;
  const auto key = loadHostKey(state);
  return announce(address, key.get(),
                  trustedOnly && !prefs.nearby && !acceptingPair(GetTickCount64()));
}
bool Workspace::show() {
  paired();
  cancel = false;
  account.reset();
  address.clear();
  folder = {};
  // FileOpenDialog and the workspace window must share an STA. No host,
  // capture or approval loop is running while the workspace is modal.
  auto response =
      std::async(std::launch::async, [this] {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        struct Apartment {
          ~Apartment() { winrt::uninit_apartment(); }
        } sta;
        return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(105),
                               nullptr, home, reinterpret_cast<LPARAM>(this));
      }).get();
  std::cout << "workspace=closed result=" << response << "\n";
  if (response != IDOK && response != IDCANCEL)
    throw std::runtime_error("host window unavailable");
  return response == IDOK && !address.empty();
}
void Workspace::waitForPair() {
  if (unified) {
    stage = Stage::Waiting;
    return;
  }
  waiting =
      CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(107),
                         nullptr, waitDialog, reinterpret_cast<LPARAM>(this));
  if (!waiting)
    throw std::runtime_error("no waiting window");
  ShowWindow(waiting, SW_SHOW);
}
void Workspace::paired() {
  if (waiting)
    DestroyWindow(waiting);
  waiting = nullptr;
}
bool Workspace::dispatch(MSG &msg) {
  return waiting && IsDialogMessageW(waiting, &msg);
}

void setApprovalLanguage(HWND h, const Language &tr) {
  icon(h);
  if (!tr.value)
    return;
  set(h, 0, tr(L"", L"Zephpane — 連線要求", L"Zephpane — Connection request"));
  set(h, 121,
      tr(L"", L"核對 Mac 上的兩組代碼。兩組相同才能允許。",
         L"Both codes must match your Mac."));
  set(h, 122, tr(L"", L"本次共享", L"This session"));
  set(h, 123,
      tr(L"", L"額外權限 · 檔案僅限 Exchange",
         L"Additional grants · Files in Exchange only"));
  set(h, 211, tr(L"", L"剪貼簿檔案", L"Clipboard files"));
  set(h, 129, tr(L"", L"允許寫回", L"Allow writeback"));
  set(h, 132, tr(L"", L"開啟收到的文件", L"Open received files"));
  set(h, 133, tr(L"", L"本次檔案目錄", L"Session folder"));
  set(h, 125,
      tr(L"", L"本機操作優先。於主螢幕右上角暫停或結束。",
         L"Local input first. Pause or stop at top right."));
  set(h, 126,
      tr(L"", L"信任此 Mac 30 天，僅記住前四項選擇",
         L"Trust 30 days (first four only)"));
  set(h, 135, tr(L"", L"允許移除檔案（可回復）", L"Remove files (undoable)"));
  set(h, 200, tr(L"", L"整個桌面", L"Desktop"));
  set(h, 201, tr(L"", L"應用程式融合", L"Fusion"));
  set(h, 202, tr(L"", L"鍵盤和滑鼠", L"Keyboard & mouse"));
  set(h, 203, tr(L"", L"啟動程式", L"Launch apps"));
  set(h, 204, tr(L"", L"Agent 查詢", L"Agent query"));
  set(h, 205, tr(L"", L"視窗截圖", L"Capture"));
  set(h, 206, tr(L"", L"Agent 操作", L"Agent actions"));
  set(h, 207, tr(L"", L"背景 Agent", L"Background agent"));
  set(h, 209, tr(L"", L"剪貼簿文字", L"Text clipboard"));
  set(h, 210, tr(L"", L"圖片", L"Images"));
  set(h, 212, tr(L"", L"傳送檔案", L"Send files"));
  set(h, 213, tr(L"", L"接收檔案", L"Receive files"));
  set(h, 131,
      tr(L"", L"本機連接埠（逗號分隔）", L"Local ports (e.g. 3000,4000)"));
  set(h, 214, tr(L"", L"指定連接埠轉送", L"TCP forwarding"));
  set(h, 215, tr(L"", L"聲音（含系統）", L"Audio incl. system"));
  set(h, 216, tr(L"", L"高畫質融合（移動視窗）", L"HD (move windows)"));
  set(h, IDYES, tr(L"", L"允許(&Y)", L"Allow (&Y)"));
  set(h, IDNO, tr(L"", L"拒絕(&N)", L"Deny (&N)"));
}
