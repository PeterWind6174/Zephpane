#pragma once
#include "agent-invitation.h"
#include "catalog.h"
#include "consent.h"
#include "layout-recovery.h"
#include "session-folder.h"
#include "uia/frame.h"
#include <algorithm>
#include <atomic>
#include <vector>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
namespace zeph {
class ServiceClient;
}
#include <string>
#include <string_view>

struct Language {
  int value{};
  bool operator==(const Language &) const = default;
  const wchar_t *operator()(const wchar_t *zh, const wchar_t *tw,
                            const wchar_t *en) const {
    return value == 2 ? en : value == 1 ? tw : zh;
  }
};

struct ApplicationImage {
  std::wstring path;
  zeph::uia::Content content;
};
std::optional<ApplicationImage>
applicationImage(const Source &s, const App &app,
                 const std::set<std::wstring> &deny = {});

// Only locally introduced state. No viewer-provided path or policy file.
std::string readPrivate(const std::filesystem::path &file);
bool writePrivate(const std::filesystem::path &file, std::string_view data);
bool writeMachinePrivate(const std::filesystem::path &file,
                         std::string_view data);
std::filesystem::path machineStateDirectory(bool testInstance = false);
void setMachineStateMirror(
    std::function<void(std::wstring_view, std::string_view)> fn);
void mirrorMachineState(std::wstring_view fileName, std::string_view data);

struct HostOptions {
  Language tr;
  unsigned delay = 3000;
  std::wstring theme = L"system", accent = L"#1465e5";
  bool systemAccent{}, contrast{}, reducedMotion{}, opaque{};
  static bool validAccent(std::wstring_view value) {
    return value == L"#1465e5" || value == L"#007d7b" || value == L"#4e50ba" ||
           value == L"#b44532" || value == L"#af5a23";
  }
  bool compact{}, dense{}, confirmEach{}, nearby{}, deviceGrid{};
  bool muteRemote{true}, allowPrivacy{true};
  bool standby{}, closeToTray{true}, hideOnShare{true}, recoverCrash{};
  std::wstring mac;
  std::set<std::wstring> hide, noLaunch, agentAllow, agentDeny, agentCapture;
  bool operator==(const HostOptions &) const = default;
  static HostOptions load(const std::filesystem::path &state);
  bool store(const std::filesystem::path &state) const;
  bool allowsView(const App &app) const { return !app.listedIn(hide); }
  // Resolve through the same identity as the app list, including old
  // executable-based exclusions. Desktop and Agent grants are independent.
  bool allowsFusionWindow(const Source &source,
                          const std::map<std::wstring, App> &catalog,
                          const std::set<std::wstring> &rules) const {
    auto row = catalog.find(source.app);
    return source.window && !source.app.empty() && row != catalog.end() &&
           row->second.id == source.app && allowsView(row->second) &&
           !blocked(row->second, rules);
  }
  bool allowsLaunch(const App &app) const {
    return allowsView(app) && !app.listedIn(noLaunch) && !app.launch.empty();
  }
};

// No keyboard or mouse access does not imply a screen-only grant. Files,
// clipboard, sound, port forwarding and inspection can be granted separately.
// This value is for the local indicator, never for authorizing an action.
enum class ShareAccess { Idle, Control, View, Custom };
constexpr ShareAccess shareAccess(uint32_t rights) {
  if (!(rights & zeph::viewingRights))
    return ShareAccess::Idle;
  if (rights & zeph::Input)
    return ShareAccess::Control;
  return rights & ~zeph::viewingRights ? ShareAccess::Custom : ShareAccess::View;
}

struct Workspace {
  // The desktop and the worker exchange only the explicitly scoped consent
  // request and activity signals. All network and capture state stays local
  // to the worker.
  enum class Stage {
    Idle,
    Connecting,
    Waiting,
    Verify,
    Sharing,
    Local,
    Link,
    Paused,
    DesktopAway
  };
  std::atomic<Stage> stage{Stage::Idle};
  std::atomic<int> pauseRequest{-1};
  std::atomic<bool> cancel{};
  ConsentChannel consent;
  LayoutRecovery layoutRecovery;
  std::atomic<ShareAccess> access{ShareAccess::Idle};
  std::atomic<bool> savedPair{};
  // Local UI history covers successful launches through this running
  // workspace only. Store app labels, never document titles or user files.
  struct RecentApp {
    std::wstring key, label;
  };
  std::mutex libraryMutex;
  std::atomic<bool> libraryDirty{};
  std::vector<RecentApp> openedApps;
  void openedApp(const std::wstring &key, const std::wstring &label) {
    if (key.empty())
      return;
    std::scoped_lock lock(libraryMutex);
    std::erase_if(openedApps, [&](const auto &row) { return row.key == key; });
    openedApps.insert(openedApps.begin(), RecentApp{key, label});
    if (openedApps.size() > 16)
      openedApps.pop_back();
    libraryDirty = true;
  }
  // The UI can revoke a grant while the session worker is running. A
  // single read/modify/write must never copy a revoked sibling back.
  std::mutex versionMutex;
  std::string releaseOffer; // Build id only. Never a URL, path or installer argument.
  std::string releaseTicket; // Optional hash of the signed manifest, not a bearer token.
  uint64_t releaseOp{};
  std::string releaseStep;
  int releasePercent{};
  int releaseSpeed{}, releaseSecondsLeft{};
  bool releaseResuming{};
  std::string peerBuild;
  int peerProtocol{-1};
  int peerProtocolMin{}, peerProtocolMax{};
  bool protocolRejected{}; // Worker result, consumed once after task.get().
  std::mutex trustMutex;
  std::string grantPeer; // guarded by trustMutex
  // One locally confirmed conversion of an existing account grant. Nothing
  // is written until the media worker authenticates this exact peer.
  struct HdUpgrade {
    std::string binding;
    zeph::LocalGrant prior;
    bool matches(const zeph::LocalTrust &trust, const std::string &id,
                 uint32_t requested, int64_t now) const {
      return binding == id && requested && requested == prior.hdUpgradeScope(now) &&
             trust.allows(id, now) && trust.entries.at(id) == prior;
    }
  };
  std::optional<HdUpgrade> hdUpgrade; // guarded by trustMutex
  zeph::AgentInvitation agentInvite; // guarded by trustMutex, never persisted
  std::atomic<bool> grantRevoked{}, grantChanged{}, agentSharing{};
  // A local user may admit one new device without dropping the trusted
  // listener. This only opens the *prompt*, never any session capability.
  std::atomic<uint64_t> pairingUntil{};
  // Network worker only. One code attempt per handshake, no more than five
  // new prompts per minute across disconnects. Saved devices need no code.
  std::array<uint64_t, 5> nearbyRetry{};
  bool admitNearby(uint64_t now) {
    auto oldest = std::min_element(nearbyRetry.begin(), nearbyRetry.end());
    if (now < *oldest)
      return false;
    *oldest = now + 60000;
    return true;
  }
  bool acceptingPair(uint64_t now) const { return pairingUntil.load() > now; }
  bool takePairing(uint64_t now) { return pairingUntil.exchange(0) > now; }
  bool trustedOnly{}, isolated{}, recovered{};
  std::wstring managedLease;
  DWORD previousExit{};
  // Only the media worker reports an interrupted share. The local workspace
  // consumes this after join, never as a reason to accept another session.
  std::atomic<bool> desktopInterrupted{};
  bool unified{};
  std::filesystem::path state;
  HostOptions prefs;
  std::atomic<bool> localApproval{};
  std::atomic<bool> muteRemote{true};
  std::atomic<bool> allowPrivacy{true};
  std::wstring savedMac;
  unsigned savedDelay{};
  int savedLanguage{};
  void saved() {
    savedMac = prefs.mac;
    savedDelay = prefs.delay;
    localApproval = prefs.confirmEach;
    muteRemote = prefs.muteRemote;
    allowPrivacy = prefs.allowPrivacy;
    savedLanguage = prefs.tr.value;
  }
  bool reloadIfChanged();
  std::wstring address;
  SessionFolder folder;
  bool failed = false;
  HWND waiting{};
  std::shared_ptr<zeph::ServiceClient> account;
  // Written by the session worker, consumed after joining the future.
  bool returnAccount{};
  explicit Workspace(const std::filesystem::path &directory);
  ~Workspace();
  bool show();
  void waitForPair();
  void paired();
  bool dispatch(MSG &msg);
  static std::wstring localEndpoint();
  static bool publicNetwork(const std::wstring &endpoint);
  static bool validateEndpoint(std::wstring &address);
  bool discover() const;
};
void setApprovalLanguage(HWND h, const Language &tr);
bool connectAccount(HWND owner, Workspace &workspace);
std::shared_ptr<zeph::ServiceClient>
signInHost(const Workspace &workspace, std::wstring_view origin,
           const std::wstring &pin, const std::wstring &login,
           std::wstring &password, std::wstring_view mode,
           std::wstring_view node, std::wstring_view receipt = {},
           std::wstring_view resumeDevice = {});
