#include "service.h"
#include "trust-store.h"
#include "workspace.h"
#include <array>
#include <bcrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

namespace {
using namespace winrt;
using namespace Windows::Data::Json;
using J = JsonObject;
void put(J const &value, const wchar_t *field, std::wstring_view s) {
  value.Insert(field, JsonValue::CreateStringValue(s));
}
std::wstring readField(HWND h, int id) {
  std::wstring result(512, 0);
  auto n =
      GetDlgItemTextW(h, id, result.data(), static_cast<int>(result.size()));
  result.resize(n);
  return result;
}
std::wstring profile(std::wstring pin, std::wstring login) {
  for (auto &c : login)
    if (c >= L'A' && c <= L'Z')
      c += 32;
  auto input = to_string(pin + L":" + login);
  BCRYPT_ALG_HANDLE alg{};
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) !=
      0)
    throw std::runtime_error("hash");
  zeph::Bytes32 digest{};
  auto rc = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(input.data()),
                       static_cast<ULONG>(input.size()), digest.data(),
                       static_cast<ULONG>(digest.size()));
  BCryptCloseAlgorithmProvider(alg, 0);
  if (rc != 0)
    throw std::runtime_error("hash");
  auto hex = zeph::hex(digest.data(), digest.size());
  return {hex.begin(), hex.end()};
}
std::wstring hostComputerName() {
  DWORD size = 0;
  GetComputerNameExW(ComputerNamePhysicalDnsHostname, nullptr, &size);
  if (size > 1 && size <= 128) {
    std::wstring name(size, L'\0');
    if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, name.data(), &size) && size > 0) {
      name.resize(size);
      return name;
    }
  }
  wchar_t fallback[MAX_COMPUTERNAME_LENGTH + 1]{};
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  if (GetComputerNameW(fallback, &len) && len > 0)
    return {fallback, len};
  return L"Windows";
}
template <typename Text> struct Wipe {
  Text &text;
  ~Wipe() {
    SecureZeroMemory(text.data(),
                     text.size() * sizeof(typename Text::value_type));
  }
};
} // namespace

// Both workspaces use the same encrypted device key for this account. The
// service ticket is only a ceiling. LocalApproval still decides the grant.
std::shared_ptr<zeph::ServiceClient>
signInHost(const Workspace &ws, std::wstring_view origin,
           const std::wstring &pin, const std::wstring &login,
           std::wstring &password, std::wstring_view mode,
           std::wstring_view node, std::wstring_view receipt,
           std::wstring_view resumeDevice) {
  Wipe<std::wstring> clearPassword{password};
  J cfg;
  put(cfg, L"origin", origin);
  put(cfg, L"pin", pin);
  put(cfg, L"login", login);
  if (resumeDevice.empty()) {
    put(cfg, L"password", password);
    put(cfg, L"device_name", hostComputerName());
    if (!receipt.empty())
      put(cfg, L"remember", receipt);
  } else {
    put(cfg, L"resume", receipt);
    put(cfg, L"device", resumeDevice);
  }
  put(cfg, L"mode", mode);
  put(cfg, L"node", node);
  cfg.Insert(L"rights", JsonValue::CreateNumberValue(zeph::knownRights));
  auto identity = loadHostKey(ws.state, profile(pin, login), resumeDevice.empty());
  auto args = to_string(cfg.Stringify());
  Wipe<std::string> clearArgs{args};
  return std::make_shared<zeph::ServiceClient>(true, std::move(identity), args,
                                               false, ws.unified);
}

namespace {
struct AccountDialog {
  Workspace &ws;
  Language tr;
  std::shared_ptr<zeph::ServiceClient> client;
  HWND h{};
  std::wstring pending, key, requested;
  bool code = false, confirming = false;
  explicit AccountDialog(Workspace &w) : ws(w), tr(w.prefs.tr) {}
  void label(int id, const std::wstring &s) const {
    if (!id)
      SetWindowTextW(h, s.c_str());
    else
      SetDlgItemTextW(h, id, s.c_str());
  }
  void enable(int id, bool enabled) const {
    EnableWindow(GetDlgItem(h, id), enabled);
  }
  void fields(bool visible) {
    for (int i = 350; i <= 355; ++i)
      enable(i, visible);
    enable(IDOK, visible);
    enable(355,
           visible && SendDlgItemMessageW(h, 354, CB_GETCURSEL, 0, 0) != 0);
    for (int i = 357; i <= 360; ++i)
      enable(i, false);
  }
  void init() {
    label(0, tr(L"Zephpane · 自建服务", L"Zephpane · 自建服務",
                L"Zephpane · Self-hosted server"));
    label(361, tr(L"服务地址", L"服務位址", L"Server URL"));
    label(362, tr(L"签名公钥", L"簽章公鑰", L"Signing key"));
    label(363, tr(L"账号", L"帳號", L"Account"));
    label(364, tr(L"密码", L"密碼", L"Password"));
    label(365, tr(L"媒体路径", L"媒體路徑", L"Route"));
    label(366, tr(L"节点 ID", L"節點 ID", L"Node ID"));
    label(367,
          tr(L"向管理员核对 HTTPS "
             L"地址与实例公钥。设备身份按服务和账号单独加密保存。密码不保存。",
             L"請向管理員核對 HTTPS "
             L"位址與公鑰。裝置身分依服務及帳號分開加密儲存。密碼不儲存。",
             L"Check the HTTPS address and public key with your admin. Windows "
             L"encrypts a separate device key per account. Passwords are not "
             L"saved."));
    label(357, tr(L"批准设备…", L"核准裝置…", L"Verify device"));
    label(358, tr(L"生成协助码", L"建立協助碼", L"Get help code"));
    label(359, tr(L"接受连接", L"接受連線", L"Accept"));
    label(360, tr(L"拒绝", L"拒絕", L"Deny"));
    label(IDOK, tr(L"登录", L"登入", L"Sign in"));
    label(IDCANCEL, tr(L"取消", L"取消", L"Cancel"));
    for (auto text : {tr(L"仅直连", L"僅直連", L"Direct only"),
                      tr(L"自动", L"自動", L"Automatic"),
                      tr(L"强制中继", L"強制中繼", L"Relay only")})
      SendDlgItemMessageW(h, 354, CB_ADDSTRING, 0,
                          reinterpret_cast<LPARAM>(text));
    SendDlgItemMessageW(h, 354, CB_SETCURSEL, 0, 0);
    for (int id : {350, 351, 352, 353, 355})
      SendDlgItemMessageW(h, id, EM_SETLIMITTEXT, 256, 0);
    fields(true);
  }
  void login() {
    if (client)
      return;
    auto pin = readField(h, 351), login = readField(h, 352),
         password = readField(h, 353);
    auto index = SendDlgItemMessageW(h, 354, CB_GETCURSEL, 0, 0);
    auto node = index ? readField(h, 355) : L"";
    if (pin.size() != 43 || password.empty() || login.empty() ||
        readField(h, 350).empty() || (index == 2 && node.empty())) {
      label(368,
            tr(L"请检查地址、公钥、账号、密码和节点。",
               L"請檢查位址、公鑰、帳號、密碼和節點。",
               L"Check the server, signing key, account, password and node."));
      SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
      return;
    }
    label(353, L"");
    client = signInHost(ws, readField(h, 350), pin, login, password,
                        index == 2 ? L"relay"
                        : index    ? L"auto"
                                   : L"direct",
                        node);
    fields(false);
    label(356, L"");
    label(368, tr(L"正在验证服务…", L"正在驗證服務…", L"Verifying server…"));
  }
  void update(J const &value) {
    auto state = value.GetNamedString(L"state");
    if (state == L"action-error") {
      label(368, tr(L"请求未通过，检查设备状态与授权。",
                    L"請求被拒，請檢查裝置狀態與授權。",
                    L"Request denied. Check device and permissions."));
      return;
    }
    pending.clear();
    key.clear();
    requested.clear();
    code = false;
    std::wstring text =
        L"ID   " + std::wstring(value.GetNamedString(L"device", L"")) + L"\r\n";
    text +=
        L"Key   " + std::wstring(value.GetNamedString(L"key", L"")) + L"\r\n";
    if (state == L"pending") {
      label(367, tr(L"请在另一台受信任的设备核对本机公钥并批准。",
                    L"請在另一部受信任的裝置核對本機公鑰並核准。",
                    L"Verify this device key on another trusted device and "
                    L"approve it."));
    } else {
      label(367,
            tr(L"Windows "
               L"已在线。接受请求后仍需双方核对代码和本机授权。仅向可信任的协助"
               L"者提供协助码。",
               L"Windows "
               L"已上線。接受後仍須雙方核對代碼與本機授權。僅向可信任的協助者提"
               L"供協助碼。",
               L"Online. You must still compare both codes and allow access "
               L"locally. Give a help code only to your chosen helper."));
      for (const auto &row : value.GetNamedArray(L"devices")) {
        auto dev = row.GetObject();
        if (dev.GetNamedString(L"state") == L"pending") {
          pending = dev.GetNamedString(L"device");
          key = dev.GetNamedString(L"public_key");
          text += std::wstring(tr(L"待批准  ", L"等候核准  ", L"Pending  ")) +
                  key + L"\r\n";
          break;
        }
      }
      auto incoming =
          value.GetNamedValue(L"incoming").ValueType() == JsonValueType::Object
              ? value.GetNamedObject(L"incoming")
              : J{nullptr};
      if (incoming) {
        requested = incoming.GetNamedString(L"id");
        text +=
            std::wstring(incoming.GetNamedBoolean(L"temporary")
                             ? tr(L"单次协助  ", L"單次協助  ", L"One-time  ")
                             : L"Mac  ") +
            std::wstring(incoming.GetNamedString(L"public_key"));
      }
      auto invite =
          value.GetNamedValue(L"assist").ValueType() == JsonValueType::Object
              ? value.GetNamedObject(L"assist")
              : J{nullptr};
      if (invite && requested.empty()) {
        code = true;
        text += std::wstring(tr(L"协助码（5 分钟）  ", L"協助碼（5 分鐘）  ",
                                L"Help code (5 min)  ")) +
                std::wstring(invite.GetNamedString(L"code"));
      }
    }
    label(356, text);
    label(358, code ? tr(L"取消协助码", L"取消協助碼", L"Cancel code")
                    : tr(L"生成协助码", L"建立協助碼", L"Get help code"));
    enable(357, !pending.empty() && requested.empty());
    enable(358, state == L"online");
    enable(359, !requested.empty());
    enable(360, !requested.empty());
    label(368, requested.empty()
                   ? L""
                   : tr(L"已收到连接申请，先核对请求设备。",
                        L"已收到連線申請，請核對請求裝置。",
                        L"Connection request. Check the requesting device."));
  }
  void tick() {
    if (!client || confirming)
      return;
    auto event = client->poll();
    if (!event.empty())
      update(J::Parse(to_hstring(event)));
    if (!client->error().empty()) {
      auto reason = client->error();
      client.reset();
      fields(true);
      label(356, L"");
      label(368,
            std::wstring(tr(
                L"未能建立会话，请检查服务与权限。",
                L"未能建立工作階段，請檢查服務與權限。",
                L"Could not start session. Check server and permissions. ")) +
                L" (" + std::wstring(reason.begin(), reason.end()) + L")");
    } else if (client->ready()) {
      ws.account = std::move(client);
      EndDialog(h, IDOK);
    }
  }
  void click(int id) {
    if (id == IDCANCEL) {
      EndDialog(h, IDCANCEL);
      return;
    }
    if (id == IDOK) {
      login();
      return;
    }
    if (id == 354 && !client) {
      enable(355, SendDlgItemMessageW(h, 354, CB_GETCURSEL, 0, 0) != 0);
      return;
    }
    if (!client)
      return;
    J cmd;
    if (id == 357 && !pending.empty()) {
      confirming = true;
      auto ask = key + L"\r\n\r\n" +
                 tr(L"只在完整公钥与另一台设备一致时批准，允许此设备加入账号。",
                    L"僅在完整公鑰與另一部裝置一致時核准。",
                    L"Approve this device for your account only if the entire "
                    L"key matches.");
      auto yes =
          MessageBoxW(h, ask.c_str(), L"Zephpane",
                      MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES;
      confirming = false;
      if (!yes)
        return;
      put(cmd, L"op", L"approve");
      put(cmd, L"device", pending);
      put(cmd, L"key", key);
    } else if (id == 358) {
      put(cmd, L"op", code ? L"cancel_assist" : L"assist");
    } else if ((id == 359 || id == 360) && !requested.empty()) {
      put(cmd, L"op", id == 359 ? L"accept" : L"reject");
      put(cmd, L"session", requested);
    } else
      return;
    if (!client->command(to_string(cmd.Stringify())))
      throw std::runtime_error("cannot send command");
    enable(id, false);
  }
  static INT_PTR CALLBACK dispatch(HWND h, UINT msg, WPARAM w,
                                   LPARAM l) noexcept {
    try {
      if (msg == WM_INITDIALOG) {
        auto self = reinterpret_cast<AccountDialog *>(l);
        SetWindowLongPtrW(h, DWLP_USER, l);
        self->h = h;
        self->init();
        if (!SetTimer(h, 11, 45, nullptr))
          EndDialog(h, IDCANCEL);
        return TRUE;
      }
      auto self =
          reinterpret_cast<AccountDialog *>(GetWindowLongPtrW(h, DWLP_USER));
      if (!self)
        return FALSE;
      if (msg == WM_TIMER && w == 11) {
        self->tick();
        return TRUE;
      }
      if (msg == WM_CLOSE) {
        EndDialog(h, IDCANCEL);
        return TRUE;
      }
      if (msg == WM_COMMAND &&
          (HIWORD(w) == BN_CLICKED ||
           (LOWORD(w) == 354 && HIWORD(w) == CBN_SELCHANGE))) {
        self->click(LOWORD(w));
        return TRUE;
      }
    } catch (...) {
      EndDialog(h, -1);
      return TRUE;
    }
    return FALSE;
  }
};
} // namespace
bool connectAccount(HWND owner, Workspace &ws) {
  AccountDialog dlg(ws);
  return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(109),
                         owner, AccountDialog::dispatch,
                         reinterpret_cast<LPARAM>(&dlg)) == IDOK &&
         bool(ws.account);
}
