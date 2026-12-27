#include "automation.h"
#include "build-id.h"
#include "compatibility.h"
#include "health.h"
#include "capture.h"
#include "catalog-budget.h"
#include "catalog.h"
#include "cursor.h"
#include "desktop-return.h"
#include "desktop-session.h"
#include "detail.h"
#include "documents.h"
#include "document-watch.h"
#include "temporary-documents.h"
#include "file-drop.h"
#include "file-location.h"
#include "exchange.h"
#include "foreground-change.h"
#include "frame-pacing.h"
#include "host-trace.h"
#include "input-follow.h"
#include "input-pulse.h"
#include "key-input.h"
#include "layout.h"
#include "media-scheduling.h"
#include "mouse-input.h"
#include "pair-code.h"
#include "peer.h"
#include "pointer-press.h"
#include "pointer-trace.h"
#include "privacy-screen.h"
#include "route-card.h"
#include "selection-input.h"
#include "service.h"
#include "session.h"
#include "sharing.h"
#include "system-bridge.h"
#include "trust-store.h"
#include "uia/uia.h"
#include "video-policy.h"
#include "video-trace.h"
#include "win-clipboard.h"
#include "win-sound.h"
#include "speaker-lease.h"
#include "window-change.h"
#include "window-corners.h"
#include "workspace.h"
#ifdef ZP_WINDOWS_QUICK
#include "quick-entry.h"
#include "managed-session.h"
#include <QDir>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <io.h>
#include "session-recovery.h"
#include "start-menu.h"
#include "tray-mirror.h"
#endif
#include <appmodel.h>
#include <chrono>
#include <cmath>
#include <conio.h>
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <objbase.h>
#include <optional>
#include <psapi.h>
#include <shlobj.h>
#include <sstream>
#include <thread>
#include <utility>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
using namespace winrt;
using namespace Windows::Data::Json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using J = JsonObject;
// Only the signed-in host chooses local volumes. Never follow mapped drives,
// SUBST aliases or network shares, and never accept a path from the viewer.
static zeph::FileRoots personalFileRoots() {
  zeph::FileRoots places;
  PWSTR home = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &home)))
    places.emplace("@home", to_string(home));
  CoTaskMemFree(home);
  const DWORD disks = GetLogicalDrives();
  for (int i = 0; i < 26; ++i) {
    if (!(disks & (1u << i)))
      continue;
    wchar_t drive[] = L"A:";
    drive[0] += wchar_t(i);
    wchar_t volume[1024]{};
    if (!QueryDosDeviceW(drive, volume, DWORD(std::size(volume))) ||
        !std::wstring_view(volume).starts_with(L"\\Device\\HarddiskVolume"))
      continue;
    auto root = std::wstring(drive) + L"\\";
    if (GetDriveTypeW(root.c_str()) == DRIVE_FIXED)
      places.emplace(std::string("@disk-") + char('A' + i), to_string(root));
  }
  return places;
}
// A delayed heartbeat can mean the host was busy. Report only the longest
// slow step between adjacent probes, never a title, handle or device name.
// Detailed tracing remains local and opt-in.
class LoopTrace {
  bool enabled{};
  bool measuring{};
  uint64_t longest{};
  const char *step{};
  Clock::time_point last{};

public:
  LoopTrace() {
    wchar_t value[2]{};
    enabled = GetEnvironmentVariableW(L"ZP_TRACE_TIMING", value, 2) == 1 &&
              value[0] == L'1';
    if (enabled)
      last = Clock::now();
  }
  void catalogStart(bool fusion, bool required, bool ready) const {
    if (enabled) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
          Clock::now() - last);
      zeph::hostTrace(std::cerr, "catalog_start=", fusion ? "fusion" : "desktop",
                      " required=", required, " ready=", ready,
                      " elapsed_us=", elapsed.count());
    }
  }
  void catalog(unsigned rows, unsigned icons, uint64_t queued) const {
    if (enabled && rows)
      zeph::hostTrace(std::cerr, "catalog_rows=", rows, " icons=", icons,
                      " buffered=", queued, " tick_ms=", GetTickCount64());
  }
  void sender(const zeph::StreamStats &stats, bool avc, bool preview,
              unsigned target, uint64_t captures, uint64_t pushed,
              uint64_t repeated, zeph::SendWindow::Summary windows,
              uint64_t reportAt) const {
    if (!enabled || !stats.packets)
      return;
    // Local counters only. The opaque media track is scoped to the session.
    // Do not attach addresses, window titles or input contents.
    // WGC counters are current, while RTP statistics arrive asynchronously.
    // Compare changes over intervals only. Flush once per sample.
    std::ostringstream line;
    line << "video_sender=" << stats.track << " avc=" << avc
         << " preview=" << preview << " fps=" << target
         << " width=" << stats.width << " height=" << stats.height
         << " captured=" << captures << " pushed=" << pushed
         << " repeated=" << repeated
         << " encoded=" << stats.frames << " sent=" << stats.delivered
         << " key=" << stats.keyFrames << " large=" << stats.hugeFrames
         << " packets=" << stats.packets << " bytes=" << stats.bytes
         << " queue_us=" << std::llround(stats.packetDelayMs * 1000.)
         << " target_kbps=" << std::llround(stats.targetKbps);
    if (windows.count)
      line << " short_samples=" << windows.count
           << " short_peak_us=" << std::llround(windows.peakMs * 1000.);
    line << " tick_ms=" << reportAt << "\n";
    zeph::writeHostRecord(std::cerr, std::move(line).str());
  }
  void recovered(uint64_t track, unsigned delay) const {
    if (enabled)
      zeph::hostTrace(std::cerr, "video-recovered=", track, " excess_ms=", delay,
                      " tick_ms=", GetTickCount64());
  }
  void completed(const char *part) {
    if (!enabled && !measuring)
      return;
    const auto now = Clock::now();
    auto span =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last);
    last = now;
    if (measuring && span >= 50ms && uint64_t(span.count()) > longest) {
      longest = uint64_t(span.count());
      step = part;
    }
    if (enabled && span >= 80ms)
      zeph::hostTrace(std::cerr, "slow_host=", part, " elapsed_ms=", span.count(),
                      " tick_ms=", GetTickCount64());
  }
  void endProbe(J &request, uint64_t gap) {
    // Commands may send a probe before the outer event loop ends. Include
    // any time since the last sample before resetting the measurement.
    completed("control");
    if (measuring && gap && step && longest <= gap + 32) {
      request.Insert(L"busyStep", JsonValue::CreateStringValue(to_hstring(step)));
      request.Insert(L"busyMs", JsonValue::CreateNumberValue(double(longest)));
    }
    measuring = true;
    longest = 0;
    step = nullptr;
    last = Clock::now();
  }
};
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
static zeph::PointerEdge pointerEdge(const J &j) {
  const double button =
      j.GetNamedBoolean(L"right", false) ? 1. : j.GetNamedNumber(L"button", 0);
  const double gesture = j.GetNamedNumber(L"gesture", 0);
  if (!(button >= 0 && button <= 4 && button == floor(button) && gesture >= 0 &&
        gesture <= 9007199254740991. && gesture == floor(gesture)))
    return {0, 5, 0};
  return {number(j, L"id"), unsigned(button), uint64_t(gesture)};
}
static zeph::PointerTrace clickTrace(const J &j, std::wstring_view action) {
  if (!zeph::PointerTrace::enabled() ||
      (action != L"down" && action != L"up") || !number(j, L"gesture") ||
      pointerEdge(j).button)
    return {};
  return {number(j, L"epoch"),        number(j, L"id"),
          number(j, L"track"),        number(j, L"geometry"),
          number(j, L"inputVersion"), number(j, L"gesture"),
          number(j, L"op"),           action == L"down"};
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
  Capture::WindowRef previous;
  Clock::time_point previousUntil{}, holdPictureUntil{};
  Clock::time_point retry{}, lastFrame{};
  bool presented = false, closePending = false;
  std::optional<bool> restricted;
  Clock::time_point closeIssued{};
  Clock::time_point repeat{}, started{};
  zeph::CaptureCadence cadence;
  unsigned interest = 2, target{};
  zeph::WindowPicture picture;
  zeph::PictureActivity activity;
  bool observingStill{};
  unsigned configuredHz{};
  bool configuredBackground{}, configureDue{};
  bool yielding{};
  bool avc{}, softwareFallback{}, avcRejected{}, videoConfirmed{}, poolLimited{};
  bool hardwareRetried{};
  Clock::time_point lastUse{};
  zeph::VideoCodec codec{zeph::VideoCodec::VP8};
  Capture::Display display{};
  Capture::Format format{Capture::Format::SDR};
  bool colorFailed{};
  Clock::time_point videoDeadline{}, operated{}, responsiveUntil{};
  double inputToFrame{-1};
  zeph::PointerTrace nextPush;
  zeph::CapturePacing pacing;
  zeph::PacketSendDelay sendDelay;
  zeph::SendWindow sendWindow;
  zeph::ScrollBurst scrolling;
  bool reduced{}, localTail{};
  uint64_t delayReports{};
  std::string cornerInsets;
  bool blankPopup{};
  uint64_t captures{}, pushed{}, repeated{};
};
static bool isPopupSurface(const Source &s) {
  if (s.menu)
    return true;
  if (!s.window || !s.owner || s.systemDialog)
    return false;
  const auto style = GetWindowLongPtrW(s.window, GWL_STYLE);
  const auto ex = GetWindowLongPtrW(s.window, GWL_EXSTYLE);
  return popupBackdropStyle(style, ex);
}
static bool button(bool down, unsigned which) {
  INPUT i{};
  return zeph::buttonInput(down, which, i) && sendRemoteInput(1, &i) == 1;
}
static bool keyEvent(WORD k, bool down) {
  auto i = zeph::keyInput(k, down);
  return sendRemoteInput(1, &i) == 1;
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
  return sendRemoteInput(UINT(batch.size()), batch.data()) == batch.size();
}
static std::atomic<bool> elevatedControlActive{};
static UINT bridgeElevatedInput(UINT count, const INPUT *items, ULONG tag) {
  if (!elevatedControlActive.load(std::memory_order_relaxed))
    return 0;
  auto *b = zeph::bridge::activeClient();
  if (!b || !b->connected())
    return 0;
  if (!interactiveDesktop() || zeph::bridge::cursorTargetNeedsElevation())
    return b->sendInput(count, items, tag);
  return 0;
}

class Host {
  LoopTrace timing;
  int acceptedAt{-1}, firstReadback{-1}, firstSubmit{-1};
  std::shared_ptr<zeph::ServiceClient> account;
  std::unique_ptr<zeph::Peer> connection;
  zeph::Peer &peer;
  std::unique_ptr<Session, decltype(&zp_session_free)> state{zp_session(),
                                                             zp_session_free};
  SessionCatalog catalog;
#ifdef ZP_WINDOWS_QUICK
  StartMenu startMenu;
  zeph::health::Inspection checkup;
  uint64_t checkEpoch{}, checkTicket{};
  Clock::time_point nextCheck{};
  TrayMirror tray;
  TrayMirror::Items trayState;
  Clock::time_point trayUntil{}, trayCheck{};
  Clock::time_point nextReleaseOffer{};
  uint64_t offeredRelease{};
#endif
  zeph::CatalogBudget iconBudget;
  bool separateArtwork{};
  uint64_t artworkTicket{};
  std::set<std::wstring> rules;
  std::set<std::wstring> agentAllow, agentDeny, agentCapture;
  Automation automation;
  Capture::Context captureContext;
  std::map<uint64_t, Live> live;
  struct AppListing {
    std::wstring title;
    bool launch{}, documents{}, admin{};
    int pin{}, recent{}, frequent{};
    bool operator==(const AppListing &) const = default;
  };
  // Non-app rows cache their serialized delta. For app rows keep the exact
  // last icon separately from the small, frequently changing menu fields.
  std::map<std::wstring, AppListing> publishedApps;
  std::map<std::wstring, std::wstring> cache;
  uint64_t serial = 0, epoch = 0, lastControl = 0, revision = 0;
  bool approved = false, fusion = false, dirty = true;
  bool separatePointer = false;
  std::wstring returningToDesktop;
  zeph::DesktopSelection desktopSelection;
  zeph::PointerState lastPointer;
  Clock::time_point pollPointer{}, repeatPointer{};
  bool linked = false, fastEntry = false, watch = false, retained = false;
  zeph::LocalGrant linkedGrant;
  std::string routeProof;
  bool preview = false, allScreens = false;
  std::wstring display, device;
  std::filesystem::path ruleFile;
  Workspace *workspace{};
  HostOptions options;
  zeph::ControlGate gate;
  zeph::InputPulse pulse;
  bool focusProtocol{};
  struct FocusHold {
    zeph::LinkContinuity lease;
    HWND window{}, child{};
    DWORD pid{};
    uint64_t epoch{}, id{}, track{}, geometry{};
  } focusHold;
  SharingPanel panel{gate};
  std::unique_ptr<zeph::Exchange> files;
  std::unique_ptr<zeph::ClipboardDevice> board;
  std::unique_ptr<zeph::ClipboardSync> clipboard;
  std::unique_ptr<zeph::PortSharing> tcp;
  struct SharingAudio {
    uint64_t source{};
    DWORD pid{};
    std::unique_ptr<WindowsSound> stream;
    bool live{};
    std::unique_ptr<SpeakerLease> speakers;
    SpeakerLease::State output{SpeakerLease::State::Starting};
    bool requested{};
  };
  std::unique_ptr<zeph::SoundBus> sound;
  std::map<uint64_t, SharingAudio> voices;
  bool personalSound() const {
    return linked && linkedGrant.personal() && !retained && !watch && !agentSession &&
           workspace && !transferView && !background &&
           zeph::granted(rights, zeph::Audio | zeph::Desktop);
  }
  void soundFields(J &j) const {
    if (!personalSound())
      return;
    j.Insert(L"personalSound", JsonValue::CreateBooleanValue(true));
    j.Insert(L"muteWindows", JsonValue::CreateBooleanValue(workspace->muteRemote.load()));
    for (auto &[token, item] : voices) {
      if (!item.speakers)
        continue;
      num(j, L"systemToken", token);
      j.Insert(L"outputMuted", JsonValue::CreateBooleanValue(
          item.output == SpeakerLease::State::Muted));
      j.Insert(L"muteError", JsonValue::CreateBooleanValue(
          item.output == SpeakerLease::State::Failed));
    }
  }
  void soundState(uint64_t token, const wchar_t *state) {
    auto j = message(L"sound");
    soundFields(j);
    num(j, L"token", token);
    str(j, L"state", state);
    send(j);
  }
  bool audible(uint64_t id, bool system) const {
    auto i = live.find(id);
    bool visible = false;
    if (i != live.end()) {
      auto &s = i->second.source;
      DWORD pid = 0;
      visible = i->second.track && s.window && !s.owner && !s.menu && s.pid &&
                !destroyed.contains(s.window) &&
                GetWindowThreadProcessId(s.window, &pid) && pid == s.pid &&
                IsWindowVisible(s.window) && !IsIconic(s.window) &&
                options.allowsFusionWindow(s, catalog.apps, rules);
    }
    return !gate.explicitPause() && !background &&
           zeph::audioAllowed(rights, fusion, system, id, visible, personalSound());
  }
  void stopAudio(uint64_t token) {
    if (sound)
      sound->remove(token);
    if (voices.erase(token))
      dataPanel();
  }
  void resetAudio(bool keepSystem) {
    if (keepSystem && personalSound() && voices.size() == 1 &&
        voices.begin()->second.speakers)
      return;
    if (sound)
      for (auto &[token, _] : voices)
        sound->remove(token);
    if (!voices.empty()) {
      voices.clear();
      dataPanel();
    }
  }
  void requestSound(const J &j, uint64_t op) {
    auto id = number(j, L"id");
    bool system = j.GetNamedBoolean(L"system", false);
    if (!sound || !audible(id, system)) {
      soundState(op, L"denied");
      return;
    }
    DWORD pid = id ? live.at(id).source.pid : 0;
    for (auto &[token, item] : voices)
      if (!pid || !item.pid || item.pid == pid) {
        soundState(op, L"duplicate");
        return;
      }
    if (!sound->add(op, j.GetNamedBoolean(L"low", false))) {
      soundState(op, L"limit");
      return;
    }
    try {
      SharingAudio item;
      item.source = id;
      item.pid = pid;
      if (!pid && personalSound())
        item.speakers = std::make_unique<SpeakerLease>();
      item.stream = std::make_unique<WindowsSound>(
          pid ? std::optional<DWORD>(pid) : std::nullopt,
          item.speakers ? item.speakers->process() : 0);
      voices.emplace(op, std::move(item));
    } catch (...) {
      sound->remove(op);
      soundState(op, L"unavailable");
      return;
    }
    dataPanel();
  }
  void tickSound() {
    if (!sound || voices.empty())
      return;
    for (auto it = voices.begin(); it != voices.end();) {
      auto token = it->first;
      auto &item = it->second;
      ++it;
      if (!audible(item.source, item.pid == 0) ||
          (item.pid && live.at(item.source).source.pid != item.pid)) {
        stopAudio(token);
        soundState(token, L"denied");
        continue;
      }
      std::vector<zeph::Stereo> samples;
      auto state = item.stream->take(samples);
      if (state == WindowsSound::Status::Starting)
        continue;
      if (state != WindowsSound::Status::Running) {
        stopAudio(token);
        soundState(token, L"unavailable");
        continue;
      }
      bool changed = !item.live;
      if (item.speakers) {
        const bool mute = workspace->muteRemote.load();
        const auto status = item.speakers->update(mute);
        changed |= item.output != status || mute != item.requested;
        item.output = status;
        item.requested = mute;
      }
      if (changed) {
        item.live = true;
        soundState(token, L"live");
      }
      for (auto &s : samples)
        if (!sound->push(token, s)) {
          stopAudio(token);
          soundState(token, L"unavailable");
          break;
        }
    }
  }
  struct FilePaste {
    std::string ticket;
    uint64_t source{}, epoch{}, version{}, board{};
    HWND window{}, child{};
    DWORD pid{};
    uint32_t clipEpoch{};
    Clock::time_point deadline{};
  } paste;
  bool pasteAvailable() const {
    return linked && linkedGrant.personal() && !retained && !agentSession &&
           !watch && !background && !transferView && !sharedFolder && files &&
           board && clipboard && files->active() &&
           zeph::granted(rights, zeph::Input | zeph::ClipFile | zeph::fileRights);
  }
  unsigned clipMode = 0;
  void clearClipboardLink() {
    paste = {};
    if (clipboard)
      clipboard->revoke();
    clipboard.reset();
    board.reset();
    rights &= ~zeph::clipboardRights;
    clipMode = 0;
  }
  std::filesystem::path exchangeFolder;
  zeph::FileRoots fileLocations;
  bool allowWriteback = false, allowRecycle = false;
  bool allowDocuments{}, sharedFolder{};
  struct Opening {
    uint64_t op{}, epoch{}, version{};
    std::wstring app;
    std::unique_ptr<DocumentOpening> task;
    bool solution{};
    std::filesystem::path returnFile;
  };
  std::optional<Opening> pendingDocument;
  std::vector<DocumentWatch> documentEdits;
  Clock::time_point editCheck{}, cleanupDue{};
  std::optional<TemporaryDocuments> temporaryDocuments;
  std::jthread cleanupWorker;
  int lastRetention{};
  struct WindowDrop {
    std::string ticket;
    Source source;
    uint64_t op{}, id{}, version{}, geometry{}, track{};
    POINT point{};
    windowdrop::Active active;
    windowdrop::Target target;
    std::optional<windowdrop::Target> expected;
    std::vector<zeph::FileEntry> entries;
    std::future<windowdrop::Target> base;
    std::future<bool> delivered;
    Clock::time_point deadline;
    bool finishing{}, conflict{}, openingText{};
  };
  std::optional<WindowDrop> drop;
  // The preview has no staging directory, filenames or upload authorization.
  // Keep its local destination only long enough to check the final hit again.
  std::optional<WindowDrop> dropPreview;
  Clock::time_point nextDropPreview{};
  bool acceptsWindowDrop(unsigned direction = zeph::FileReceive) const {
    return approved && linked && linkedGrant.personal() && !retained && !agentSession &&
           !closing && !watch && !background && !transferView && !preview && fusion &&
           !sharedFolder && files && files->active() &&
           zeph::granted(rights, zeph::Input | zeph::Fusion | direction);
  }
  void clearDropPreview() {
    if (dropPreview)
      *dropPreview->active = false;
    dropPreview.reset();
  }
  void forgetDrop() {
    clearDropPreview();
    if (!drop)
      return;
    *drop->active = false;
    if (files)
      files->cancelDrop();
    drop.reset();
  }
  void dropReply(bool ok, const wchar_t *reason = nullptr) {
    auto &d = *drop;
    if (d.op) {
      auto ack = message(L"ack");
      num(ack, L"op", d.op);
      str(ack, L"action", d.finishing ? L"finishDrop" : L"beginDrop");
      ack.Insert(L"ok", JsonValue::CreateBooleanValue(ok));
      ack.Insert(L"copy", JsonValue::CreateBooleanValue(d.conflict));
      if (ok && d.finishing && d.target.explorer)
        str(ack, L"dropInto", d.target.subfolder ? L"child" : L"current");
      if (!ok)
        str(ack, L"dropError", reason ? reason : d.openingText ? L"document" :
            d.finishing ? L"delivery" : L"target");
      send(ack);
      d.op = 0;
    }
    if (!ok || d.finishing)
      forgetDrop();
  }
  void previewDrop(const J &j, uint64_t op) {
    const auto now = Clock::now();
    if (drop || !acceptsWindowDrop() || now < nextDropPreview || !buttons.empty() ||
        !keys.empty() || pointerKeys.any() || automation.writing())
      return;
    auto id = number(j, L"id");
    auto it = live.find(id);
    auto x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
    if (it == live.end() || !op || !(x >= 0 && x < 1 && y >= 0 && y < 1))
      return;
    const auto &s = it->second.source;
    WindowDrop d;
    d.id = id;
    d.version = gate.version();
    d.geometry = number(j, L"geometry");
    d.track = number(j, L"track");
    d.source = s;
    if (!s.window || s.menu || !windowdrop::explorer(s.window) ||
        GetForegroundWindow() != s.window || !sameDropWindow(d))
      return;
    // Never focus an app, inject input or queue work behind a stalled Shell.
    if (dropPreview && dropPreview->base.valid() && dropPreview->base.wait_for(0s) !=
        std::future_status::ready)
      return;
    clearDropPreview();
    nextDropPreview = now + 150ms;
    d.active = std::make_shared<std::atomic_bool>(true);
    d.op = op;
    d.deadline = now + 2s;
    const auto r = s.rect;
    d.point = {r.left + LONG(x * (r.right - r.left)), r.top + LONG(y * (r.bottom - r.top))};
    d.base = windowdrop::resolve(s.window, s.pid, d.point, d.active, windowdrop::Intent::Preview);
    dropPreview = std::move(d);
  }
  void tickDropPreview() {
    if (!dropPreview)
      return;
    auto &d = *dropPreview;
    if (Clock::now() > d.deadline || !gate.accepts(d.version) || !acceptsWindowDrop())
      return clearDropPreview();
    if (!d.base.valid() || d.base.wait_for(0s) != std::future_status::ready)
      return;
    try {
      d.target = d.base.get();
    } catch (...) {
      return clearDropPreview();
    }
    if (!d.target.explorer || !sameDropWindow(d) ||
        GetForegroundWindow() != d.source.window)
      return clearDropPreview();
    auto info = message(L"dropPreview");
    num(info, L"op", d.op);
    num(info, L"id", d.id);
    num(info, L"geometry", d.geometry);
    num(info, L"track", d.track);
    num(info, L"inputVersion", d.version);
    if (d.target.directory.empty()) {
      // A non-filesystem view or ambiguous subfolder is not an affirmative
      // hint. Never disclose a path or guess the current directory instead.
      const std::wstring_view issue(d.target.problem ? d.target.problem : L"");
      if (issue == L"folder" || issue == L"unclearFolder") {
        str(info, L"dropInto", L"pickFolder");
        send(info);
      }
      return clearDropPreview();
    }
    str(info, L"dropInto", d.target.subfolder ? L"child" : L"current");
    if (d.target.contains(d.point)) {
      const auto &rect = d.source.rect;
      const auto &row = d.target.row;
      if (row.left >= rect.left && row.top >= rect.top &&
          row.right <= rect.right && row.bottom <= rect.bottom) {
        num(info, L"rowLeft", row.left - rect.left);
        num(info, L"rowTop", row.top - rect.top);
        num(info, L"rowRight", row.right - rect.left);
        num(info, L"rowBottom", row.bottom - rect.top);
      }
    }
    d.deadline = Clock::now() + 90s;
    send(info);
  }
  bool beginDrop(Live &item, const J &j, uint64_t op) {
    auto &s = item.source;
    auto x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
    auto ticket = to_string(j.GetNamedString(L"ticket", L""));
    auto rows = j.GetNamedArray(L"items", JsonArray{});
    if (drop || !acceptsWindowDrop() || !s.window || s.menu || !current(s) ||
        !IsWindowEnabled(s.window) || isInputRestricted(item) ||
        !options.allowsFusionWindow(s, catalog.apps, rules) ||
        !buttons.empty() || !keys.empty() || pointerKeys.any() || automation.writing() ||
        !op || ticket.size() != 32 || ticket.find_first_not_of("0123456789abcdef") != ticket.npos ||
        !rows.Size() || rows.Size() > 32 || !(x >= 0 && x < 1 && y >= 0 && y < 1))
      return false;
    WindowDrop d;
    for (auto value : rows) {
      const auto row = value.GetObject();
      auto name = to_string(row.GetNamedString(L"name", L""));
      if (name.empty() || name.size() > 1024 || name.find('/') != name.npos ||
          name.find('\0') != name.npos || !zp_file_valid(name.c_str()))
        return false;
      d.entries.push_back({name, row.GetNamedBoolean(L"folder", false)});
    }
    if (!beforeInjection(j) || !activate(item, j) || focus != s.window || !current(s))
      return false;
    // A delayed OLE callback can leave the XAML editor unresponsive. Reject
    // unsupported batches before receiving bytes, even for a drop via a menu.
    if (focusedExecutable(L"notepad.exe")) {
      const auto &first = d.entries.front();
      const bool text = d.entries.size() == 1 && !first.directory &&
                        notepadText(std::wstring(to_hstring(first.path)));
      if (!text || !documentAllowed(s.app, gate.version())) {
        auto ack = message(L"ack");
        num(ack, L"op", op);
        str(ack, L"action", L"beginDrop");
        str(ack, L"dropError", text ? L"openPermission" : L"textOnly");
        ack.Insert(L"ok", JsonValue::CreateBooleanValue(false));
        send(ack);
        return true;
      }
    }
    const auto r = s.rect;
    d.point = {r.left + LONG(x * (r.right - r.left)), r.top + LONG(y * (r.bottom - r.top))};
    const auto hint = number(j, L"previewOp");
    if (hint) {
      if (!dropPreview || dropPreview->op != hint || dropPreview->id != item.id ||
          dropPreview->target.directory.empty() || !sameDropWindow(*dropPreview) ||
          !gate.accepts(dropPreview->version) || Clock::now() > dropPreview->deadline ||
          j.GetNamedBoolean(L"currentFolder", false) ||
          (!dropPreview->target.contains(d.point) &&
           (d.point.x != dropPreview->point.x || d.point.y != dropPreview->point.y))) {
        auto ack = message(L"ack");
        num(ack, L"op", op);
        str(ack, L"action", L"beginDrop");
        str(ack, L"dropError", L"changed");
        ack.Insert(L"ok", JsonValue::CreateBooleanValue(false));
        send(ack);
        return true;
      }
      d.expected = dropPreview->target;
    }
    clearDropPreview();
    d.ticket = std::move(ticket);
    d.source = s;
    d.op = op;
    d.id = item.id;
    d.track = item.track;
    d.geometry = item.geometry;
    d.version = gate.version();
    d.active = std::make_shared<std::atomic_bool>(true);
    d.deadline = Clock::now() + 5s;
    d.base = windowdrop::resolve(s.window, s.pid, d.point, d.active,
        j.GetNamedBoolean(L"currentFolder", false) ? windowdrop::Intent::CurrentFolder
                                                  : windowdrop::Intent::Drop);
    drop = std::move(d);
    return true;
  }
  bool sameDropWindow(const WindowDrop &d) {
    auto it = live.find(d.id);
    return it != live.end() && it->second.presented &&
           d.track == it->second.track && d.geometry == it->second.geometry &&
           sameWindowTarget(d.source, it->second.source) && current(d.source) &&
           !isInputRestricted(it->second) &&
           options.allowsFusionWindow(d.source, catalog.apps, rules);
  }
  void tickDrop() {
    if (!drop)
      return;
    auto &d = *drop;
    if (!acceptsWindowDrop() || Clock::now() > d.deadline ||
        (d.op && (!gate.accepts(d.version) || !sameDropWindow(d))) ||
        (d.openingText && !documentAllowed(d.source.app, d.version)))
      return dropReply(false, Clock::now() > d.deadline ? L"timeout" : L"changed");
    if (!d.op)
      return;
    try {
      if (d.base.valid() && d.base.wait_for(0s) == std::future_status::ready) {
        d.target = d.base.get();
        if (d.target.directory.empty())
          return dropReply(false, d.target.problem ? d.target.problem :
              windowdrop::explorer(d.source.window) ? L"folder" : L"target");
        if (d.expected && !d.expected->sameFolder(d.target))
          return dropReply(false, L"changed");
        if (!files->beginDrop(d.ticket, to_string(d.target.directory.wstring()), d.entries))
          return dropReply(false, L"write");
        d.deadline = Clock::now() + 30min;
        dropReply(true);
      } else if (d.delivered.valid() && d.delivered.wait_for(0s) == std::future_status::ready) {
        dropReply(d.delivered.get());
      }
    } catch (...) {
      if (drop)
        dropReply(false);
    }
  }
  bool finishDrop(const J &j, uint64_t op) {
    if (!drop || drop->op || !acceptsWindowDrop() || !op ||
        to_string(j.GetNamedString(L"ticket", L"")) != drop->ticket)
      return false;
    auto &d = *drop;
    std::string digest;
    auto names = files->takeDrop(d.ticket, &digest);
    d.finishing = true;
    d.op = op;
    if (names.size() != d.entries.size()) {
      dropReply(false);
      return true;
    }
    std::vector<std::filesystem::path> paths;
    for (size_t i = 0; i < names.size(); ++i) {
      d.conflict |= names[i] != d.entries[i].path;
      paths.push_back(d.target.directory / std::wstring(to_hstring(names[i])));
    }
    if (d.target.explorer) {
      // The files are already in the pinned directory. No activation,
      // clipboard action or second copy is needed.
      dropReply(true);
    } else if (!sameDropWindow(d) || !gate.accepts(d.version) || !beforeInjection(j) ||
               !buttons.empty() || !keys.empty() || automation.writing()) {
      dropReply(false);
    } else {
      if (focus != d.source.window || !focused() || pointerKeys.any()) {
        dropReply(false, L"changed");
        return true;
      }
      // Modern Notepad's XAML editor does not reliably finish a synthetic
      // OLE drag. Use its registered document activation exactly once.
      if (focusedExecutable(L"notepad.exe")) {
        if (paths.size() != 1 || digest.empty() || !notepadText(paths.front())) {
          dropReply(false, L"document");
          return true;
        }
        if (!documentAllowed(d.source.app, d.version)) {
          dropReply(false, L"openPermission");
          return true;
        }
        d.openingText = true;
        d.deadline = Clock::now() + 7s;
        d.delivered = windowdrop::openText(d.source.window, d.source.pid,
            catalog.apps.at(d.source.app), d.target.directory, names.front(), digest, d.active);
      } else {
        d.deadline = Clock::now() + 4s;
        d.delivered = windowdrop::deliver(d.source.window, d.source.pid, d.point,
                                          std::move(paths), d.active);
      }
    }
    return true;
  }
  bool documentAllowed(const std::wstring &id, uint64_t version) const {
    auto a = catalog.apps.find(id);
    return approved && !closing && !background && fusion && !preview &&
           allowDocuments && files && files->active() &&
           gate.accepts(version) &&
           zeph::granted(rights, zeph::Input | zeph::Launch | zeph::Fusion |
                                     zeph::FileReceive) &&
           a != catalog.apps.end() && options.allowsLaunch(a->second) &&
           !blocked(a->second, rules) && supportsDocument(a->second);
  }
  bool beginOpen(const J &j, uint64_t op) {
    auto version = number(j, L"inputVersion");
    auto id = std::wstring(j.GetNamedString(L"app", L""));
    if (pendingDocument || !documentAllowed(id, version))
      return false;
    const auto file = j.GetNamedString(L"file", L"");
    const bool solution = solutionFile(std::wstring(file));
    if (solution && (!j.GetNamedBoolean(L"solutionReview", false) ||
                     !personalDisplay() || documentProfile(catalog.apps.at(id)) != L"studio"))
      return false;
    auto name = to_string(file);
    auto digest = to_string(j.GetNamedString(L"sha256", L""));
    if (!files->claimUpload(name, digest))
      return false;
    try {
      const bool follow = j.GetNamedBoolean(L"autoReturn", false) && !solution &&
          personalDisplay() && !sharedFolder && allowWriteback &&
          zeph::granted(rights, zeph::fileRights) && documentEdits.size() < 64;
      pendingDocument.emplace(Opening{
          op, epoch, version, id,
          std::make_unique<DocumentOpening>(catalog.apps.at(id), exchangeFolder,
                                            name, digest, solution), solution,
          follow ? exchangeFolder / std::wstring(file) : std::filesystem::path{}});
      return true;
    } catch (...) {
      return false;
    }
  }
  bool setTemporaryRetention(int days) {
    if (!temporaryDocuments || !personalDisplay() || !files || !files->active() ||
        !zeph::granted(rights, zeph::fileRights) || !zeph::document::retentionDays(days))
      return false;
    const auto now = Clock::now();
    if (days == lastRetention && now < cleanupDue) return true;
    lastRetention = days;
    cleanupDue = now + 1h;
    cleanupWorker.request_stop();
    if (days)
      cleanupWorker = std::jthread([folder = *temporaryDocuments, days](std::stop_token stop) {
        folder.clean(days, stop);
      });
    return true;
  }
  void clearDocumentSession() {
    documentEdits.clear();
    cleanupWorker.request_stop();
    temporaryDocuments.reset();
    cleanupDue = {};
  }
  void tickEdits() {
    if (documentEdits.empty() || Clock::now() < editCheck || !personalDisplay() ||
        !allowWriteback || !files || !files->active() || !allowDocuments ||
        !zeph::granted(rights, zeph::fileRights) || !interactiveDesktop()) return;
    const auto now = Clock::now();
    editCheck = now + 400ms;
    std::erase_if(documentEdits, [&](DocumentWatch &edit) {
      auto app = catalog.apps.find(edit.app);
      const bool allowed = app != catalog.apps.end() && options.allowsLaunch(app->second) &&
                           !blocked(app->second, rules);
      auto ready = allowed ? edit.poll(now) : std::optional<bool>{false};
      if (!ready) return false;
      auto event = message(L"documentClosed");
      num(event, L"op", edit.op);
      event.Insert(L"ok", JsonValue::CreateBooleanValue(*ready));
      send(event);
      return true;
    });
  }
  void tickDocument() {
    tickEdits();
    if (!pendingDocument)
      return;
    auto &job = *pendingDocument;
    if (job.epoch != epoch || !documentAllowed(job.app, job.version) ||
        (job.solution && !personalDisplay())) {
      job.task->cancel();
    } else if (job.task->awaitingApproval()) {
      if (interactiveDesktop() && job.task->approve())
        gate.human(GetTickCount64());
      else
        job.task->cancel();
    }
    auto result = job.task->result();
    if (!result)
      return;
    auto pending = std::move(*pendingDocument);
    pendingDocument.reset();
    if (pending.epoch != epoch)
      return;
    const bool ok = *result;
    if (ok)
      scan = {};
    auto ack = message(L"ack");
    num(ack, L"op", pending.op);
    str(ack, L"action", L"openDocument");
    if (ok && !pending.returnFile.empty() && documentAllowed(pending.app, pending.version) &&
        personalDisplay() && allowWriteback && !sharedFolder) {
      documentEdits.emplace_back(pending.op, pending.app, std::move(pending.returnFile),
                                documentProfile(catalog.apps.at(pending.app)), Clock::now());
      ack.Insert(L"autoReturn", JsonValue::CreateBooleanValue(true));
    }
    ack.Insert(L"ok", JsonValue::CreateBooleanValue(ok));
    if (pending.task->uncertain())
      str(ack, L"problem", L"unconfirmed");
    send(ack);
  }
  void dataPanel() {
    std::wstring notice;
    if (rights & zeph::dataRights)
      notice =
          options.tr(L"停止数据共享", L"停止資料共享", L"Stop data sharing");
    if (allowWriteback && files)
      notice = options.tr(L"可写回 · 停止数据共享", L"可寫回 · 停止資料共享",
                          L"Write back · Stop data");
    if (clipMode)
      notice = options.tr(L"剪贴板 · 停止共享", L"剪貼簿 · 停止共享",
                          L"Clipboard · Stop data");
    if (!voices.empty())
      notice = voices.begin()->second.pid
                   ? options.tr(L"应用声音 · 停止共享", L"程式音訊 · 停止共享",
                                L"App audio · Stop data")
                   : options.tr(L"系统声音 · 停止共享", L"系統音訊 · 停止共享",
                                L"System audio · Stop data");
    const auto access = shareAccess(rights);
    if (workspace)
      workspace->access = access;
    panel.data(exchangeFolder, notice, sharedFolder, access, rights);
  }
  void beginData(zeph::Targets targets) {
    if (rights & zeph::Audio) {
      try {
        sound = std::make_unique<zeph::SoundBus>(peer.port(zeph::Stream::Audio),
                                                 true, rights);
      } catch (...) {
        rights &= ~zeph::Audio;
      }
    }
    if (rights & zeph::Forward) {
      try {
        tcp = std::make_unique<zeph::PortSharing>(
            peer.port(zeph::Stream::Tunnel), true, rights, std::move(targets),
            linked && linkedGrant.personal() && !retained && !watch && !agentSession);
      } catch (...) {
        rights &= ~zeph::Forward;
      }
    }
    if (rights & zeph::fileRights) {
      try {
        const bool chosen = workspace && workspace->folder;
        auto dir = chosen ? workspace->folder.path()
                          : std::filesystem::absolute(ruleFile).parent_path() /
                                L"Exchange";
        if (!chosen)
          std::filesystem::create_directory(dir);
        const bool browse = linked && linkedGrant.personal() &&
            !retained && !agentSession && !watch && !chosen &&
            (linkedGrant.options & zeph::LocalGrant::Browse) &&
            zeph::granted(rights, zeph::fileRights | zeph::Input);
        const auto places = browse ? personalFileRoots() : zeph::FileRoots{};
        const auto &owner = account ? account->binding() : peer.remoteKey();
        if (linked && linkedGrant.personal() && !retained && !agentSession && !watch && !chosen &&
            zeph::deviceId(owner) && zeph::granted(rights, zeph::fileRights | zeph::Input))
          temporaryDocuments.emplace(dir, owner);
        files = std::make_unique<zeph::Exchange>(
            peer.port(zeph::Stream::Files), true, rights,
            to_string(dir.wstring()), allowWriteback, allowRecycle,
            places, [folder = temporaryDocuments](const std::string &path) {
              if (folder) folder->record(path);
            });
        for (const auto &alias : files->locations())
          fileLocations.emplace(alias, places.at(alias));
        exchangeFolder = dir;
        sharedFolder = chosen;
      } catch (...) {
        rights &= ~(zeph::fileRights | zeph::ClipFile);
        allowWriteback = allowRecycle = false;
        allowDocuments = false;
        std::cout << "exchange=folder-unavailable\n";
      }
    }
    // Keep the directory pinned until the transfer grant owns it. A failed
    // grant must never substitute a different root.
    if (workspace)
      workspace->folder = {};
    beginClipboard();
    dataPanel();
  }
  void beginClipboard() {
    if (rights & zeph::clipboardRights) {
      try {
        board = windowsClipboard(panel.clipboardOwner(), exchangeFolder, fileLocations);
        clipboard = std::make_unique<zeph::ClipboardSync>(
            peer.port(zeph::Stream::Clipboard), true, rights);
      } catch (...) {
        clearClipboardLink();
      }
    }
  }
  void endData() {
    clearDocumentSession();
    forgetDrop();
    if (pendingDocument)
      pendingDocument->task->cancel();
    allowDocuments = false;
    voices.clear();
    sound.reset();
    if (tcp)
      tcp->revoke();
    tcp.reset();
    clearClipboardLink();
    if (files)
      files->revoke();
    files.reset();
    fileLocations.clear();
    exchangeFolder.clear();
    sharedFolder = false;
    rights &= ~zeph::dataRights;
    allowWriteback = allowRecycle = false;
  }
  void tickData() {
    if (panel.takeRevoke()) {
      endData();
      dataPanel();
      gate.invalidate();
      std::cout << "data=revoked\n";
    } else if (files && !files->active()) {
      clearDocumentSession();
      if (rights & zeph::ClipFile)
        clearClipboardLink();
      files.reset();
      fileLocations.clear();
      exchangeFolder.clear();
      sharedFolder = false;
      allowDocuments = false;
      rights &= ~(zeph::fileRights | zeph::ClipFile);
      allowWriteback = allowRecycle = false;
      dataPanel();
      gate.invalidate();
      std::cout << "exchange=stopped\n";
    }
    if (tcp && !tcp->poll()) {
      tcp.reset();
      rights &= ~zeph::Forward;
      dataPanel();
      gate.invalidate();
    }
    if (clipboard) {
      if (!clipboard->poll(*board)) {
        clearClipboardLink();
        dataPanel();
        gate.invalidate();
      } else if (clipMode != clipboard->status().mode) {
        clipMode = clipboard->status().mode;
        dataPanel();
      }
    }
  }
  WindowLayout layout;
  struct LayoutCommand {
    uint64_t op{}, epoch{}, started{};
    bool prepare{};
    uint64_t source{}, returnOp{};
    uint32_t returnVersion{};
  } layoutCommand;
  uint64_t lastLayoutMs{};
  PrivacyScreen privacy;
  unsigned restoreDelay = 30;
  bool localRestore = false;
  std::set<std::wstring> returnedLocally;
  bool closing = false, background = false, transferView = false;
  bool agentSession = false;
  zeph::AgentInvitation agentLease;
  uint32_t rights{}, lastVersion{};
  uint64_t inputSource{};
  HWND focus{};
  DWORD focusPid{};
  const wchar_t *inputFailure = nullptr;
  bool refuse(const wchar_t *reason) {
    inputFailure = reason;
    return false;
  }
  bool personalDisplay() const {
    return workspace && approved && linked && linkedGrant.personal() && !retained &&
           !watch && !agentSession && !background && !transferView && !preview &&
           !closing && (rights & zeph::Input);
  }
  bool canMatchDesktop() const {
    return personalDisplay() && !fusion && !allScreens && !localRestore &&
           zeph::granted(rights, zeph::Desktop | zeph::Layout) &&
           (layout.desktopMode() || (!layout.active() && layout.display().empty()));
  }
  void sendDisplayAccess() {
    auto j = message(L"access");
    stateFields(j);
    send(j);
  }
  bool beginLayoutChange(uint64_t op, const Source *screen = nullptr,
                         VirtualDisplay::Request request = {}) {
    if (!layout.startChange(screen, std::move(request)))
      return false;
    layoutCommand = {op, epoch, GetTickCount64(), screen != nullptr};
    gate.invalidate();
    updateAccess();
    return true;
  }
  void finishLayoutChange() {
    auto result = layout.pollChange();
    if (!result)
      return;
    const auto completed = std::exchange(layoutCommand, LayoutCommand{});
    if (!completed.source)
      lastLayoutMs = GetTickCount64() - completed.started;
    const bool canReturn = completed.returnOp && gate.accepts(completed.returnVersion) &&
                           fusion && !transferView && (rights & zeph::Layout);
    panel.status(layout.movedApps());
    scan = {};
    gate.invalidate();
    updateAccess();
    if (!approved || closing || epoch != completed.epoch)
      return;
    auto ack = message(L"ack");
    num(ack, L"op", completed.op);
    num(ack, L"id", completed.source);
    str(ack, L"action", completed.source ? L"layout" :
                        completed.prepare ? L"prepareHD" : L"restoreAll");
    if (completed.prepare)
      ack.Insert(L"matched", JsonValue::CreateBooleanValue(*result && layout.matchedDisplay()));
    ack.Insert(L"ok", JsonValue::CreateBooleanValue(*result));
    send(ack);
    if (completed.returnOp && !(canReturn && !gate.paused() && beginLayoutChange(completed.returnOp))) {
      auto failed = message(L"ack");
      num(failed, L"op", completed.returnOp);
      num(failed, L"id", 0);
      str(failed, L"action", L"restoreAll");
      failed.Insert(L"ok", JsonValue::CreateBooleanValue(false));
      send(failed);
    }
  }
  bool setPrivacy(const J &j, bool enabled) {
    if (!enabled) {
      privacy.stop();
      sendDisplayAccess();
      return true;
    }
    if (!personalDisplay() || !workspace->allowPrivacy.load() || !grantedForClick() ||
        !beforeInjection(j) || !interactiveDesktop() || !buttons.empty() ||
        !keys.empty() || pointerKeys.any())
      return refuse(L"privacy-denied");
    if (!privacy.active()) {
      using Result = PrivacyScreen::Result;
      switch (privacy.start()) {
      case Result::NoScreen: return refuse(L"privacy-no-monitor");
      case Result::Unsupported: return refuse(L"privacy-unsupported");
      case Result::Failed: return refuse(L"privacy-failed");
      case Result::Started: break;
      }
    }
    if (!beforeInjection(j) || !privacy.active() || !interactiveDesktop()) {
      privacy.stop();
      return refuse(L"privacy-denied");
    }
    sendDisplayAccess();
    return true;
  }
  static VirtualDisplay::Request displayIntent(const J &j, bool fusionRequest = false) {
    auto bounded = [&](const wchar_t *field) {
      return unsigned(std::min<uint64_t>(number(j, field), 10000));
    };
    const auto key = j.GetNamedString(fusionRequest ? L"virtualKey" : L"displayKey", L"");
    return {bounded(L"logicalWidth"), bounded(L"logicalHeight"), bounded(L"backing"),
            fusionRequest ? bounded(L"scale") : 0, std::wstring(key)};
  }
  bool matchSelectedScreen(const J &j, bool virtualOnly) {
    if (layout.active() || !canMatchDesktop() || !grantedForClick() || !beforeInjection(j) ||
        !buttons.empty() || !keys.empty() || pointerKeys.any())
      return refuse(L"display-denied");
    const auto request = displayIntent(j);
    if (request.identity.empty() || request.identity.size() > 32)
      return refuse(L"display-changed");
    for (const auto &screen : displays()) {
      if (screen.display != display || VirtualDisplay::desktopIdentity(screen) != request.identity ||
          (virtualOnly && !VirtualDisplay::eligible(screen)))
        continue;
      if (!beforeInjection(j))
        return refuse(L"display-denied");
      release("desktop-match");
      const bool ok = layout.matchDesktop(screen, request);
      gate.invalidate();
      return ok || refuse(layout.desktopMode() ? L"display-restore" : L"display-no-mode");
    }
    return refuse(L"display-changed");
  }
  bool setDesktopMatch(const J &j, bool enabled) {
    if (display != std::wstring_view(j.GetNamedString(L"display", L"")))
      return refuse(L"display-changed");
    if (!enabled && layout.desktopMode()) {
      release("desktop-original");
      const bool restored = layout.restore();
      gate.invalidate();
      reset(false, true);
      refresh();
      return restored || refuse(L"display-restore");
    }
    if (!enabled)
      return refuse(L"display-denied");
    const bool ok = matchSelectedScreen(j, false);
    if (ok || layout.desktopMode()) {
      reset(false, true);
      refresh();
    }
    return ok;
  }
  std::set<WORD> keys;
  zeph::ClickModifiers pointerKeys;
  bool releasePointerKeys() {
    const bool ctrl = !pointerKeys.ctrl || keys.contains(VK_CONTROL) ||
                      keyEvent(VK_CONTROL, false);
    const bool shift = !pointerKeys.shift || keys.contains(VK_SHIFT) ||
                       keyEvent(VK_SHIFT, false);
    pointerKeys = {};
    return ctrl && shift;
  }
  zeph::PointerPresses buttons;
  zeph::RibbonTap ribbonTap;
  zeph::RibbonFollow ribbonFollow;
  zeph::ReleaseReceipt released;
  zeph::MenuDismissal dismissal;
  zeph::InputSurface surface(const Live &l) const {
    return {epoch, l.id, l.track, l.geometry, gate.version()};
  }
  bool followRibbon(const Live &child, bool publish) {
    auto it = live.find(ribbonFollow.owner.source);
    if (it == live.end() || !fusion || !(rights & zeph::Input) ||
        !gate.accepts(ribbonFollow.owner.version))
      return false;
    const auto &owner = it->second;
    const auto parent = surface(owner), menu = surface(child);
    const auto now = GetTickCount64();
    if (!ribbonFollow.eligible(parent, menu, now) || !owner.presented ||
        child.source.owner != owner.source.window ||
        child.source.pid != owner.source.pid ||
        child.source.app != owner.source.app ||
        child.restricted.value_or(true) || owner.restricted.value_or(true) ||
        !current(owner.source) || !current(child.source) ||
        !activeRibbonPopup(child.source))
      return false;
    return publish ? ribbonFollow.claim(parent, menu, now)
                   : ribbonFollow.follows(parent, menu, now);
  }
  zeph::SelectionInput<J> selection;
  struct DragObservation {
    Clock::time_point start{};
    unsigned moves{};
    bool captured{};
    HWND pressedLeaf{};
    POINT origin{};
    Clock::time_point crossing{};
    POINT last{};
    bool single{};
    std::optional<POINT> destination;
  } drag;
  struct FinderDrag {
    uint64_t id{}, gesture{}, version{}, geometry{}, track{};
    Clock::time_point deadline;
    windowdrop::Active active;
    std::future<windowdrop::Selection> selection;
    bool offered{}, identified{}, preparing{}, released{};
  };
  std::optional<FinderDrag> finderDrag;
  bool canDragToFinder(const Live &l) const {
    return acceptsWindowDrop(zeph::FileSend) &&
           !l.restricted.value_or(true) && !l.source.menu &&
           windowdrop::explorer(l.source.window) &&
           options.allowsFusionWindow(l.source, catalog.apps, rules);
  }
  void forgetFinderDrag() {
    if (finderDrag)
      *finderDrag->active = false;
    finderDrag.reset();
  }
  void beginFinderDrag(Live &l, uint64_t gesture) {
    if (!gesture || !canDragToFinder(l) || !focusedExecutable(L"explorer.exe"))
      return;
    forgetFinderDrag();
    auto active = std::make_shared<std::atomic_bool>(true);
    // Shell and UIA need their own apartment. Start setup with the press,
    // before Explorer enters the modal OLE loop for the first drag event.
    // Until a real drag crosses the threshold the result stays on this PC.
    finderDrag.emplace(FinderDrag{l.id, gesture, gate.version(), l.geometry, l.track,
        Clock::now() + 90s, active,
        windowdrop::selection(l.source.window, l.source.pid, drag.origin, active)});
  }
  void tickFinderDrag() {
    if (!finderDrag)
      return;
    auto &d = *finderDrag;
    auto it = live.find(d.id);
    if (!gate.accepts(d.version) || it == live.end() || it->second.track != d.track ||
        it->second.geometry != d.geometry || !canDragToFinder(it->second) ||
        Clock::now() > d.deadline)
      return forgetFinderDrag();
    if (d.released) {
      // A quick release may beat Shell. It cannot hold the remote button
      // or initiate a copy. Keep only the already-started selection query.
      if (!buttons.empty() || inputSource || GetForegroundWindow() != it->second.source.window)
        return forgetFinderDrag();
    } else if (inputSource != d.id || !focused() || !buttons.matches({d.id, 0, d.gesture}))
      return forgetFinderDrag();
    if (d.offered)
      return;
    if ((!d.released && drag.crossing == Clock::time_point{}) || !d.selection.valid())
      return;
    const bool ready = d.selection.wait_for(0s) == std::future_status::ready;
    if (!ready && (d.released || d.preparing || Clock::now() - drag.crossing < 45ms))
      return;
    auto offer = message(L"finderOffer");
    num(offer, L"id", d.id);
    num(offer, L"gesture", d.gesture);
    num(offer, L"inputVersion", d.version);
    num(offer, L"geometry", d.geometry);
    num(offer, L"track", d.track);
    if (!ready) {
      // A slow shell extension can delay enumeration. This notification
      // lets the source show progress, but cannot redeem a file.
      str(offer, L"problem", L"preparing");
      d.preparing = true;
      return send(offer);
    }
    JsonArray items;
    bool outsideGrant = false;
    try {
      size_t bytes{};
      auto picked = d.selection.get();
      if (picked.ambiguous)
        offer.Insert(L"unclearItem", JsonValue::CreateBooleanValue(true));
      for (const auto &path : picked.files) {
        auto key = grantedFileName(exchangeFolder, fileLocations, path.native());
        auto attrs = GetFileAttributesW(path.c_str());
        d.identified = true;
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
            key.empty() || !zp_file_valid(key.c_str()) || (bytes += key.size()) > 12000) {
          outsideGrant = true;
          break;
        }
        J row;
        str(row, L"path", to_hstring(key));
        row.Insert(L"folder", JsonValue::CreateBooleanValue(bool(attrs & FILE_ATTRIBUTE_DIRECTORY)));
        items.Append(row);
      }
    } catch (...) {
      items.Clear();
    }
    if (outsideGrant || !items.Size())
      str(offer, L"problem", outsideGrant ? L"scope" : L"selection");
    else
      offer.Insert(L"items", items);
    d.offered = true;
    d.deadline = Clock::now() + 90s;
    send(offer);
    if (d.released)
      forgetFinderDrag();
  }
  struct Launch {
    uint64_t operation;
    std::wstring app;
    std::set<uint64_t> existing;
    Clock::time_point deadline;
  };
  std::vector<Launch> launches;
  AdminRequest adminRequest;
  uint64_t adminOperation{};
  bool adminSession() const {
    return fusion && !retained && !transferView && canElevateHuman() &&
           zeph::granted(rights, zeph::Input | zeph::Launch | zeph::Fusion);
  }
  void tickAdminLaunch() {
    if (!adminRequest)
      return;
    const auto result = adminRequest->load();
    if (result == AdminResult::Waiting)
      return;
    adminRequest.reset();
    auto ack = message(L"ack");
    num(ack, L"op", adminOperation);
    str(ack, L"action", L"launchAdmin");
    ack.Insert(L"ok", JsonValue::CreateBooleanValue(result == AdminResult::Submitted));
    if (result != AdminResult::Submitted)
      str(ack, L"reason", result == AdminResult::Cancelled ? L"cancelled" :
          result == AdminResult::Unsupported ? L"unsupported" : L"failed");
    send(ack);
  }
  Clock::time_point scan{};
  zeph::WindowChange windowChange;
  void sendPairing(const std::string &body) {
    if (approved || body.empty() || !peer.send(body))
      throw std::runtime_error("pairing delivery failed");
  }
  void send(J j) {
    num(j, L"revision", ++revision);
    num(j, L"epoch", epoch);
    auto body = to_string(j.Stringify());
    if (!peer.send(body)) {
      std::cerr << "control delivery failed kind="
                << to_string(j.GetNamedString(L"type", L"unknown"))
                << " bytes=" << body.size() << " revision=" << revision << "\n";
      throw std::runtime_error("control delivery failed");
    }
  }
  bool focused() const {
    DWORD pid{};
    return focus && focusPid != GetCurrentProcessId() && !destroyed.contains(focus) &&
           GetWindowThreadProcessId(focus, &pid) && focusPid == pid &&
           GetForegroundWindow() == focus && IsWindowEnabled(focus) &&
           IsWindowVisible(focus) && !IsIconic(focus);
  }
  void arm(uint64_t id, HWND h) {
    inputSource = id;
    focus = h;
    focusPid = 0;
    if (h)
      GetWindowThreadProcessId(h, &focusPid);
  }
  void release(const char *reason, bool leftForeground = false) {
    forgetFinderDrag();
    paste = {};
    selection.forget();
    ribbonTap = {};
    if (inputSource || !keys.empty() || !buttons.empty())
      zeph::hostTrace(std::cout, "release=", reason, " source=", inputSource,
                      " keys=", keys.size(), " buttons=", buttons.size());
    const auto it = live.find(inputSource);
    const bool cleanup = leftForeground && fusion && it != live.end() &&
                         (ribbonFollow.owner == surface(it->second) ||
                          ribbonFollow.menu == surface(it->second));
    const auto pressed = buttons;
    bool mouseReleased = false;
    buttons.reset([&](unsigned which) {
      if (button(false, which) && cleanup && keys.empty() && !drag.moves &&
          !which && pressed.size() == 1)
        mouseReleased = true;
    });
    drag = {};
    const bool modifiersReleased = releasePointerKeys();
    if (mouseReleased && modifiersReleased)
      released = {surface(it->second), GetTickCount64(), pressed};
    // A shortcut can transfer focus to a dialog before its key-ups arrive.
    // Remember only successful native releases on this exact surface.
    const auto priorMenu = std::exchange(dismissal, {});
    const bool dismissed = keys.size() == 1 && keys.contains(VK_ESCAPE) &&
                           it != live.end() && priorMenu.matches(surface(it->second));
    const bool recordKeys = (leftForeground || dismissed) && fusion && it != live.end() &&
                            modifiersReleased && pressed.empty() && !keys.empty();
    if (recordKeys)
      released = {dismissed ? priorMenu.keyboard : surface(it->second), GetTickCount64(), {}};
    for (auto key : keys)
      if (keyEvent(key, false) && recordKeys && key > 0 && key < 255)
        released.keys.set(key);
    keys.clear();
    arm(0, nullptr);
  }
  bool releaseLostFocus() {
    if (!focus || focused())
      return false;
    release(destroyed.contains(focus) ? "target-destroyed" : "foreground-lost",
            true);
    return true;
  }
  void stopTrack(Live &l) {
    // A desktop click owns the monitor's stream. Its target HWND also
    // appears in the unpublished window directory on every refresh.
    if (inputSource == l.id && !releaseLostFocus())
      release("source-stopped");
    if (ribbonFollow.owner.source == l.id || ribbonFollow.menu.source == l.id)
      ribbonFollow = {};
    if (l.track) {
      if (detail)
        detail->forget(l.track);
      peer.remove(l.track);
      zp_remove(state.get(), l.id);
    }
    l.track = 0;
    l.interest = 2;
    l.configuredHz = 0;
    l.configuredBackground = l.configureDue = false;
    l.avc = l.videoConfirmed = false;
    l.codec = zeph::VideoCodec::VP8;
    l.format = Capture::Format::SDR;
    l.videoDeadline = {};
    l.operated = {};
    l.responsiveUntil = {};
    l.inputToFrame = -1;
    l.nextPush = {};
    l.pacing = {};
    l.sendDelay = {};
    l.sendWindow = {};
    l.cadence = {};
    l.scrolling = {};
    l.reduced = false;
    l.localTail = false;
    l.delayReports = 0;
    // The outline belongs to the same window grid, not its encoder. Keep it
    // during same-size rebinds until a new BGRA readback can replace it.
    l.target = 0;
    l.captures = l.pushed = l.repeated = 0;
    l.observingStill = false;
    l.activity = {};
    l.capture.reset();
    l.presented = false;
    l.holdPictureUntil = {};
  }
  void reset(bool switchingView = false, bool keepSystemSound = false) {
    windowChange = {};
    lastPointer = {};
    pollPointer = {};
    resetAudio(keepSystemSound);
    forgetDrop();
#ifdef ZP_WINDOWS_QUICK
    forgetTray();
#endif
    automation.cancel();
    release("reset");
    released = {};
    ribbonFollow = {};
    // Briefly retain only the window identity on a direct trip to the
    // desktop. No frame pools, sessions, tracks or textures survive reset.
    unsigned saved = 0;
    auto expiry = Clock::now() + 10s;
    for (auto &[id, l] : live) {
      if (!switchingView || !fusion)
        l.previous.reset();
      if (switchingView && !fusion && saved < 16 && l.presented && l.capture &&
          !l.source.menu && current(l.source)) {
        l.previous = l.capture->windowRef();
        l.previousUntil = expiry;
        if (l.previous)
          ++saved;
      }
      stopTrack(l);
      l.cornerInsets.clear();
      l.blankPopup = false;
    }
    if (!switchingView)
      captureContext.clear();
    epoch = zp_reset(state.get(), approved);
    launches.clear();
    cache.clear();
    publishedApps.clear();
    iconBudget = {};
    backgroundCursor = 0;
    nextBackgroundStart = {};
    dirty = true;
  }
#ifdef ZP_WINDOWS_QUICK
  bool mayCheckWindows() const {
    return workspace && approved && linked && linkedGrant.personal() && !watch &&
           !retained && !agentSession && !background && !transferView &&
           !gate.explicitPause() && (rights & zeph::Input);
  }
  void finishCheck() {
    if (!checkup)
      return;
    if (checkEpoch != epoch || !mayCheckWindows()) {
      checkup.reset();
      return;
    }
    if (const auto bits = checkup->load()) {
      auto j = message(L"connectionCheck");
      num(j, L"request", checkTicket);
      num(j, L"states", bits);
      send(j);
      checkup.reset();
    }
  }
  bool mayUseTray() const {
    return approved && linked && linkedGrant.personal() && !retained && !watch &&
           !agentSession && !background && !transferView && !gate.explicitPause() &&
           zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion);
  }
  void forgetTray() {
    tray.reset();
    trayState.clear();
    trayUntil = trayCheck = {};
  }
  void tickTray() {
    const auto now = Clock::now();
    if (trayUntil == Clock::time_point{})
      return;
    if (!mayUseTray()) {
      forgetTray();
      return;
    }
    if (now < trayCheck)
      return;
    trayCheck = now + 75ms;
    if (now < trayUntil) {
      auto excluded = rules;
      excluded.insert(options.hide.begin(), options.hide.end());
      excluded.insert(options.noLaunch.begin(), options.noLaunch.end());
      if (!excluded.empty()) {
        for (const auto &[_, app] : catalog.apps)
          if (blocked(app, rules) || !options.allowsView(app) || app.listedIn(options.noLaunch))
            excluded.insert(lower(app.exe));
      }
      TrayMirror::Snapshot snapshot;
      if (tray.poll(gate.accepts(gate.version()), excluded, snapshot)) {
        trayState = std::move(snapshot.items);
        if (!snapshot.requested.empty()) {
          auto j = message(L"trayResult");
          str(j, L"key", snapshot.requested);
          j.Insert(L"opened", JsonValue::CreateBooleanValue(snapshot.opened));
          send(j);
          if (snapshot.opened)
            scan = {};
        }
      }
    }
    // Do not put a catalog of uncompressed icons in front of input or file
    // feedback. Publish small diffs while the menu is being viewed.
    if (peer.controlBuffered() > 24576)
      return;
    JsonArray rows;
    for (auto it = tray.published.begin(); it != tray.published.end();) {
      if (trayState.contains(it->first)) {
        ++it;
        continue;
      }
      J row;
      str(row, L"key", it->first);
      row.Insert(L"remove", JsonValue::CreateBooleanValue(true));
      rows.Append(row);
      it = tray.published.erase(it);
    }
    int icons{};
    for (const auto &[id, icon] : trayState) {
      auto old = tray.published.find(id);
      if (old != tray.published.end() && old->second == icon)
        continue;
      J row;
      str(row, L"key", id);
      str(row, L"label", icon.label);
      str(row, L"icon", icon.pixels);
      row.Insert(L"fallback", JsonValue::CreateBooleanValue(icon.fallback));
      rows.Append(row);
      tray.published[id] = icon;
      if (++icons == (peer.localNetwork() ? 2 : 1))
        break;
    }
    if (rows.Size()) {
      auto group = message(L"tray");
      group.Insert(L"rows", rows);
      send(group);
    } else if (now >= trayUntil) {
      // Keep the last published map so a reopened menu only needs the delta.
      trayUntil = {};
    }
  }
#endif
  static void versionFields(J &j) {
    str(j, L"build", to_hstring(zeph::buildId()));
    num(j, L"protoMin", zeph::protocolMin);
    num(j, L"protoMax", zeph::protocolMax);
  }
  void stateFields(J &j) {
    versionFields(j);
#ifdef ZP_WINDOWS_QUICK
    if (mayCheckWindows())
      num(j, L"checkVersion", 1);
    if (mayUseTray())
      num(j, L"trayVersion", 1);
#endif
    num(j, L"pointerVersion", separatePointer ? 1 : 0);
    num(j, L"desktopShortcutVersion", 1);
    num(j, L"protocol", 2);
    num(j, L"mediaVersion", 2);
    num(j, L"pictureVersion", 1);
    num(j, L"delayVersion", 1);
    num(j, L"windowPictureVersion", 1);
    if (personalDisplay()) {
#ifdef ZP_WINDOWS_QUICK
      if (workspace->unified) {
        num(j, L"releaseVersion", 1);
        num(j, L"releaseDownloadVersion", 1);
      }
#endif
      // The local preference grants no rights. It can only narrow an
      // already approved personal session. Always allow turning it off.
      if (workspace->allowPrivacy.load() || privacy.active())
        num(j, L"privacyVersion", 1);
      else
        j.Insert(L"privacyBlocked", JsonValue::CreateBooleanValue(true));
      j.Insert(L"privacyOn", JsonValue::CreateBooleanValue(privacy.active()));
      if (privacy.active())
        j.Insert(L"privacyShortcut", JsonValue::CreateBooleanValue(privacy.shortcutAvailable()));
      if (canMatchDesktop()) {
        num(j, L"desktopMatchVersion", 1);
        j.Insert(L"desktopMatched", JsonValue::CreateBooleanValue(
            layout.desktopMode() && layout.matchedDisplay()));
        j.Insert(L"desktopRestorePending", JsonValue::CreateBooleanValue(
            layout.desktopMode() && !layout.matchedDisplay()));
      }
    }
    soundFields(j);
    // A closed desktop keeps files and port listeners only. Independent
    // background-Agent access still needs its own explicit command/grant.
    num(j, L"rights",
        transferView
            ? rights & (zeph::Desktop | zeph::fileRights | zeph::Forward)
            : rights);
    j.Insert(L"supportsTransferView", JsonValue::CreateBooleanValue(true));
    j.Insert(L"transferView", JsonValue::CreateBooleanValue(transferView));
    j.Insert(L"writeback", JsonValue::CreateBooleanValue(allowWriteback));
    num(j, L"fileVersion", 7);
    if (temporaryDocuments && files && files->active())
      num(j, L"documentPolicy", 1);
    if (acceptsWindowDrop()) {
      num(j, L"windowDrop", 1);
      j.Insert(L"sendHere", JsonValue::CreateBooleanValue(true));
    }
    num(j, L"clipboardVersion", 3);
    j.Insert(L"recycle", JsonValue::CreateBooleanValue(allowRecycle));
    j.Insert(L"filePaste", JsonValue::CreateBooleanValue(pasteAvailable()));
    j.Insert(L"selectedFolder", JsonValue::CreateBooleanValue(sharedFolder));
    if (files && !files->locations().empty()) {
      JsonArray places;
      for (const auto &id : files->locations())
        places.Append(JsonValue::CreateStringValue(to_hstring(id)));
      j.Insert(L"fileRoots", places);
    }
    j.Insert(L"openDocuments",
             JsonValue::CreateBooleanValue(!transferView && allowDocuments &&
                                           (rights & zeph::FileReceive)));
    num(j, L"inputVersion", gate.version());
    if (focusProtocol && !agentSession && !watch && (rights & zeph::Input) &&
        !background && !transferView && !preview) {
      num(j, L"focusVersion", 1);
      j.Insert(L"canRetake", JsonValue::CreateBooleanValue(gate.canRetake()));
    }
    // A reset or a temporary file-only view can hide both pause edges.
    // This hint only asks a viewer to select; the host enforces it below.
    if (desktopSelection.needsSelection() && !background && !transferView &&
        (rights & zeph::Input))
      j.Insert(L"selectionRequired", JsonValue::CreateBooleanValue(true));
    j.Insert(L"paused", JsonValue::CreateBooleanValue(gate.paused()));
    j.Insert(L"manual", JsonValue::CreateBooleanValue(gate.explicitPause()));
    j.Insert(L"linkPaused",
             JsonValue::CreateBooleanValue(gate.waitingForLink()));
    j.Insert(L"preview", JsonValue::CreateBooleanValue(preview));
    j.Insert(L"background", JsonValue::CreateBooleanValue(background));
    j.Insert(L"allScreens", JsonValue::CreateBooleanValue(allScreens));
    j.Insert(L"layout", JsonValue::CreateBooleanValue(layout.active()));
    j.Insert(L"panelExcluded", JsonValue::CreateBooleanValue(panel.excluded()));
    j.Insert(L"localRestore", JsonValue::CreateBooleanValue(localRestore));
    str(j, L"layoutDisplay", layout.display());
    if (rights & zeph::Layout) {
      j.Insert(L"layoutMatched", JsonValue::CreateBooleanValue(layout.matchedDisplay()));
      const bool displayChange = layout.changing() && !layoutCommand.source;
      if (displayChange)
        str(j, L"layoutState", layoutCommand.prepare ? L"preparing" : L"restoring");
      else if (layout.returnPending())
        str(j, L"layoutState", L"pending");
      if (layout.returnPending() || displayChange)
        num(j, L"layoutRemaining", layout.remaining());
      if (lastLayoutMs)
        num(j, L"layoutMs", lastLayoutMs);
    }
    str(j, L"display", display);
  }
  bool unchangedFocus(uint64_t now) const {
    const auto &saved = focusHold;
    if (!saved.lease.matches(gate, now) || !focusProtocol || !approved ||
        background || transferView || watch || agentSession || preview ||
        !(rights & zeph::Input) || automation.writing() ||
        saved.epoch != epoch || !saved.window || destroyed.contains(saved.window) ||
        destroyed.contains(saved.child) || GetForegroundWindow() != saved.window ||
        !IsWindowVisible(saved.window) || !IsWindowEnabled(saved.window) ||
        IsIconic(saved.window) || !interactiveDesktop())
      return false;
    DWORD pid{};
    GUITHREADINFO info{sizeof(info)};
    if (!GetWindowThreadProcessId(saved.window, &pid) || pid != saved.pid ||
        !GetGUIThreadInfo(0, &info) || info.hwndActive != saved.window ||
        !info.hwndFocus || info.hwndFocus != saved.child ||
        info.hwndMenuOwner || info.hwndMoveSize || info.hwndCapture)
      return false;
    auto it = live.find(saved.id);
    if (it == live.end())
      return false;
    const auto &l = it->second;
    return l.track && saved.track == l.track && saved.geometry == l.geometry &&
           l.presented && l.interest && !isInputRestricted(l) &&
           (!l.source.window || (l.source.window == saved.window && current(l.source)));
  }
  void observeHandoff() {
    const auto now = GetTickCount64();
    if (focusHold.window && !unchangedFocus(now))
      focusHold = {};
    if (focusProtocol && gate.waitingForLink() && !desktopSelection.needsSelection() &&
        inputSource && keys.empty() && buttons.empty() && !pointerKeys.any() && focused()) {
      auto it = live.find(inputSource);
      GUITHREADINFO info{sizeof(info)};
      if (it != live.end() && GetGUIThreadInfo(0, &info)) {
        focusHold = {{}, focus, info.hwndFocus, focusPid, epoch, inputSource,
                     it->second.track, it->second.geometry};
        if (!focusHold.lease.begin(gate, now) || !unchangedFocus(now))
          focusHold = {};
      }
    }
    if (gate.paused() && (rights & zeph::Input) && !agentSession &&
        !background && !transferView)
      desktopSelection.handoff();
  }
  void updateAccess(const char *cause = "local-priority") {
    if (!approved)
      return;
    // Sample before tick can release a hold. A generation change by itself
    // (for example, resizing or switching view) is not a local takeover.
    observeHandoff();
    gate.tick(GetTickCount64());
    if (lastVersion == gate.version())
      return;
    release(gate.waitingForLink() ? "link-stalled" : cause);
    released = {};
    ribbonFollow = {};
    launches.clear();
    if (automation.writing())
      automation.cancel();
    panel.update();
    lastVersion = gate.version();
    auto state = message(L"access");
    if (!gate.paused() && focusHold.window) {
      if (unchangedFocus(GetTickCount64()) && panel.pollActivity() &&
          unchangedFocus(GetTickCount64())) {
        arm(focusHold.id, focusHold.window);
        if (focused()) {
          desktopSelection.accepted(L"activate");
          auto &l = live.at(focusHold.id);
          // A confirmed still suppresses ordinary video, even the requested
          // repeat. Re-open this one publication only after focus is verified.
          if (detail)
            detail->refresh(l.track);
          l.localTail = false;
          l.cadence = {};
          l.repeat = {};
          num(state, L"resumeSource", l.id);
          num(state, L"resumeTrack", l.track);
          num(state, L"resumeGeometry", l.geometry);
        }
      }
      focusHold = {};
    }
    stateFields(state);
    send(state);
    zeph::hostTrace(std::cout, "input-version=", lastVersion, " paused=", gate.paused(),
                    " manual=", gate.explicitPause(), " link=", gate.waitingForLink(),
                    " activity=", panel.activitySource());
  }
  void pollLink() {
    if (!approved || !pulse.enabled())
      return;
    if (auto token = pulse.poll(gate, GetTickCount64())) {
      if (token - pulse.confirmed() > 1)
        peer.noteDelayedControl();
      updateAccess();
      auto request = message(L"pulse");
      num(request, L"token", token);
      num(request, L"confirmed", pulse.confirmed());
      num(request, L"timeoutMs", pulse.timeoutMs());
      num(request, L"sendGapMs", pulse.sendGapMs());
      timing.endProbe(request, pulse.sendGapMs());
      send(request);
    }
  }
  bool canElevateHuman() const {
    auto *b = zeph::bridge::activeClient();
    return b && b->connected() && approved && !watch && !agentSession &&
           !background && !preview && linked && linkedGrant.personal() &&
           (rights & zeph::Input) != 0;
  }
  bool isInputRestricted(const Live &l) const {
    return l.restricted.value_or(false) && !canElevateHuman();
  }
  void updateElevationHook() const {
    elevatedControlActive.store(canElevateHuman(), std::memory_order_relaxed);
  }
  std::set<std::wstring> readRules() { return fileset(ruleFile); }
  static std::set<std::wstring> fileset(const std::filesystem::path &file) {
    std::set<std::wstring> r;
    std::ifstream f(file, std::ios::binary);
    if (!f && std::filesystem::exists(file))
      throw std::runtime_error("cannot read access rules");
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
  static void describeOutline(J &row, const Live &l) {
    if (l.format == Capture::Format::PQ10 || !l.source.window)
      return;
    if (l.blankPopup) {
      row.Insert(L"blankPopup", JsonValue::CreateBooleanValue(true));
      return;
    }
    if (!l.cornerInsets.empty())
      str(row, l.cornerInsets.front() == '!' ? L"frameInsets" : L"cornerInsets",
          to_hstring(l.cornerInsets));
    else if (isPopupSurface(l.source) && l.track && !l.captures)
      row.Insert(L"outlinePending", JsonValue::CreateBooleanValue(true));
  }
  // Metadata and frames travel on different channels. Forward only this
  // window's measured outline, without re-enumerating the whole desktop.
  void publishOutline(const Live &l) {
    auto found = cache.find(L"s" + std::to_wstring(l.id));
    if (found == cache.end() || found->second.empty())
      return;
    auto row = J::Parse(hstring(found->second));
    if (number(row, L"epoch") != epoch || number(row, L"track") != l.track ||
        number(row, L"geometry") != l.geometry || number(row, L"id") != l.id)
      return;
    for (auto key : {L"cornerInsets", L"frameInsets", L"outlinePending", L"blankPopup"})
      if (row.HasKey(key))
        row.Remove(key);
    describeOutline(row, l);
    auto wire = std::wstring(row.Stringify());
    if (found->second != wire) {
      send(row);
      found->second = std::move(wire);
    }
  }
  void delta(const std::wstring &key, J j, std::set<std::wstring> &seen) {
    seen.insert(key);
    auto wire = std::wstring(j.Stringify());
    if (cache[key] != wire) {
      send(j);
      cache[key] = std::move(wire);
    }
  }
  // A non-PM-aware HWND reports its application's logical DPI. Migration,
  // capture and input all need the actual pixel grid of the current output.
  static void applyWindowDpi(std::vector<Source> &rows, const std::vector<Source> &screens) {
    for (auto &window : rows) {
      if (GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window.window)) ==
          DPI_AWARENESS_PER_MONITOR_AWARE)
        continue;
      for (const auto &screen : screens)
        if (screen.display == window.display) {
          window.dpi = screen.dpi;
          break;
        }
    }
  }
  std::vector<Source> currentScreens() {
    auto screens = displays();
    if (screens.empty()) {
      // Display topology can be empty between unplug and promotion of the
      // remaining virtual monitor. Never publish or inject into a stale grid.
      if (!display.empty() || !live.empty()) {
        privacy.stop();
        display.clear();
        gate.invalidate();
        reset(false, true);
        live.clear();
      }
      colorProfiles.clear();
      destroyed.clear();
      scan = Clock::now() + 200ms;
      return screens;
    }
    // The same HMONITOR can represent a different output after a mode
    // switch. Drop old DXGI results before planning the first video frame.
    std::erase_if(colorProfiles, [&](const auto &item) {
      const auto &sample = item.second;
      return std::none_of(screens.begin(), screens.end(), [&](const auto &s) {
        return s.monitor == item.first && (sample.display.empty() ||
            (sample.display == s.display && EqualRect(&sample.rect, &s.rect) &&
             sample.primary == s.primary && sample.dpi == s.dpi));
      });
    });
    if (std::none_of(screens.begin(), screens.end(),
                     [&](auto &s) { return s.display == display; })) {
      display = screens.front().display;
      reset(false, true);
    }
    return screens;
  }
  void refresh() {
    // A display transaction can change the same window several times.
    // Publish only the settled geometry. finishLayoutChange forces a fresh
    // catalog before capture resumes, including on failure or rollback.
    if (!approved || layout.changing())
      return;
    timing.completed("before-refresh");
    // A plain desktop needs only monitors to start. Never resolve windows
    // against incomplete Shell identities, including for an early switch.
    const bool needWindows =
        fusion || (rights & zeph::Inspect) || (layout.active() && !layout.desktopMode());
    const bool haveApps = catalog.prepare(needWindows, rights & zeph::Fusion);
    if (dirty)
      timing.catalogStart(fusion, needWindows, haveApps);
    timing.completed("app-list");
    updateAutomationPolicy();
    auto fresh = readRules();
    if (fresh != rules)
      rules = std::move(fresh);
    auto screens = currentScreens();
    if (screens.empty())
      return;
    auto &apps = catalog.apps;
    auto &appIcons = catalog.icons;
    // Don't walk every top-level HWND five times a second for a session
    // which has only ever shown monitors. After switching from fusion,
    // keep tracking destruction and aliases for already known windows.
    const bool trackWindows = needWindows || std::any_of(
        live.begin(), live.end(), [](const auto &entry) {
          return entry.second.source.window != nullptr;
        });
    auto rows = haveApps && trackWindows ? windows(apps, rules, appIcons.get())
                                         : std::vector<Source>{};
    if (!documentEdits.empty())
      for (auto &edit : documentEdits)
        for (const auto &row : rows) edit.observe(row);
    applyWindowDpi(rows, screens);
    if (appIcons)
      appIcons->collect(apps);
    timing.completed("catalog");
    if (layout.active()) {
      auto excluded = returnedLocally;
      for (auto &[id, a] : apps)
        if (blocked(a, rules) || !options.allowsView(a))
          excluded.insert(id);
      if (layout.follow(
              rows, screens, excluded,
              fusion && !localRestore && zeph::granted(rights, zeph::Layout) &&
                  !gate.paused() && buttons.empty() && keys.empty())) {
        release("layout-change");
        automation.cancel();
        panel.status(layout.movedApps());
        gate.invalidate();
        screens = currentScreens();
        if (screens.empty())
          return;
        updateAccess();
        rows = windows(apps, rules, appIcons.get());
        applyWindowDpi(rows, screens);
      }
    }
    panel.status(layout.movedApps());
#ifdef ZP_WINDOWS_QUICK
    const bool shareRanks = linked && linkedGrant.personal() && !retained && !watch &&
                            !agentSession && !background && !transferView &&
                            zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion);
    if (shareRanks && fusion) {
      startMenu.poll();
      const auto foreground = GetForegroundWindow();
      for (const auto &s : rows) {
        if (!s.window || s.menu || s.window != foreground)
          continue;
        if (auto a = apps.find(s.app); a != apps.end() && !blocked(a->second, rules) &&
            options.allowsView(a->second) && options.allowsLaunch(a->second))
          startMenu.foreground(s.app);
        break;
      }
    }
#endif
    rows.insert(rows.end(), screens.begin(), screens.end());
    std::set<uint64_t> alive;
    for (auto &s : rows) {
      auto it = std::find_if(live.begin(), live.end(), [&](auto &kv) {
        auto &old = kv.second.source;
        return old.window == s.window && old.monitor == s.monitor &&
               old.pid == s.pid && old.app == s.app &&
               old.systemDialog == s.systemDialog &&
               !destroyed.contains(s.window);
      });
      if (it == live.end()) {
        uint64_t id = ++serial;
        it = live.try_emplace(id).first;
        it->second.id = id;
      }
      auto &l = it->second;
      alive.insert(l.id);
      const bool sameTarget = sameWindowTarget(l.source, s);
      if (!sameWindowIdentity(l.source, s))
        l.holdPictureUntil = {};
      if (!sameWindowGrid(l.source, s)) {
        l.cornerInsets.clear();
        l.blankPopup = false;
      }
      if (l.previous &&
          (!sameTarget || Clock::now() >= l.previousUntil || !current(s)))
        l.previous.reset();
      if (!EqualRect(&s.rect, &l.source.rect) || l.source.dpi != s.dpi ||
          l.source.display != s.display) {
        l.retry = {};
        // Driver refusal at one size or on one display says nothing about
        // the next encoder configuration. A position-only move keeps it.
        if (!sameWindowGrid(l.source, s)) {
          l.hardwareRetried = l.softwareFallback = l.avcRejected = false;
          if (s.display != l.source.display)
            l.colorFailed = false;
        }
        ++l.geometry;
        if (l.track && l.capture && sameWindowGrid(l.source, s) &&
            zp_reposition(state.get(), epoch, l.id, l.track, l.geometry)) {
          if (inputSource == l.id)
            release("source-repositioned");
          l.cadence = {};
        } else if (l.track) {
          const bool keep = l.presented && !s.menu && !s.systemDialog &&
                            sameWindowIdentity(l.source, s) && current(s);
          if (sameTarget && l.capture && l.presented && !s.menu && current(s)) {
            l.previous = l.capture->windowRef();
            l.previousUntil = Clock::now() + 1s;
          }
          stopTrack(l);
          if (keep)
            l.holdPictureUntil = Clock::now() + 1s;
        }
      }
      l.source = std::move(s);
    }
    if (focus && destroyed.contains(focus))
      releaseLostFocus();
    timing.completed("remap");
    destroyed.clear();
    for (auto it = live.begin(); it != live.end();) {
      if (!alive.contains(it->first)) {
        stopTrack(it->second);
        it = live.erase(it);
      } else
        ++it;
    }
    if (dirty) {
      updateElevationHook();
      auto j = message(L"reset");
      num(j, L"epoch", epoch);
      str(j, L"device", device);
      {
        DWORD n = 0;
        GetComputerNameExW(ComputerNamePhysicalDnsHostname, nullptr, &n);
        std::wstring hostName;
        if (n > 1 && n <= 128) {
          hostName.resize(n);
          if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, hostName.data(), &n) && n > 0)
            hostName.resize(n);
          else
            hostName.clear();
        }
        if (hostName.empty()) {
          wchar_t fallback[MAX_COMPUTERNAME_LENGTH + 1]{};
          DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
          if (GetComputerNameW(fallback, &len) && len > 0)
            hostName.assign(fallback, len);
        }
        if (!hostName.empty())
          str(j, L"hostName", hostName);
      }
      if (!returningToDesktop.empty()) {
        str(j, L"desktopReturn", returningToDesktop);
        returningToDesktop.clear();
      }
      j.Insert(L"remembered", JsonValue::CreateBooleanValue(linked));
      j.Insert(L"retained", JsonValue::CreateBooleanValue(retained));
      j.Insert(L"quickEntry", JsonValue::CreateBooleanValue(fastEntry));
      j.Insert(L"viewOnly", JsonValue::CreateBooleanValue(watch));
      if (agentSession)
        j.Insert(L"agentSession", JsonValue::CreateBooleanValue(true));
      if (linked) {
        num(j, L"trustDays", linkedGrant.days);
        num(j, L"trustScope", linkedGrant.rights);
        if (linkedGrant.personal())
          j.Insert(L"personal", JsonValue::CreateBooleanValue(true));
        if (!routeProof.empty())
          str(j, L"routeProof", to_hstring(routeProof));
      }
      if (workspace && !account) {
        const auto address = Workspace::localEndpoint();
        if (!address.empty())
          str(j, L"hostEndpoint", address);
      }
      str(j, L"mode", fusion ? L"fusion" : L"desktop");
      stateFields(j);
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
    const auto artTime = Clock::now();
    const auto queued = peer.controlBuffered();
    iconBudget.begin(artTime, peer.localNetwork(), peer.streamRelay(), queued,
                     gate.waitingForLink());
    auto newRows = zeph::CatalogBudget::initialRows(peer.localNetwork(),
                                                   peer.streamRelay(), queued);
    unsigned sentApps{}, sentIcons{};
    std::set<std::wstring> running;
    for (const auto &[_, l] : live)
      if (l.source.window)
        running.insert(l.source.app);
    const bool allowAdmin = adminSession();
    auto publishApp = [&](const std::wstring &id, const App &a, bool open) {
      if (blocked(a, rules) || !options.allowsView(a))
        return;
      auto key = L"a" + id;
      // Stage the cold catalog across refreshes. Running windows and changes
      // to any previously published grant always go out on this refresh.
      if (!open && !cache.contains(key)) {
        if (!newRows)
          return;
        --newRows;
      }
      const bool launch = options.allowsLaunch(a);
      AppListing listing{a.name, launch, allowDocuments && launch && supportsDocument(a),
                         allowAdmin && launch && adminCandidate(a)};
#ifdef ZP_WINDOWS_QUICK
      if (shareRanks && launch) {
        listing.pin = startMenu.pinned(a);
        listing.recent = startMenu.recency(id);
        listing.frequent = startMenu.frequency(id);
      }
#endif
      seen.insert(key);
      // Avoid serializing the entire start menu (including base64 images)
      // on every window change. Re-evaluate permissions before this check.
      const auto previous = publishedApps.find(key);
      const bool same = previous != publishedApps.end() && previous->second == listing;
      auto &sentIcon = cache[key];
      if (same && sentIcon == a.icon)
        return;
      auto j = message(L"app");
      str(j, L"app", id);
      str(j, L"title", listing.title);
      if (listing.pin)
        num(j, L"startPin", listing.pin);
      if (listing.recent)
        num(j, L"startRecent", listing.recent);
      if (listing.frequent)
        num(j, L"startFrequent", listing.frequent);
      j.Insert(L"launchable", JsonValue::CreateBooleanValue(listing.launch));
      if (listing.admin)
        j.Insert(L"adminLaunch", JsonValue::CreateBooleanValue(true));
      j.Insert(L"documents", JsonValue::CreateBooleanValue(listing.documents));
      if (listing.documents) {
        const auto profile = documentProfile(a);
        if (!profile.empty())
          str(j, L"documentProfile", profile);
        if (profile == L"studio")
          j.Insert(L"solutionReview", JsonValue::CreateBooleanValue(true));
      }
      str(j, L"icon", L"");
      bool inlineIcon = false;
      bool iconSent = false;
      if (!a.icon.empty()) {
        bool available = iconBudget.take(artTime, open);
        if (available && separateArtwork) {
          J image;
          num(image, L"epoch", epoch);
          num(image, L"ticket", ++artworkTicket);
          str(image, L"app", id);
          str(image, L"icon", a.icon);
          const auto data = to_string(image.Stringify());
          auto result = peer.port(zeph::Stream::Artwork).send(
              {reinterpret_cast<const uint8_t *>(data.data()), data.size()});
          if (result == zeph::Delivery::Queued) {
            num(j, L"artwork", artworkTicket);
          } else if (result == zeph::Delivery::Busy)
            available = false;
          else
            separateArtwork = false;
        }
        if (available && !separateArtwork) {
          // Legacy peers: never concatenate several icons into a large
          // ordered control message in front of a heartbeat.
          available = peer.controlBuffered() < (peer.localNetwork() ? 64u : 12u) * 1024;
          if (available) {
            flush();
            inlineIcon = true;
            str(j, L"icon", a.icon);
          }
        }
        if (available) {
          iconSent = true;
          ++sentIcons;
        } else if (same)
          return; // Retry just the icon at the next permitted refresh.
      }
      batch.Append(j);
      if (iconSent)
        sentIcon = a.icon;
      else
        sentIcon.clear();
      publishedApps.insert_or_assign(key, std::move(listing));
      ++sentApps;
      if (inlineIcon || batch.Size() >= 12)
        flush();
    };
    if (fusion && !background) {
      for (const auto &id : running)
        if (auto app = apps.find(id); app != apps.end())
          publishApp(id, app->second, true);
      for (const auto &[id, a] : apps)
        if (!running.contains(id))
          publishApp(id, a, false);
    }
    flush();
    timing.catalog(sentApps, sentIcons, queued);
    auto codecs = planVideoTracks();
    timing.completed("planning");
    zeph::WindowStarts starts;
    const HWND foreground = GetForegroundWindow();
    bool deferred = false;
    for (auto &[id, l] : live) {
      auto &s = l.source;
      const bool shareable = s.window && (rights & zeph::Fusion) &&
                             options.allowsFusionWindow(s, apps, rules);
      const bool visible =
          s.window ? (fusion && shareable)
                   : ((!fusion || preview) && (rights & zeph::Desktop) &&
                      (allScreens || s.display == display));
      if (!s.window && (rights & (zeph::Desktop | zeph::Layout))) {
        auto j = message(L"display");
        str(j, L"display", s.display);
        num(j, L"x", s.rect.left);
        num(j, L"y", s.rect.top);
        num(j, L"width", s.rect.right - s.rect.left);
        num(j, L"height", s.rect.bottom - s.rect.top);
        num(j, L"dpi", s.dpi);
        j.Insert(L"primary", JsonValue::CreateBooleanValue(s.primary));
        describeScreen(j, s, screens.size() == 1);
        delta(L"d" + s.display, j, seen);
      }
      if (!visible || background) {
        l.cornerInsets.clear();
        l.blankPopup = false;
        if (background || fusion || !shareable)
          l.previous.reset();
        stopTrack(l);
        continue;
      }
      if (s.window && !l.restricted.has_value())
        l.restricted = zeph::uia::higherIntegrity(s.pid);
      if (!l.capture && l.interest && Clock::now() >= l.retry) {
        if (s.window && codecs.size() > 4 && !l.track) {
          const auto key = L"s" + std::to_wstring(id);
          const bool urgent = s.window == foreground || id == inputSource ||
                              s.menu || s.systemDialog || (s.owner && s.owner == foreground);
          const auto now = Clock::now();
          const bool hold = ((l.previous && now < l.previousUntil) ||
                             now < l.holdPictureUntil) && current(s);
          const auto action = starts.schedule(urgent, cache.contains(key), hold,
                                              peer.controlPending(), now);
          if (action != zeph::WindowStarts::Action::Start) {
            // The retired track can no longer receive input. Only the
            // already-authorized, still visible window may stay on the Mac
            // while we bind the next geometry. Never send a remove/re-add.
            if (action == zeph::WindowStarts::Action::KeepPicture)
              seen.insert(key);
            deferred = true;
            continue;
          }
        }
        try {
          auto previous = std::move(l.previous);
          if (previous && (Clock::now() >= l.previousUntil || !current(s)))
            previous.reset();
          if (!l.track) {
            l.codec = codecs.contains(id) ? codecs.at(id) : zeph::VideoCodec::VP8;
            l.avc = zeph::hardwareVideo(l.codec);
          }
          l.format = captureFormat(l);
          try {
            l.capture = Capture::start(s.window, s.monitor, !separatePointer,
                captureContext, std::move(previous), l.format, l.display.white);
          } catch (...) {
            if (l.format == Capture::Format::SDR)
              throw;
            l.colorFailed = true;
            if (l.track && l.codec == zeph::VideoCodec::Hevc10) {
              useSoftware(l);
              continue;
            }
            l.format = Capture::Format::SDR;
            if (l.codec == zeph::VideoCodec::Hevc10) {
              l.softwareFallback = true;
              l.codec = zeph::VideoCodec::VP8;
              l.avc = false;
            }
            l.capture = Capture::start(s.window, s.monitor, !separatePointer, captureContext);
          }
          if (!l.track) {
            l.track = zp_bind(state.get(), id, l.geometry);
            bool published = peer.publish(l.track, l.codec, bool(rights & zeph::Input));
            if (!published && l.codec == zeph::VideoCodec::HardwareAvc &&
                codecChoice == zeph::CodecChoice::Automatic && decoderHevc &&
                zeph::videoCapabilities().hevc) {
              l.avcRejected = true;
              l.codec = zeph::VideoCodec::Hevc;
              published = peer.publish(l.track, l.codec, bool(rights & zeph::Input));
            }
            if (!published) {
              if (l.codec == zeph::VideoCodec::VP8)
                throw std::runtime_error("video track");
              l.avc = false;
              l.softwareFallback = true;
              l.codec = zeph::VideoCodec::VP8;
              if (l.format == Capture::Format::PQ10) {
                l.format = Capture::Format::ToneMap;
                l.capture = Capture::start(s.window, s.monitor, !separatePointer,
                    captureContext, Capture::WindowRef{}, l.format, l.display.white);
              }
              if (!peer.publish(l.track, l.codec, bool(rights & zeph::Input)))
                throw std::runtime_error("video fallback");
            }
          }
          l.holdPictureUntil = {};
          l.lastFrame = Clock::now();
          l.started = l.lastFrame;
          l.cadence = {};
        } catch (...) {
          stopTrack(l);
          l.retry = Clock::now() + 2s;
        }
      }
      auto j = message(L"source");
      num(j, L"id", id);
      num(j, L"track", l.track);
      j.Insert(L"avc", JsonValue::CreateBooleanValue(l.avc));
      pictureFields(j, l);
      num(j, L"geometry", l.geometry);
      num(j, L"epoch", epoch);
      str(j, L"app", s.app);
      str(j, L"title", s.title);
      describeOutline(j, l);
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
      if (s.menu)
        j.Insert(L"menu", JsonValue::CreateBooleanValue(true));
      // Owned, non-activating XAML menus take pointer events but never
      // replace the keyboard window. Mirror that distinction on the Mac.
      if (owner && !s.systemDialog && !s.menu &&
          live.at(owner).source.pid == s.pid && live.at(owner).source.app == s.app &&
          passivePopupStyle(GetWindowLongPtrW(s.window, GWL_STYLE),
                            GetWindowLongPtrW(s.window, GWL_EXSTYLE)))
        j.Insert(L"passivePopup", JsonValue::CreateBooleanValue(true));
      if (!s.menu && acceptsWindowDrop() && windowdrop::explorer(s.window))
        j.Insert(L"dropPreview", JsonValue::CreateBooleanValue(true));
      if (canDragToFinder(l))
        j.Insert(L"finderDrag", JsonValue::CreateBooleanValue(true));
      if (s.systemDialog) {
        j.Insert(L"systemDialog", JsonValue::CreateBooleanValue(true));
        if (s.dialogCaptionPixels > 0)
          num(j, L"dialogCaptionPixels", s.dialogCaptionPixels);
        j.Insert(L"dialogForeground", JsonValue::CreateBooleanValue(
            GetForegroundWindow() == s.window && IsWindowEnabled(s.window)));
      }
      if (owner && !l.restricted.value_or(true) &&
          live.at(owner).source.app == s.app &&
          (activeOwnedDialog(s) || followRibbon(l, true)))
        j.Insert(L"activeDialog", JsonValue::CreateBooleanValue(true));
      // Flyouts keep their capture and input paths but are not launchable
      // windows. In particular, Alt can create one XAML surface per key tip.
      if (owner && !s.systemDialog && isPopupSurface(s) &&
          (GetWindowLongPtrW(s.window, GWL_STYLE) & WS_CAPTION) != WS_CAPTION)
        j.Insert(L"popupSurface", JsonValue::CreateBooleanValue(true));
      if (l.restricted.value_or(false) && !canElevateHuman())
        j.Insert(L"restricted", JsonValue::CreateBooleanValue(true));
      if (s.window && (rights & zeph::Layout)) {
        j.Insert(L"migrated",
                 JsonValue::CreateBooleanValue(layout.contains(s.window)));
        j.Insert(L"movable",
                 JsonValue::CreateBooleanValue(WindowLayout::ordinary(s)));
      }
      if (s.window && (rights & zeph::Audio))
        j.Insert(L"audible", JsonValue::CreateBooleanValue(audible(id, false)));
      if (s.window && (rights & zeph::Inspect))
        j.Insert(L"inspectable",
                 JsonValue::CreateBooleanValue(agentTarget(id).has_value()));
      if (!cache.contains(L"s" + std::to_wstring(id)) ||
          cache[L"s" + std::to_wstring(id)] != std::wstring(j.Stringify()))
        zeph::hostTrace(std::cout, "source=", id, " track=", l.track,
                        " geometry=", l.geometry, " rect=", s.rect.left, ",",
                        s.rect.top, ",", s.rect.right, ",", s.rect.bottom,
                        " dpi=", s.dpi);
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
      publishedApps.erase(it->first);
      it = cache.erase(it);
    }
    for (auto it = launches.begin(); it != launches.end();) {
      uint64_t target = 0;
      for (const auto &[id, l] : live)
        if (l.source.app == it->app && l.source.window && !l.source.owner &&
            !it->existing.contains(id) && !l.source.menu && l.track &&
            !blocked(apps.at(it->app), rules)) {
          target = id;
          if (GetForegroundWindow() == l.source.window)
            break;
        }
      if (!target && Clock::now() < it->deadline &&
          !blocked(apps.at(it->app), rules)) {
        ++it;
        continue;
      }
      if (workspace && target)
        workspace->openedApp(it->app, apps.at(it->app).name);
      auto result = message(L"launchResult");
      num(result, L"op", it->operation);
      num(result, L"id", target);
      send(result);
      it = launches.erase(it);
    }
    scan = Clock::now() + (deferred ? 45ms : 200ms);
    timing.completed("publish");
  }
  static bool current(const Source &s) {
    DWORD pid{};
    RECT now{};
    return s.window && !destroyed.contains(s.window) &&
           GetWindowThreadProcessId(s.window, &pid) && pid == s.pid &&
           IsWindowVisible(s.window) && !IsIconic(s.window) &&
           SUCCEEDED(DwmGetWindowAttribute(
               s.window, DWMWA_EXTENDED_FRAME_BOUNDS, &now, sizeof(now))) &&
           EqualRect(&now, &s.rect);
  }
  bool foreground(HWND h, const J *human = nullptr) {
    if (!h || !IsWindowEnabled(h)) {
      std::cout << "activation=disabled\n";
      return false;
    }
    if (human && !beforeInjection(*human))
      return false;
    const HWND previous = GetForegroundWindow();
    if (previous == h)
      return true;
    if (elevatedControlActive.load(std::memory_order_relaxed) &&
        zeph::bridge::windowNeedsElevation(h)) {
      if (auto *b = zeph::bridge::activeClient(); b && b->connected()) {
        if (b->activateWindow(h))
          return true;
      }
    }
    const auto start = Clock::now();
    const auto deadline = start + (human ? std::chrono::milliseconds(zeph::humanForegroundMs)
                                         : 180ms);
    DWORD pid{};
    const auto thread = GetWindowThreadProcessId(h, &pid);
    const auto serial = gate.activitySerial();
    auto allowed = [&] {
      DWORD livePid{};
      GUITHREADINFO gui{sizeof(gui)};
      return human && thread && pid && pid != GetCurrentProcessId() &&
             !destroyed.contains(h) && !closing && grantedForClick() &&
             buttons.empty() && keys.empty() && !pointerKeys.any() &&
             beforeInjection(*human) && gate.activitySerial() == serial &&
             interactiveDesktop() && GetForegroundWindow() == previous &&
             GetWindowThreadProcessId(h, &livePid) == thread && livePid == pid &&
             IsWindowVisible(h) && IsWindowEnabled(h) && !IsIconic(h) &&
             !(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
             !zeph::bridge::windowNeedsElevation(h) &&
             (!previous || (GetGUIThreadInfo(0, &gui) && !gui.hwndMenuOwner &&
                            !gui.hwndCapture && !gui.hwndMoveSize)) &&
             Clock::now() < deadline;
    };
    auto request = [&] { return SetForegroundWindow(h) || GetForegroundWindow() == h; };
    auto attached = [&] {
      const DWORD us = GetCurrentThreadId();
      const DWORD front = previous ? GetWindowThreadProcessId(previous, nullptr) : 0;
      if (!front || front == us)
        return false;
      // Never join a hung queue, wait for an acknowledgement while joined,
      // or grant unrelated processes the right to change the foreground.
      DWORD_PTR ignored{};
      for (HWND window : {previous, h})
        if (!SendMessageTimeoutW(window, WM_NULL, 0, 0,
                                 SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT | SMTO_BLOCK,
                                 40, &ignored))
          return false;
      if (!allowed() || GetWindowThreadProcessId(previous, nullptr) != front ||
          !AttachThreadInput(us, front, TRUE))
        return false;
      bool accepted = false;
      if (GetForegroundWindow() == previous && IsWindowEnabled(h)) {
        AllowSetForegroundWindow(pid);
        BringWindowToTop(h);
        accepted = GetForegroundWindow() == h || request();
      }
      AttachThreadInput(us, front, FALSE);
      return accepted;
    };
    const auto path = zeph::requestForeground(request, allowed, attached, [] {
      INPUT motion{};
      motion.type = INPUT_MOUSE;
      motion.mi.dwFlags = MOUSEEVENTF_MOVE;
      motion.mi.dwExtraInfo = remoteInputTag();
      return SendInput(1, &motion, sizeof(motion)) == 1;
    });
    const bool accepted = path != zeph::ForegroundPath::Refused;
    const auto result = zeph::confirmForeground(
        previous, h, accepted,
        [&] {
          const auto left = std::chrono::ceil<std::chrono::milliseconds>(
              deadline - Clock::now());
          DWORD_PTR value{};
          return left > 0ms &&
                 SendMessageTimeoutW(h, WM_NULL, 0, 0,
                                     SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                                     static_cast<UINT>(left.count()), &value);
        },
        [] { return GetForegroundWindow(); },
        [&] {
          const auto now = Clock::now();
          if (now >= deadline)
            return false;
          std::this_thread::sleep_until(std::min(deadline, now + 3ms));
          return true;
        });
    const bool confirmed = result == zeph::ForegroundChange::Ready &&
                           (!human || (beforeInjection(*human) && serial == gate.activitySerial())) &&
                           GetForegroundWindow() == h;
    const char *outcome = confirmed
        ? (path == zeph::ForegroundPath::Direct ? "ready" : "foreground-lock-recovered")
        : result == zeph::ForegroundChange::Unresponsive ? "queue-timeout"
        : result == zeph::ForegroundChange::Expired ? "activation-timeout"
        : result == zeph::ForegroundChange::Superseded || GetForegroundWindow() != previous
            ? "superseded" : "denied";
    zeph::hostTrace(std::cout, "activation=requested accepted=", accepted,
                    " confirmed=", confirmed, " result=", outcome, " route=",
                    path == zeph::ForegroundPath::Attached ? "attached" :
                    path == zeph::ForegroundPath::Motion ? "zero-move" : "normal", " ms=",
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        Clock::now() - start).count());
    if (!confirmed && traceLocalPriority()) {
      DWORD prior{}, target{};
      GetWindowThreadProcessId(previous, &prior);
      GetWindowThreadProcessId(h, &target);
      std::cout << "foreground-denied prior="
                << (!prior ? "none" : prior == GetCurrentProcessId() ? "workspace" :
                    prior == target ? "same-app" : "other")
                << " queueTimeout=" << (result == zeph::ForegroundChange::Unresponsive)
                << " superseded=" << (result == zeph::ForegroundChange::Superseded)
                << " visible=" << IsWindowVisible(h) << " iconic=" << IsIconic(h) << "\n";
    }
    return confirmed;
  }
  bool activate(Live &requested, const J &j) {
    // AppKit can notify activation *after* the first mouse-down. Releasing
    // and re-arming that same live target here breaks the press in two.
    if (inputSource == requested.id && requested.source.window == focus &&
        current(requested.source) && focused())
      return true;
    if (!buttons.empty())
      return refuse(L"press-in-progress");
    release("activate");
    auto *target = &requested;
    if (!current(requested.source)) {
      std::cout << "activation=stale\n";
      return false;
    }
    // A disabled owner can only redirect to its own published modal.
    if (!IsWindowEnabled(target->source.window)) {
      HWND popup = GetLastActivePopup(target->source.window);
      if (!popup || popup == target->source.window)
        return false;
      auto it = std::find_if(live.begin(), live.end(), [&](auto &kv) {
        auto &child = kv.second;
        return child.presented && child.source.window == popup &&
               child.source.owner == target->source.window &&
               child.source.app == requested.source.app &&
               current(child.source);
      });
      if (it == live.end() || !IsWindowEnabled(popup))
        return false;
      target = &it->second;
    }
    auto &s = target->source;
    bool passive = ownsForegroundPopup(s);
    HWND h = s.menu || passive ? s.owner : s.window;
    if (passive ? !ownsForegroundPopup(s) : !foreground(h, &j))
      return refuse(L"foreground");
    if (!current(s) || !interactiveDesktop()) {
      std::cout << "activation=changed\n";
      return false;
    }
    arm(target->id, h);
    if (focused())
      return true;
    release("activation-lost");
    return false;
  }
  bool beforeInjection(const J &j) {
    if (!panel.pollActivity())
      return false;
    pollLink();
    return gate.accepts(number(j, L"inputVersion")) && !panel.requested() &&
           (!workspace || (!workspace->cancel && !workspace->grantRevoked &&
                           workspace->pauseRequest != 1));
  }
  bool focusedExecutable(std::wstring_view name, bool chinese = false) const {
    DWORD pid{};
    const DWORD thread = GetWindowThreadProcessId(focus, &pid);
    if (!thread || !pid || pid != focusPid ||
        (chinese && PRIMARYLANGID(LOWORD(reinterpret_cast<uintptr_t>(
                        GetKeyboardLayout(thread)))) != LANG_CHINESE))
      return false;
    winrt::handle process(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t path[32768]{};
    DWORD length = DWORD(std::size(path));
    return process &&
           QueryFullProcessImageNameW(process.get(), 0, path, &length) &&
           lower(std::filesystem::path(path).filename().wstring()) == name;
  }
  bool finishRibbonTap(Live &l, const J &j, const zeph::RibbonTap &tap) {
    const auto &s = l.source;
    const auto h = s.window;
    const auto x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
    if (!(x >= 0 && x < 1 && y >= 0 && y < 1) || h != focus || !focused() ||
        !keys.empty() || pointerKeys.any() || !current(s))
      return refuse(L"input-changed");
    const POINT point{s.rect.left + LONG(x * (s.rect.right - s.rect.left)),
                      s.rect.top + LONG(y * (s.rect.bottom - s.rect.top))};
    HWND leaf = WindowFromPoint(point);
    DWORD leafPid{};
    if (!tap.matches(leaf, point, GetTickCount64()) ||
        !GetWindowThreadProcessId(leaf, &leafPid) || leafPid != s.pid ||
        !tap.stillCaption(zeph::captionAt(h, leaf, point)))
      return refuse(L"hit-changed");
    POINT cursor{};
    INPUT move{};
    const bool moving =
        !GetCursorPos(&cursor) || cursor.x != point.x || cursor.y != point.y;
    zeph::ButtonBatch batch;
    if ((moving && !zeph::pointerMove(point, move)) ||
        !batch.tap(moving ? &move : nullptr))
      return refuse(L"position");
    // Revalidate after the synchronous hit test. A modal, local input or
    // a new mapping must cancel the tap, not redirect it to the new target.
    GUITHREADINFO gui{sizeof(gui)};
    const auto thread = GetWindowThreadProcessId(h, nullptr);
    if (!thread || !GetGUIThreadInfo(thread, &gui) || gui.hwndCapture ||
        !beforeInjection(j) || !focused() || !current(s) ||
        !IsWindowEnabled(leaf) || destroyed.contains(leaf) ||
        GetAncestor(leaf, GA_ROOT) != h || WindowFromPoint(point) != leaf ||
        !tap.matches(leaf, point, GetTickCount64()))
      return refuse(L"hit-changed");
    const auto sent = sendRemoteInput(batch.count, batch.items);
    if (sent != batch.count) {
      if (sent + 1 == batch.count)
        button(false, 0);
      return refuse(L"button");
    }
    auto trace = clickTrace(j, L"up");
    trace.record("ribbon-tap");
    l.nextPush = trace;
    return true;
  }
  bool pasteFiles(const J &j, bool begin) {
    auto old = std::exchange(paste, FilePaste{});
    if (!pasteAvailable() || !focused() || !keys.empty() || !buttons.empty() ||
        pointerKeys.any() || automation.writing() || !interactiveDesktop())
      return false;
    auto clip = clipboard->status();
    const auto ticket = to_string(j.GetNamedString(L"ticket", L""));
    GUITHREADINFO info{sizeof(info)};
    const auto seq = board->sequence();
    if (!clip.ready || !(clip.mode & zeph::ToHost) ||
        !(clip.rights & zeph::ClipFile) || !seq || !GetGUIThreadInfo(0, &info) ||
        info.hwndActive != focus || info.hwndMenuOwner || info.hwndCapture ||
        info.hwndMoveSize)
      return false;
    if (begin) {
      if (!files->beginPaste(ticket))
        return false;
      paste = {ticket, inputSource, epoch, gate.version(), seq, focus,
               info.hwndFocus, focusPid, clip.epoch, Clock::now() + 90s};
      return true;
    }
    if (ticket.empty() || old.ticket != ticket || old.source != inputSource ||
        old.epoch != epoch || old.version != gate.version() || old.board != seq ||
        old.window != focus || old.pid != focusPid || old.child != info.hwndFocus ||
        old.clipEpoch != clip.epoch || Clock::now() > old.deadline)
      return false;
    auto rows = j.GetNamedArray(L"items", JsonArray{});
    if (!rows.Size() || rows.Size() > 32)
      return false;
    std::vector<std::string> names;
    for (auto item : rows) {
      if (item.ValueType() != JsonValueType::String)
        return false;
      names.push_back(to_string(item.GetString()));
    }
    auto paths = files->takePaste(ticket, names);
    if (paths.empty())
      return false;
    for (auto &item : paths)
      item = to_string((exchangeFolder / std::wstring(to_hstring(item))).make_preferred().native());
    if (!focused() || !beforeInjection(j) || !board->writePaths(paths, seq))
      return false;
    // Never replay a delayed Ctrl+V into a different control. The local
    // desktop, clipboard and window identity are checked at both edges.
    if (!GetGUIThreadInfo(0, &info) || info.hwndFocus != old.child ||
        info.hwndActive != old.window || !focused() || !beforeInjection(j))
      return false;
    INPUT keysToSend[] = {zeph::keyInput(VK_CONTROL, true), zeph::keyInput('V', true),
                          zeph::keyInput('V', false), zeph::keyInput(VK_CONTROL, false)};
    const auto sent = sendRemoteInput(4, keysToSend);
    if (sent == 2)
      keyEvent('V', false);
    if (sent && sent < 4)
      keyEvent(VK_CONTROL, false);
    return sent == 4;
  }
  bool operate(Live &l, const J &j, std::wstring action) {
    if (action != L"move" && action != L"pasteFiles")
      paste = {};
    auto &s = l.source;
    const HWND h = s.window;
    if (action == L"blur") {
      // Cancel Explorer's own pending move before lifting the remote button.
      // A regular blur, a stale gesture or another app cannot send Escape.
      std::optional<FinderDrag> pending;
      const bool finderBlur =
          j.GetNamedBoolean(L"finderDrag", false) && beforeInjection(j) &&
          inputSource == l.id && focus == h && canDragToFinder(l) && focused();
      const bool gestureMatch =
          finderBlur &&
          (buttons.matches(pointerEdge(j)) ||
           (finderDrag && finderDrag->gesture == number(j, L"gesture") &&
            finderDrag->id == l.id));
      if (gestureMatch) {
        bool hasCapture = drag.captured;
        if (!hasCapture) {
          GUITHREADINFO info{sizeof(info)};
          const DWORD thread = GetWindowThreadProcessId(focus, nullptr);
          hasCapture = thread && GetGUIThreadInfo(thread, &info) && info.hwndCapture;
        }
        const bool activeDrag =
            (finderDrag && finderDrag->identified) || hasCapture ||
            drag.crossing != Clock::time_point{} || drag.moves > 0;
        if (activeDrag && !keys.contains(VK_ESCAPE)) {
          INPUT escape[]{zeph::keyInput(VK_ESCAPE, true), zeph::keyInput(VK_ESCAPE, false)};
          if (sendRemoteInput(2, escape) == 1)
            keyEvent(VK_ESCAPE, false);
        }
        if (finderDrag && finderDrag->gesture == number(j, L"gesture") &&
            finderDrag->id == l.id && !finderDrag->offered &&
            finderDrag->selection.valid()) {
          pending = std::exchange(finderDrag, std::nullopt);
          pending->released = true;
          pending->deadline = Clock::now() + 1200ms;
        }
      }
      if (inputSource == l.id)
        release("blur", !focused());
      if (pending)
        finderDrag = std::move(pending);
      return true;
    }
    if (isInputRestricted(l))
      return refuse(L"restricted");
    if (action == L"activate")
      return h && activate(l, j);
    if (action == L"followFocus") {
      // The Mac observed a dialog opening or closing. Bind input only to
      // the already focused window. A delayed hint may never raise a window,
      // cancel a press or interrupt a local or accessibility operation.
      if (!h || !fusion || !buttons.empty() || !keys.empty() ||
          pointerKeys.any() || automation.writing() || !current(s) ||
          (s.owner && !s.systemDialog && !activeOwnedDialog(s) && !followRibbon(l, false)) ||
          !beforeInjection(j) || GetForegroundWindow() != h ||
          !IsWindowEnabled(h))
        return false;
      if (inputSource != l.id) {
        selection.forget();
        arm(l.id, h);
      }
      return focused();
    }
    if (h) {
      if (!current(s))
        return refuse(L"source-changed");
      if (action == L"layout") {
        if (!fusion || !zeph::granted(rights, zeph::Layout) || s.menu ||
            !buttons.empty() || !keys.empty())
          return false;
        auto target = std::wstring(j.GetNamedString(L"display", L""));
        bool undo = j.GetNamedBoolean(L"restore", false);
        if (!undo && (localRestore || returnedLocally.contains(s.app) ||
                      (j.GetNamedBoolean(L"auto", false) && !WindowLayout::ordinary(s))))
          return false;
        auto choices = displays();
        auto screen =
            std::find_if(choices.begin(), choices.end(), [&](auto &d) {
              return d.display == target && WindowLayout::eligible(d);
            });
        if (undo ? !layout.contains(h)
                 : (screen == choices.end() || s.owner || s.display == target))
          return false;
        release("layout");
        automation.cancel();
        bool queued = false;
        if (undo)
          queued = layout.startWindow(s, nullptr, {});
        else if (current(s)) {
          auto app = catalog.apps.find(s.app);
          if (app != catalog.apps.end() && !blocked(app->second, rules) &&
              options.allowsView(app->second))
            queued = layout.startWindow(s, &*screen, app->second.name);
          if (queued)
            restoreDelay = unsigned(std::min<uint64_t>(
                120, j.HasKey(L"delay") ? number(j, L"delay") : 30));
        }
        if (queued) {
          layoutCommand = {number(j, L"op"), epoch, GetTickCount64(), false, l.id};
          gate.invalidate();
          updateAccess();
        }
        return queued;
      }
      auto changing = [&](bool queued) {
        if (queued)
          windowChange.arm(l.id, l.geometry, Clock::now());
        return queued;
      };
      if (action == L"close") {
        if ((l.closePending && Clock::now() - l.closeIssued < 1500ms) ||
            !IsWindowEnabled(h))
          return false;
        l.closeIssued = Clock::now();
        if (l.restricted.value_or(false) && canElevateHuman()) {
          auto *b = zeph::bridge::activeClient();
          l.closePending = b && b->connected() && b->closeWindow(h);
        } else {
          l.closePending = PostMessageW(h, WM_CLOSE, 0, 0);
        }
        return changing(l.closePending);
      }
      if (action == L"maximize") {
        layout.userResized(h);
        return IsWindowEnabled(h) &&
               (GetWindowLongPtrW(h, GWL_STYLE) & WS_MAXIMIZEBOX) &&
               changing(PostMessageW(h, WM_SYSCOMMAND,
                                     IsZoomed(h) ? SC_RESTORE : SC_MAXIMIZE,
                                     0));
      }
      if (action == L"resize") {
        auto w = number(j, L"width"), height = number(j, L"height");
        if (w < 32 || height < 24 || w > 8192 || height > 8192 ||
            w * height > 16777216 || !IsWindowEnabled(h) ||
            !(GetWindowLongPtrW(h, GWL_STYLE) & WS_THICKFRAME))
          return false;
        layout.userResized(h);
        if (layout.contains(h) && !l.restricted.value_or(true))
          return changing(layout.resize(h, int(w), int(height)));
        if (IsZoomed(h)) {
          changing(ShowWindowAsync(h, SW_RESTORE));
          return false;
        }
        RECT outer{};
        if (!GetWindowRect(h, &outer))
          return false;
        std::cout << "resize=" << l.id << " requested=" << w << "x" << height
                  << " prior=" << (s.rect.right - s.rect.left) << "x"
                  << (s.rect.bottom - s.rect.top) << "\n";
        const int reqW = int(w) + (outer.right - outer.left) -
                         (s.rect.right - s.rect.left);
        const int reqH = int(height) + (outer.bottom - outer.top) -
                         (s.rect.bottom - s.rect.top);
        if (l.restricted.value_or(false) && canElevateHuman()) {
          auto *b = zeph::bridge::activeClient();
          return changing(b && b->connected() &&
                          b->resizeWindow(h, outer.left, outer.top, reqW, reqH));
        }
        return changing(SetWindowPos(
            h, nullptr, 0, 0, reqW, reqH,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS));
      }
    }
    if (action == L"down" || action == L"wheel" || action == L"zoom" ||
        action == L"text")
      selection.forget();
    if (action == L"down" || action == L"up" || action == L"move" ||
        action == L"wheel" || action == L"zoom") {
      const auto edge = pointerEdge(j);
      const auto which = edge.button;
      if (which > 4)
        return refuse(L"pointer-invalid");
      // Check ownership before hit-testing, changing focus or moving the
      // desktop cursor. An unrelated up must not finish a newer press.
      if (action == L"up" && !buttons.matches(edge))
        return refuse(L"unpaired-up");
      if (action == L"down" && !buttons.accepts(edge))
        return refuse(L"press-in-progress");
      if (action == L"move" && edge.gesture && !buttons.matches(edge))
        return refuse(L"unpaired-drag");
      if (buttons.local() && inputSource == l.id &&
          (action == L"up" || action == L"move")) {
        const auto tap = ribbonTap;
        ribbonTap = {};
        if (action == L"up") {
          buttons.lift(edge);
          if (tap.leaf && j.GetNamedBoolean(L"stationary", false))
            return finishRibbonTap(l, j, tap);
          clickTrace(j, action).record("caption");
        }
        return true;
      }
      double x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
      // A held drag can leave a window to detach a browser tab.
      bool dragging = !buttons.empty() && inputSource == l.id &&
                      (!h || focus == h) && focused();
      const bool passive = h && ownsForegroundPopup(s);
      HWND rootOwner = s.owner ? GetAncestor(s.owner, GA_ROOTOWNER) : nullptr;
      HWND fgWin = GetForegroundWindow();
      const bool fgPopup =
          h && (s.menu || passive ||
                (s.owner && fgWin == s.owner && IsWindowEnabled(s.owner)) ||
                (rootOwner && fgWin == rootOwner && IsWindowEnabled(rootOwner)));
      // Permit a passive hover in the *already foreground* view or its owned
      // popups/menus/submenus, even if a previous blur released keyboard
      // ownership or focus still sits on the owner window.
      if (action == L"move" && !dragging &&
          (!focused() || inputSource != l.id) &&
          (!h || !buttons.empty() ||
           (!fgPopup && (fgWin != h || !IsWindowEnabled(h)))))
        return true;
      if (!std::isfinite(x) || !std::isfinite(y) || x < -1 || x > 2 || y < -1 ||
          y > 2)
        return false;
      if (!dragging && (x < 0 || x >= 1 || y < 0 || y >= 1))
        return false;
      POINT point{s.rect.left + LONG(x * (s.rect.right - s.rect.left)),
                  s.rect.top + LONG(y * (s.rect.bottom - s.rect.top))};
      if (action == L"down" && h && !s.menu && !passive &&
          (!foreground(h, &j) || !current(s))) {
        if (s.owner)
          std::cout << "popup=denied same_owner="
                    << (GetForegroundWindow() == s.owner) << " noactivate="
                    << !!(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_NOACTIVATE)
                    << " popup="
                    << !!(GetWindowLongPtrW(h, GWL_STYLE) & WS_POPUP) << "\n";
        release("foreground-denied");
        return refuse(IsWindowEnabled(h) ? L"foreground" : L"modal-owner");
      }
      // Once the Mac pointer leaves Explorer it is no longer over a
      // Windows drop target. Do not project it onto an unrelated folder or
      // window behind Explorer, even if the clamped exit point is near the edge.
      if (action == L"move" && dragging && h && canDragToFinder(l) &&
          buttons.contains(0) &&
          (j.GetNamedBoolean(L"finderOutside", false) || !PtInRect(&s.rect, point))) {
        if (drag.crossing == Clock::time_point{})
          drag.crossing = Clock::now();
        return true;
      }
      HWND leaf = WindowFromPoint(point);
      HWND hit = GetAncestor(leaf, GA_ROOT);
      if (dragging && h && canDragToFinder(l) && buttons.contains(0) &&
          hit != h && (action == L"move" || action == L"up")) {
        if (action == L"up") {
          if (!keys.contains(VK_ESCAPE)) {
            INPUT escape[]{zeph::keyInput(VK_ESCAPE, true), zeph::keyInput(VK_ESCAPE, false)};
            if (sendRemoteInput(2, escape) == 1)
              keyEvent(VK_ESCAPE, false);
          }
          release("finder-outside");
        }
        return action == L"move";
      }
      if (!hit || panel.owns(hit) || (!dragging && h && hit != h)) {
        release("hit-changed");
        return refuse(L"hit-changed");
      }
      HWND target = s.menu || passive ? s.owner : (h ? h : hit);
      zeph::DesktopHit desktopHit;
      if (!h && (action == L"down" || action == L"wheel" || action == L"zoom")) {
        desktopHit = {hit, leaf};
        // Check before moving the cursor, sending a modifier, or assigning
        // keyboard focus. Keep the release path available for an older press.
        const bool allowElevated = canElevateHuman();
        const auto reason = desktopHit.failure([allowElevated](DWORD pid) -> const wchar_t * {
          if (zeph::uia::ordinaryProcess(pid))
            return nullptr;
          if (allowElevated && zeph::uia::higherIntegrity(pid))
            return nullptr;
          return zeph::uia::higherIntegrity(pid) ? L"restricted" : L"return-target";
        });
        if (reason || !desktopHit.matches(WindowFromPoint(point))) {
          release("desktop-target");
          return refuse(reason ? reason : L"hit-changed");
        }
        // The XAML menu may not take focus. Keep the existing active
        // keyboard owner only when popup, leaf and owner are verified in
        // the same ordinary process. Never infer a new target on handoff.
        if (action == L"down" && !desktopSelection.needsSelection() &&
            inputSource == l.id && focus && focus != hit && focused() &&
            desktopHit.owner == desktopHit.child && focusPid == desktopHit.owner &&
            ownsForegroundPopup(hit, focus, desktopHit.owner) &&
            zeph::uia::ordinaryProcess(desktopHit.owner))
          target = focus;
      }
      if (action == L"down" && (inputSource != l.id || focus != target))
        release("pointer-target");
      bool ribbonControl = false;
      if (h && action == L"down" && !which && !s.menu && !passive &&
          !(l.restricted.value_or(false) && canElevateHuman())) {
        const auto probe = zeph::captionAt(h, leaf, point);
        auto hitCode = probe.effective();
        bool unclassified = false;
        if (hitCode == HTCAPTION) {
          const auto classified = windowdrop::refineCaption(h, s.pid, point);
          unclassified = !classified;
          hitCode = classified.value_or(HTCAPTION);
        }
        if (!probe.responsive)
          return refuse(L"hit-timeout");
        if (hitCode == HTERROR)
          return refuse(L"hit-unavailable");
        if (!beforeInjection(j) || !current(s) || GetForegroundWindow() != h ||
            GetAncestor(WindowFromPoint(point), GA_ROOT) != h)
          return refuse(L"hit-changed");
        if (probe.ribbon && WindowFromPoint(point) != leaf)
          return refuse(L"hit-changed");
        // Preserve Shift/Ctrl on an actual button. A modified click may
        // open the same menu, but followFocus still waits for key release.
        ribbonControl = probe.ribbon && hitCode == HTCLIENT && edge.gesture &&
                        number(j, L"count") == 1 && keys.empty() &&
                        buttons.empty();
        if (zeph::captionControl(hitCode)) {
          if (!buttons.press(edge, true))
            return refuse(L"press-in-progress");
          arm(l.id, h);
          ribbonTap = {};
          if (hitCode == HTCAPTION && (probe.ribbonCaption() || unclassified) && edge.gesture &&
              number(j, L"count") == 1 && keys.empty() && !pointerKeys.any() &&
              !j.GetNamedBoolean(L"shift", false) &&
              !j.GetNamedBoolean(L"ctrl", false))
            ribbonTap = {leaf, point, GetTickCount64(), unclassified};
          clickTrace(j, action).record("caption");
          auto local = message(L"local");
          num(local, L"id", l.id);
          num(local, L"gesture", number(j, L"gesture"));
          num(local, L"track", l.track);
          num(local, L"geometry", l.geometry);
          num(local, L"inputVersion", number(j, L"inputVersion"));
          str(local, L"kind",
              hitCode == HTMINBUTTON
                  ? L"minimize"
                  : (hitCode == HTMAXBUTTON || number(j, L"count") == 2
                         ? L"fit"
                         : L"move"));
          send(local);
          return true;
        }
      } else if (h && action == L"down" && !which && !s.menu && !passive &&
                 l.restricted.value_or(false) && canElevateHuman()) {
        // UIPI blocks SendMessageTimeout(WM_NCHITTEST) from medium to elevated
        // windows (e.g. NSIS/Inno/Electron installers). Use UIPI-safe geometry
        // to detect the title bar so dragging moves the Mac Fusion window smoothly.
        RECT outer{}, client{};
        POINT clientOrigin{0, 0};
        if (GetWindowRect(h, &outer) && GetClientRect(h, &client) &&
            ClientToScreen(h, &clientOrigin) && outer.right > outer.left &&
            outer.bottom > outer.top) {
          const UINT dpi = GetDpiForWindow(h) ? GetDpiForWindow(h) : 96;
          const LONG nonClientTop = clientOrigin.y - outer.top;
          const LONG captionHeight = nonClientTop >= MulDiv(20, dpi, 96)
                                         ? nonClientTop
                                         : MulDiv(34, dpi, 96);
          const LONG rightButtons = MulDiv(144, dpi, 96);
          const LONG leftIcon = MulDiv(34, dpi, 96);
          const bool inCaption =
              point.y >= outer.top + 4 &&
              point.y < outer.top + captionHeight &&
              point.x >= outer.left + leftIcon &&
              point.x < outer.right - rightButtons;
          if (inCaption && beforeInjection(j) && current(s) &&
              GetForegroundWindow() == h && buttons.press(edge, true)) {
            arm(l.id, h);
            ribbonTap = {};
            clickTrace(j, action).record("caption");
            auto local = message(L"local");
            num(local, L"id", l.id);
            num(local, L"gesture", number(j, L"gesture"));
            num(local, L"track", l.track);
            num(local, L"geometry", l.geometry);
            num(local, L"inputVersion", number(j, L"inputVersion"));
            str(local, L"kind",
                number(j, L"count") == 2 ? L"fit" : L"move");
            send(local);
            return true;
          }
        }
      }
      if (action == L"up" && inputSource != l.id)
        return refuse(L"unpaired-up");
      if (!beforeInjection(j)) {
        release("handoff");
        return refuse(L"input-changed");
      }
      if ((dragging || action == L"up") && releaseLostFocus())
        return refuse(L"input-changed");
      if (((dragging || action == L"up") && !focus) ||
          (h && !passive && !s.menu &&
           !(action == L"move" && !dragging && fgPopup) &&
           GetForegroundWindow() != h)) {
        release("handoff");
        return refuse(L"input-changed");
      }
      POINT now{};
      INPUT move{};
      if (action == L"move" && drag.single && dragging) {
        POINT step{};
        if (leaf == drag.pressedLeaf &&
            zeph::dragThresholdPoint(drag.origin, point, step) &&
            WindowFromPoint(step) == leaf && zeph::pointerMove(point, move)) {
          drag.destination = point;
          point = step;
        }
      }
      const bool moveFirst =
          !GetCursorPos(&now) || now.x != point.x || now.y != point.y;
      if (moveFirst && !zeph::pointerMove(point, move)) {
        release("pointer-clipped");
        return refuse(L"position");
      }
      // Keep the entire path tagged, including hover. SetCursorPos has no
      // origin tag and is not ordered with queued press/release messages.
      if (moveFirst && action != L"down" && action != L"up" &&
          sendRemoteInput(1, &move) != 1) {
        release("pointer-move-failed");
        return refuse(L"position");
      }
      if (action == L"down" && (!h || IsWindowEnabled(h)))
        l.closePending = false;
      if (action == L"move") {
        if (moveFirst && dragging && buttons.contains(0)) {
          ++drag.moves;
          drag.last = point;
          if (drag.crossing == Clock::time_point{} &&
              zeph::outsideDragThreshold(drag.origin, point))
            drag.crossing = Clock::now();
          if (!drag.captured) {
            GUITHREADINFO info{sizeof(info)};
            const DWORD thread = GetWindowThreadProcessId(focus, nullptr);
            drag.captured = thread && GetGUIThreadInfo(thread, &info) &&
                            info.hwndActive == focus && info.hwndCapture;
          }
        }
        return true;
      }
      if (action == L"wheel" || action == L"zoom") {
        // Hover after a position change may have opened another window.
        if (!h && (!desktopHit.matches(WindowFromPoint(point)) ||
                   !beforeInjection(j))) {
          release("wheel-target");
          return refuse(L"hit-changed");
        }
        INPUT i{};
        i.type = INPUT_MOUSE;
        i.mi.dwFlags = j.GetNamedBoolean(L"horizontal", false)
                           ? MOUSEEVENTF_HWHEEL
                           : MOUSEEVENTF_WHEEL;
        double amount = j.GetNamedNumber(L"delta", 0);
        if (!std::isfinite(amount))
          return false;
        i.mi.mouseData = DWORD(LONG(std::clamp(amount, -1200., 1200.)));
        if (action == L"zoom" && !keys.contains(VK_CONTROL)) {
          if (!buttons.empty() || GetForegroundWindow() != target ||
              GetAncestor(WindowFromPoint(point), GA_ROOT) != hit)
            return false;
          INPUT ctrl{};
          ctrl.type = INPUT_KEYBOARD;
          ctrl.ki.wVk = VK_CONTROL;
          INPUT batch[] = {ctrl, i, ctrl};
          batch[2].ki.dwFlags = KEYEVENTF_KEYUP;
          auto count = sendRemoteInput(3, batch);
          if (count && count < 3)
            keyEvent(VK_CONTROL, false);
          return count == 3;
        }
        return sendRemoteInput(1, &i) == 1;
      }
      bool down = action == L"down";
      const HWND previous = GetForegroundWindow();
      if (down) {
        if ((!h && !desktopHit.matches(WindowFromPoint(point))) ||
            (!h && target != hit &&
             (!focused() || destroyed.contains(hit) || destroyed.contains(leaf) ||
              !ownsForegroundPopup(hit, target, desktopHit.owner))) ||
            (h && GetAncestor(WindowFromPoint(point), GA_ROOT) != hit) ||
            (passive && (!current(s) || !ownsForegroundPopup(s)))) {
          release("hit-changed");
          return refuse(L"hit-changed");
        }
        auto mods = zeph::clickModifiers(
            unsigned(which), j.GetNamedBoolean(L"shift", false),
            j.GetNamedBoolean(L"ctrl", false), keys.contains(VK_SHIFT),
            keys.contains(VK_CONTROL));
        // A modified desktop click can target another display. Never send
        // the modifier to the previous foreground app. Confirm the same
        // child under this point again after activation, not just its root.
        // A returned desktop may still have the consented program in the
        // foreground. Do not treat queueing a mouse event as evidence that
        // the user's newly chosen ordinary window obtained input focus.
        const bool selecting = !h && desktopSelection.needsSelection();
        if (mods.any() || selecting) {
          const auto failure = selecting ? L"return-focus" : L"modifier-focus";
          if (mods.any() && zeph::PointerTrace::enabled())
            std::cout << "pointer-modifiers shift=" << mods.shift
                      << " ctrl=" << mods.ctrl << " op=" << number(j, L"op")
                      << "\n";
          if (!h && (selecting || previous != target)) {
            DWORD pid{};
            const auto thread = GetWindowThreadProcessId(target, &pid);
            if (!thread || !pid || pid == GetCurrentProcessId() ||
                !keys.empty() || !buttons.empty() || !IsWindowVisible(target) ||
                IsIconic(target) || !IsWindowEnabled(target) ||
                (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_NOACTIVATE))
              return refuse(failure);
            if (pid != desktopHit.owner || !beforeInjection(j) ||
                !interactiveDesktop() || !desktopHit.matches(WindowFromPoint(point)) ||
                !foreground(target, &j))
              return refuse(failure);
            DWORD after{};
            if (GetWindowThreadProcessId(target, &after) != thread ||
                after != pid || destroyed.contains(target) ||
                destroyed.contains(leaf) || !interactiveDesktop())
              return refuse(L"hit-changed");
            if (selecting)
              std::cout << "activation=desktop-return confirmed=1 op="
                        << number(j, L"op") << "\n";
            else if (zeph::PointerTrace::enabled())
              std::cout << "activation=modifier confirmed=1 op="
                        << number(j, L"op") << "\n";
          }
          if (!beforeInjection(j) || GetForegroundWindow() != target)
            return refuse(failure);
          if ((!h && !desktopHit.matches(WindowFromPoint(point))) ||
              (!h && target != hit && !ownsForegroundPopup(hit, target, desktopHit.owner)) ||
              WindowFromPoint(point) != leaf ||
              GetAncestor(leaf, GA_ROOT) != hit)
            return refuse(L"hit-changed");
        }
        arm(l.id, target);
        if (mods.shift) {
          if (!keyEvent(VK_SHIFT, true))
            return refuse(L"modifier-focus");
          pointerKeys.shift = true;
        }
        if (mods.ctrl) {
          if (!keyEvent(VK_CONTROL, true)) {
            releasePointerKeys();
            return refuse(L"modifier-focus");
          }
          pointerKeys.ctrl = true;
        }
      }
      // One user press maps to exactly one transition. Queue a necessary
      // move before it in the same batch, and never retry a partial send.
      zeph::ButtonBatch batch;
      if (!batch.build(moveFirst ? &move : nullptr, down, unsigned(which)) ||
          sendRemoteInput(batch.count, batch.items) != batch.count) {
        release("button-failed");
        return refuse(L"button");
      }
      const auto trace = clickTrace(j, action);
      trace.record("queued");
      if (down) {
        buttons.press(edge);
        if (ribbonControl)
          ribbonFollow = {surface(l), serial, GetTickCount64()};
        if (!which) {
          drag = {Clock::now(), 0, false, leaf, point};
          if (h && buttons.size() == 1 && !ribbonControl)
            beginFinderDrag(l, edge.gesture);
        }
      } else {
        buttons.lift(edge);
        if (!which) {
          trace.record(leaf == drag.pressedLeaf ? "same-child" : "other-child");
          l.nextPush = trace;
          auto now = Clock::now();
          if (drag.moves && zeph::PointerTrace::enabled())
            std::cout
                << "drag-end same_position="
                << (point.x == drag.last.x && point.y == drag.last.y)
                << " at_release=" << !moveFirst
                << " same_leaf=" << (leaf == drag.pressedLeaf)
                << " crossing_ms="
                << (drag.crossing == Clock::time_point{}
                        ? -1
                        : std::chrono::duration_cast<std::chrono::milliseconds>(
                              drag.crossing - drag.start)
                              .count())
                << "\n";
          if (drag.moves)
            std::cout << "drag moves=" << drag.moves << " ms="
                      << std::chrono::duration_cast<std::chrono::milliseconds>(
                             now - drag.start)
                             .count()
                      << " capture=" << drag.captured
                      << " same_root=" << (hit == focus)
                      << " modified=" << (pointerKeys.any() || !keys.empty())
                      << " crossed=" << (drag.crossing != Clock::time_point{})
                      << "\n";
          if (buttons.empty() && keys.empty() && !pointerKeys.any() &&
              hit == focus)
            selection.released(now);
          drag = {};
          releasePointerKeys();
        }
      }
      if (down && !h && previous != target) {
        // SendInput returns after queueing, not after WM_MOUSEACTIVATE.
        // A key can already be in this very same batch of control packets.
        // Never redirect it to a different foreground window.
        const auto until = Clock::now() + 100ms;
        while (Clock::now() < until && IsWindow(target)) {
          const HWND now = GetForegroundWindow();
          if (now == target || (now && now != previous))
            break;
          std::this_thread::sleep_for(2ms);
        }
      }
      return true;
    }
    if (action == L"desktopShortcut") {
      // Whole-desktop system shortcuts (Start, Alt+Tab, Win+Tab) do not need
      // an already-focused ordinary window, while still enforcing desktop
      // return selection, pause, and view-only boundaries.
      if (h || !beforeInjection(j) || !buttons.empty() || !keys.empty() ||
          pointerKeys.any() || automation.writing() || !interactiveDesktop())
        return refuse(L"input-changed");
      const auto kind = std::wstring(j.GetNamedString(L"shortcut", L""));
      WORD mod = 0, key = 0;
      if (kind == L"start") {
        mod = VK_CONTROL;
        key = VK_ESCAPE;
      } else if (kind == L"switch") {
        mod = VK_MENU;
        key = VK_TAB;
      } else if (kind == L"tasks") {
        mod = VK_LWIN;
        key = VK_TAB;
      } else {
        return false;
      }
      if (kind == L"start" && !allScreens && s.rect.right > s.rect.left &&
          s.rect.bottom > s.rect.top) {
        POINT cur{};
        if (!GetCursorPos(&cur) || !PtInRect(&s.rect, cur)) {
          POINT safe{(s.rect.left + s.rect.right) / 2,
                     s.rect.top + (s.rect.bottom - s.rect.top) * 3 / 5};
          INPUT move{};
          if (zeph::pointerMove(safe, move))
            sendRemoteInput(1, &move);
        }
      }
      INPUT batch[] = {zeph::keyInput(mod, true), zeph::keyInput(key, true),
                       zeph::keyInput(key, false), zeph::keyInput(mod, false)};
      const auto sent = sendRemoteInput(4, batch);
      if (sent == 2)
        keyEvent(key, false);
      if (sent && sent < 4)
        keyEvent(mod, false);
      return sent == 4;
    }
    // A click on a nonactivating surface belongs to the child until
    // mouse-up. AppKit keeps the keyboard on its owner. Allow just Escape
    // from that exact foreground owner while the captured menu still exists.
    bool ownerEscape = false;
    if (inputSource != l.id && h && focus == h && focusPid == s.pid &&
        action == L"key" && number(j, L"vk") == VK_ESCAPE &&
        buttons.empty() && !pointerKeys.any() && !l.restricted.value_or(true) &&
        (keys.empty() || (keys.size() == 1 && keys.contains(VK_ESCAPE)))) {
      const auto child = live.find(inputSource);
      ownerEscape = child != live.end() && child->second.presented &&
          !child->second.restricted.value_or(true) &&
          child->second.source.app == s.app && child->second.source.pid == s.pid &&
          current(child->second.source) && current(s) && focused() &&
          popupEscape(child->second.source, focus, action, VK_ESCAPE);
    }
    auto inactive = [&] {
      if (action == L"key" && !j.GetNamedBoolean(L"down", false))
        return refuse(L"unpaired-up");
      if (action == L"key" || action == L"text")
        return refuse(h && IsWindow(h) && !IsWindowEnabled(h) ? L"modal-owner" : L"key-focus");
      return false;
    };
    if ((!ownerEscape && inputSource != l.id) ||
        (h && focus != (s.menu ? s.owner : h) &&
         !(focusPid == s.pid && !s.menu && !l.restricted.value_or(true) &&
           popupEscape(s, focus, action, number(j, L"vk")))))
      return inactive();
    if (!beforeInjection(j)) {
      release("handoff");
      return false;
    }
    if (!focus || releaseLostFocus())
      return inactive();
    if (h && IsWindowEnabled(h))
      l.closePending = false;
    if (action == L"beginPaste" || action == L"pasteFiles")
      return pasteFiles(j, action == L"beginPaste");
    if (action == L"text")
      return textInput(std::wstring(j.GetNamedString(L"text", L"")));
    if (action == L"key") {
      auto vk = number(j, L"vk");
      if (vk < 1 || vk > 254)
        return false;
      bool down = j.GetNamedBoolean(L"down", false);
      if (!down && !keys.contains(WORD(vk)))
        return refuse(L"unpaired-up");
      if (!keyEvent(WORD(vk), down))
        return false;
      if (vk == VK_ESCAPE) {
        dismissal = {};
        if (down && fusion && (ownerEscape || s.menu) && buttons.empty() &&
            !pointerKeys.any() && (keys.empty() || (keys.size() == 1 && keys.contains(VK_ESCAPE)))) {
          const auto child = live.find(inputSource);
          if (child != live.end())
            dismissal = {surface(l), surface(child->second)};
        }
      }
      if (down)
        keys.insert(WORD(vk));
      else
        keys.erase(WORD(vk));
      return true;
    }
    return false;
  }

  void updateAutomationPolicy() {
    if (!(rights & zeph::Inspect))
      return;
    auto nextAllow = fileset(ruleFile.parent_path() / L"agent-allow.txt");
    auto nextDeny = fileset(ruleFile.parent_path() / L"agent-deny.txt");
    auto nextCapture = fileset(ruleFile.parent_path() / L"agent-capture.txt");
    nextAllow.insert(options.agentAllow.begin(), options.agentAllow.end());
    nextDeny.insert(options.agentDeny.begin(), options.agentDeny.end());
    nextCapture.insert(options.agentCapture.begin(),
                       options.agentCapture.end());
    if (agentAllow != nextAllow || agentDeny != nextDeny ||
        agentCapture != nextCapture) {
      automation.cancel();
      agentAllow = std::move(nextAllow);
      agentDeny = std::move(nextDeny);
      agentCapture = std::move(nextCapture);
      if (!dirty)
        send(message(L"agentScopeChanged"));
    }
  }
  std::optional<Automation::Target> agentTarget(uint64_t id) const {
    if (!approved || !(rights & zeph::Inspect) || agentAllow.empty())
      return {};
    auto it = live.find(id);
    if (it == live.end())
      return {};
    auto &l = it->second;
    auto &s = l.source;
    auto app = catalog.apps.find(s.app);
    if (app == catalog.apps.end() || s.menu || !current(s) ||
        blocked(app->second, rules) || blocked(app->second, agentDeny))
      return {};
    auto image = applicationImage(s, app->second, agentDeny);
    if (!image || !agentAllow.contains(image->path))
      return {};
    const auto &identity = image->path;
    const auto &content = image->content;
    DWORD affinity{};
    const bool known = GetWindowDisplayAffinity(s.window, &affinity) != FALSE;
    if ((known && affinity != WDA_NONE) ||
        (!known && (GetWindowLongPtrW(s.window, GWL_EXSTYLE) & WS_EX_LAYERED)))
      return {};
    const bool canWrite =
        (rights & zeph::Automate) && gate.agentMayWrite(GetTickCount64()) &&
        keys.empty() && buttons.empty() && IsWindowEnabled(s.window);
    return Automation::Target{s,
                              id,
                              l.geometry,
                              epoch,
                              bool(!content.window &&
                                   (rights & zeph::CaptureWindow) &&
                                   agentCapture.contains(identity)),
                              canWrite,
                              content};
  }
  void agentRequest(const J &j, uint64_t op) {
    auto deny = [&](const wchar_t *why) { send(Automation::failure(op, why)); };
    if (transferView || gate.explicitPause() ||
        !zeph::granted(rights, zeph::Inspect))
      return deny(L"denied");
    try {
      updateAutomationPolicy();
      auto req = j.GetNamedObject(L"request");
      auto action = req.GetNamedString(L"action");
      if (action == L"windows") {
        refresh();
        JsonArray rows;
        bool truncated = false;
        for (auto &[id, l] : live) {
          auto target = agentTarget(id);
          if (!target)
            continue;
          if (rows.Size() >= 96) {
            truncated = true;
            break;
          }
          const auto &s = l.source;
          J item;
          num(item, L"id", id);
          num(item, L"geometry", l.geometry);
          str(item, L"title", std::wstring_view(s.title).substr(0, 160));
          str(item, L"app",
              std::wstring_view(catalog.apps.at(s.app).name).substr(0, 80));
          str(item, L"display", s.display);
          num(item, L"width", s.rect.right - s.rect.left);
          num(item, L"height", s.rect.bottom - s.rect.top);
          num(item, L"dpi", s.dpi);
          item.Insert(L"foreground", JsonValue::CreateBooleanValue(
                                         s.window == GetForegroundWindow()));
          item.Insert(L"capture",
                      JsonValue::CreateBooleanValue(target->capture));
          item.Insert(L"enabled",
                      JsonValue::CreateBooleanValue(IsWindowEnabled(s.window)));
          rows.Append(item);
        }
        J value;
        value.Insert(L"ok", JsonValue::CreateBooleanValue(true));
        value.Insert(L"windows", rows);
        value.Insert(L"truncated", JsonValue::CreateBooleanValue(truncated));
        num(value, L"epoch", epoch);
        str(value, L"mode", fusion ? L"fusion" : L"desktop");
        send(Automation::result(op, value));
        return;
      }
      auto target = agentTarget(number(j, L"id"));
      if (!target || target->geometry != number(j, L"geometry"))
        return deny(L"denied-or-stale-window");
      if (!gate.accepts(number(j, L"inputVersion")))
        target->canWrite = false;
      else if (action == L"tree" && !target->canWrite &&
               (rights & zeph::Automate) && keys.empty() && buttons.empty() &&
               IsWindowEnabled(target->source.window)) {
        const auto now = GetTickCount64();
        if (auto left = gate.humanDelayLeft(now))
          target->refreshActionsAt = now + left;
      }
      if (action == L"activate") {
        if (!target->canWrite || !foreground(target->source.window) ||
            !current(target->source))
          return deny(L"activation-denied");
        J value;
        value.Insert(L"ok", JsonValue::CreateBooleanValue(true));
        num(value, L"id", target->id);
        send(Automation::result(op, value));
        return;
      }
      automation.begin(op, *target, req, [this](J value) { send(value); });
    } catch (const winrt::hresult_error &) {
      deny(L"invalid-request");
    }
  }

  zeph::VideoPolicy policy = zeph::chooseVideo(0, false, false, 30, 6000, true);
  std::unique_ptr<zeph::StillPublisher> detail;
  bool videoClient{};
  zeph::CodecChoice codecChoice = zeph::CodecChoice::Software;
  unsigned rateRequested{}, requestedChroma{420}, rateLimit{120};
  uint64_t pictureRequest{};
  bool decoderAvc{true}, decoderHevc{}, decoder10{}, decoderChroma{}, requestHdr{};
  struct MonitorSample {
    Capture::Display state;
    Clock::time_point next{};
    std::future<Capture::Display> pending;
    VirtualDisplay::Info info;
    Clock::time_point nextInfo{};
    std::wstring display;
    RECT rect{};
    UINT dpi{};
    bool primary{};
  };
  std::map<HMONITOR, MonitorSample> colorProfiles;
  unsigned streamCeiling(const Live &l, unsigned planned) const {
    // A bootstrap keyframe may raise the sender's nominal rate. Never
    // override an explicit limit, including one set for a single app.
    if (auto requested = l.picture.requestedRate(rateRequested);
        requested == 30 || requested == 60 || requested == 120)
      planned = std::min({planned, requested, rateLimit});
    if (zeph::wideChroma(l.codec))
      planned = std::min(planned, chromaLimit(l));
    if (l.display.hz)
      planned = std::min(planned, l.display.hz);
    return planned;
  }
  void pictureFields(J &row, const Live &l) const {
    using V = zeph::VideoCodec;
    num(row, L"chroma", l.codec == V::Vp9_444 ? 444 : l.codec == V::Vp9_422 ? 422 : 420);
    str(row, L"pictureCodec", zeph::wideChroma(l.codec) ? L"VP9" :
        l.codec == V::Hevc10 || l.codec == V::Hevc ? L"HEVC" :
        l.avc ? L"H.264" : L"VP8");
    row.Insert(L"advanced", JsonValue::CreateBooleanValue(l.codec != V::VP8));
    row.Insert(L"screenHDR", JsonValue::CreateBooleanValue(l.display.hdr));
    row.Insert(L"hdr", JsonValue::CreateBooleanValue(l.format == Capture::Format::PQ10));
    row.Insert(L"mapped", JsonValue::CreateBooleanValue(l.format == Capture::Format::ToneMap));
    row.Insert(L"colorFailed", JsonValue::CreateBooleanValue(l.colorFailed));
    if (l.display.peak > 0 && l.display.peak <= 10000)
      num(row, L"peakNits", l.display.peak);
    if (l.display.bits)
      num(row, L"displayBits", l.display.bits);
    if (l.display.hz)
      num(row, L"displayHz", l.display.hz);
    num(row, L"streamCeiling", streamCeiling(l, streamPolicy(l).hz));
    if (l.picture.rate != 1)
      num(row, L"appRate", l.picture.rate);
    num(row, L"wideLimit", chromaLimit(l));
  }
  static Capture::Format captureFormat(const Live &l) {
    if (!l.display.hdr || l.colorFailed)
      return Capture::Format::SDR;
    return l.codec == zeph::VideoCodec::Hevc10 ? Capture::Format::PQ10 : Capture::Format::ToneMap;
  }
  const Capture::Display &monitorColor(HMONITOR monitor) {
    const auto now = Clock::now();
    auto &cache = colorProfiles[monitor];
    if (cache.next == Clock::time_point{}) {
      // Get the first color space before publishing. Subsequent DXGI queries
      // can stall during a display change, so keep them off the input path.
      cache.state = Capture::display(monitor);
      cache.next = now + 2500ms;
    } else if (cache.pending.valid()) {
      if (cache.pending.wait_for(0s) == std::future_status::ready) {
        try {
          cache.state = cache.pending.get();
        } catch (...) {
          // A transient display reconfiguration need not retire the stream.
        }
        cache.next = now + 2500ms;
      }
    } else if (now >= cache.next) {
      cache.next = now + 2500ms;
      try {
        std::packaged_task<Capture::Display()> read(
            [monitor] { return Capture::display(monitor); });
        cache.pending = read.get_future();
        std::thread(std::move(read)).detach();
      } catch (...) {
        cache.pending = {};
      }
    }
    return cache.state;
  }
  bool sameDesktopOutputs(const J &j, const std::wstring &selected, bool group) const {
    if (!personalDisplay() || fusion || layout.desktopMode() ||
        !zeph::granted(rights, zeph::Desktop | zeph::Layout)) return false;
    auto keys = j.GetNamedArray(L"resumeScreens", JsonArray{});
    if (!keys.Size() || keys.Size() > 32 || (keys.Size() > 1) != group) return false;
    std::set<std::wstring> expected;
    for (const auto &value : keys) {
      if (value.ValueType() != JsonValueType::String) return false;
      const auto key = value.GetString();
      if (key.empty() || key.size() > 128 || !expected.emplace(key.c_str()).second)
        return false;
    }
    const auto requested = *expected.begin();
    for (const auto &[_, entry] : live) {
      const auto &source = entry.source;
      if (source.window) continue;
      const auto key = VirtualDisplay::describe(source).desktopKey;
      if (!group && source.display != selected) {
        if (key == requested) return false;
        continue;
      }
      if (!expected.erase(key)) return false;
    }
    return expected.empty();
  }
  void describeScreen(J &j, const Source &s, bool single) {
    auto &sample = colorProfiles[s.monitor];
    const auto now = Clock::now();
    if (now >= sample.nextInfo) {
      // Only the presentation is cached. Mode changes and restoration
      // re-resolve and check the live output immediately before writing.
      sample.info = VirtualDisplay::describe(s);
      sample.nextInfo = now + (sample.info.desktopKey.empty() ? 1s : 5s);
      sample.display = s.display;
      sample.rect = s.rect;
      sample.primary = s.primary;
      sample.dpi = s.dpi;
    }
    const auto &info = sample.info;
    if (personalDisplay() && (rights & zeph::Layout) && !info.desktopKey.empty())
      str(j, L"displayKey", info.desktopKey);
    const bool native = info.virtualOutput && s.primary && single;
    const bool eligible = (rights & zeph::Layout) && info.virtualOutput && (!s.primary || native);
    j.Insert(L"virtualScreen", JsonValue::CreateBooleanValue(eligible));
    if (!info.virtualOutput)
      return;
    j.Insert(L"virtualOutput", JsonValue::CreateBooleanValue(true));
    j.Insert(L"nativeCanvas", JsonValue::CreateBooleanValue(native));
    str(j, L"adapter", info.name);
    if (eligible)
      str(j, L"virtualKey", info.virtualKey);
    const auto &color = monitorColor(s.monitor);
    num(j, L"refreshHz", color.hz ? color.hz : info.hz);
    JsonArray rates;
    for (unsigned hz : info.refreshRates)
      rates.Append(JsonValue::CreateNumberValue(hz));
    j.Insert(L"refreshRates", rates);
    if (color.hdrKnown)
      j.Insert(L"hdrSupported", JsonValue::CreateBooleanValue(color.hdrSupported));
    j.Insert(L"hdrActive", JsonValue::CreateBooleanValue(color.hdr));
  }
  void checkDisplay(Live &l) {
    auto monitor = l.source.monitor ? l.source.monitor :
        MonitorFromWindow(l.source.window, MONITOR_DEFAULTTONEAREST);
    if (!monitor)
      return;
    const auto &sample = monitorColor(monitor);
    const bool changed = sample.hdr != l.display.hdr || sample.white != l.display.white ||
                         (l.display.monitor && l.display.monitor != monitor && l.colorFailed);
    if (sample.hz != l.display.hz)
      l.configuredHz = 0;
    l.display = sample;
    if (!changed)
      return;
    l.hardwareRetried = l.softwareFallback = l.avcRejected = l.colorFailed = false;
    if (l.track) {
      auto interest = l.interest;
      stopTrack(l);
      l.interest = interest;
      l.retry = {};
    }
  }
  zeph::VideoCodec preferredCodec(const Live &l, bool retryHardware) const {
    using V = zeph::VideoCodec;
    using C = zeph::CodecChoice;
    if ((l.softwareFallback && !retryHardware) || codecChoice == C::Software || l.source.menu)
      return V::VP8;
    const auto caps = zeph::videoCapabilities();
    const auto &r = l.source.rect;
    const int width = r.right - r.left, height = r.bottom - r.top;
    // XAML flyouts are owned windows, not necessarily #32768 menus. Keep
    // their alpha through the BGRA tone-map path for outline measurement
    // and backdrop composition. The parent can still use Main10.
    const bool hdr = requestHdr && l.display.hdr && !l.colorFailed &&
                     !isPopupSurface(l.source);
    const auto path = zeph::hardwarePath(
        codecChoice, (retryHardware || !l.avcRejected) && decoderAvc && caps.avc,
        decoderHevc && caps.hevc, hdr, decoder10 && caps.main10);
    const bool hardware = zeph::preferAvc(codecChoice, width + (width & 1), height + (height & 1),
                                          peer.localNetwork(), false, 0);
    if (hardware && path == zeph::HardwarePath::Main10)
      return V::Hevc10;
    if (requestedChroma != 420 && decoderChroma && caps.chroma &&
        width >= 64 && height >= 64 && uint64_t(width) * height <= 4096u * 2304u)
      return requestedChroma == 444 ? V::Vp9_444 : V::Vp9_422;
    if (!hardware)
      return V::VP8;
    if (path == zeph::HardwarePath::Avc)
      return V::HardwareAvc;
    return path == zeph::HardwarePath::Hevc ? V::Hevc : V::VP8;
  }
  std::map<uint64_t, zeph::VideoCodec> planVideoTracks() {
    using V = zeph::VideoCodec;
    std::map<uint64_t, V> want;
    if (!videoClient || background)
      return want;
    const auto now = Clock::now();
    const auto front = GetForegroundWindow();
    auto active = [&](const Live &l) {
      return l.interest && (l.id == inputSource || l.interest == 3 ||
             (l.source.window && l.source.window == front) ||
             (!l.source.window && l.source.primary));
    };
    zeph::HardwarePool pool;
    for (auto &[id, l] : live) {
      const auto &s = l.source;
      if (s.window ? (!fusion || !(rights & zeph::Fusion) ||
                      !options.allowsFusionWindow(s, catalog.apps, rules))
                   : ((fusion && !preview) || !(rights & zeph::Desktop) ||
                      (!allScreens && s.display != display)))
        continue;
      if (l.interest)
        checkDisplay(l);
      if (active(l) || l.lastUse == Clock::time_point{})
        l.lastUse = now;
      // Hidden tracks keep their version so a later unhide is validated.
      // No new encoder is created for them.
      const bool pressing = l.track && l.id == inputSource &&
                            (!buttons.empty() || !keys.empty() || pointerKeys.any());
      const bool recover = l.softwareFallback && l.track && l.presented &&
          zeph::retryHardware(codecChoice == zeph::CodecChoice::Automatic && requestedChroma == 420,
                              l.hardwareRetried, l.colorFailed, l.interest,
                              !buttons.empty() || !keys.empty() || pointerKeys.any() ||
                                  now < l.responsiveUntil,
                              now - l.started);
      auto codec = l.interest && !pressing ? preferredCodec(l, recover) : l.codec;
      want.emplace(id, codec);
      if (l.track && l.avc && zeph::hardwareVideo(codec)) {
        const bool quiet = !l.interest || (s.window && l.presented && l.videoConfirmed &&
            now - l.lastFrame >= 1800ms && now - l.lastUse >= 1800ms &&
            now >= l.responsiveUntil);
        pool.reserve(id, active(l), uint64_t(l.lastUse.time_since_epoch().count()), quiet);
      }
    }
    // New foreground demand wins over unallocated background streams.
    for (bool foreground : {true, false})
      for (const auto &[id, codec] : want) {
        auto &l = live.at(id);
        if (zeph::hardwareVideo(codec) && l.interest && active(l) == foreground &&
            !pool.contains(id) && now >= l.retry &&
            (!l.track || !foreground || (buttons.empty() && keys.empty())))
          pool.reserve(id, foreground, uint64_t(l.lastUse.time_since_epoch().count()), false);
      }
    for (auto &[id, codec] : want) {
      auto &l = live.at(id);
      l.poolLimited = zeph::hardwareVideo(codec) && !pool.contains(id);
      if (l.poolLimited)
        codec = V::VP8;
      if (!l.track || codec == l.codec)
        continue;
      if (l.softwareFallback && zeph::hardwareVideo(codec)) {
        // Do not spend the one retry until the pool grants this surface
        // a real slot. Keep the old software picture while rebinding.
        l.hardwareRetried = true;
        l.softwareFallback = l.avcRejected = false;
      }
      if (!l.interest) {
        // Retire the encoder but keep the visibility token until unhide.
        peer.remove(l.track);
        l.avc = false;
        l.codec = V::VP8;
        continue;
      }
      if (l.capture && l.source.window && l.presented && current(l.source)) {
        l.previous = l.capture->windowRef();
        l.previousUntil = now + 1s;
      }
      auto level = l.interest;
      stopTrack(l);
      l.interest = level;
      l.retry = {};
    }
    return want;
  }
  void selectCodec(const J &msg) {
    const auto value = number(msg, L"codec");
    const auto choice = value <= 3 ? zeph::CodecChoice(value) : zeph::CodecChoice::Software;
    const auto sampling = number(msg, L"chroma");
    const auto chroma = sampling == 444 ? 444u : sampling == 422 ? 422u : 420u;
    const bool avc = msg.GetNamedBoolean(L"decodeAvc", true);
    const bool hevc = msg.GetNamedBoolean(L"decodeHevc", false);
    const bool ten = msg.GetNamedBoolean(L"decode10", false);
    const bool wide = msg.GetNamedBoolean(L"decodeChroma", false);
    const bool hdr = msg.GetNamedBoolean(L"hdr", false);
    pictureRequest = number(msg, L"pictureRequest");
    rateRequested = unsigned(std::min<uint64_t>(number(msg, L"rate"), 240));
    if (codecChoice == choice && requestedChroma == chroma &&
        decoderAvc == avc && decoderHevc == hevc &&
        decoder10 == ten && decoderChroma == wide && requestHdr == hdr)
      return;
    codecChoice = choice;
    requestedChroma = chroma;
    decoderAvc = avc;
    decoderHevc = hevc;
    decoder10 = ten;
    decoderChroma = wide;
    requestHdr = hdr;
    for (auto &[_, l] : live)
      l.hardwareRetried = l.softwareFallback = l.avcRejected = l.colorFailed = false;
    scan = {};
  }
  void useSoftware(Live &l) {
    // If automatic AVC initialization was rejected, try the other hardware
    // path once before committing this surface to VP8 for this selection.
    if (l.codec == zeph::VideoCodec::HardwareAvc &&
        codecChoice == zeph::CodecChoice::Automatic && decoderHevc &&
        zeph::videoCapabilities().hevc && !l.colorFailed) {
      l.avcRejected = true;
      auto level = l.interest;
      stopTrack(l);
      l.interest = level;
      l.retry = {};
      scan = {};
      return;
    }
    const auto level = l.interest;
    l.softwareFallback = true;
    stopTrack(l);
    l.interest = level;
    l.retry = {};
    scan = {};
    std::cout << "video fallback=VP8 source=" << l.id << "\n";
  }
  unsigned profile{}, customFps = 30, customKbps = 6000;
  bool useDetail = true, macBattery{}, detailEnabled{}, batteryLimited{}, macLowData{};
  bool routeLocal{}, routeUdp{};
  bool autoPicture(const Live &l) const {
    return !l.source.menu && !l.source.systemDialog &&
           (l.picture.preset == 7 ? profile : l.picture.preset) == 6;
  }
  zeph::VideoPolicy streamPolicy(const Live &l) const {
    const auto base = l.picture.custom() && fusion && l.source.window &&
                      !l.source.menu && !l.source.systemDialog
        ? l.picture.choose(profile, rateRequested, routeLocal, routeUdp, batteryLimited,
                           customFps, customKbps, useDetail)
        : policy;
    const bool autoHz = l.picture.requestedRate(rateRequested) == 0;
    return l.activity.adapt(base, autoPicture(l), autoHz, routeLocal, routeUdp, batteryLimited,
                            Clock::now() < l.responsiveUntil, macLowData,
                            l.source.window && l.interest == 2);
  }
  Clock::time_point nextReport{}, nextSendSample{}, powerCheck{};
  bool senderChanges{};
  unsigned pollHz{};
  static unsigned chromaLimit(const Live &l) {
    auto r = l.source.rect;
    auto pixels = int64_t(r.right - r.left) * (r.bottom - r.top);
    return pixels > 2560 * 1440 ? 15u : pixels > 1920 * 1080 ? 30u : 60u;
  }
  void configureSender(Live &l, bool background) {
    const auto plan = streamPolicy(l);
    const auto r = l.source.rect;
    auto hz = plan.senderHz(r.right - r.left, r.bottom - r.top,
                                    (rights & zeph::Input) && peer.localNetwork() &&
                                        peer.udpPath(),
                                    l.avc, l.videoConfirmed);
    hz = streamCeiling(l, hz);
    auto result = peer.updateVideo(l.track, hz, plan.kbps, background);
    l.configuredHz = result.value_or(false) ? hz : 0;
    if (!result.has_value()) {
      l.configureDue = senderChanges = true;
      return;
    }
    l.configuredBackground = background;
    zeph::traceVideo("sender_config", " track=", l.track, " nominal=", hz,
                     " capture=", plan.hz, " kbps=", plan.kbps,
                     " confirmed=", l.videoConfirmed, " ok=", l.configuredHz != 0);
  }
  // Submit at most one change per turn, foreground first. A slow encoder
  // must not block another sender, the next heartbeat or a change of focus.
  void rebalanceSenders(uint64_t preferred, bool reporting) {
    if (!reporting && !senderChanges)
      return;
    auto isBackground = [preferred](const Live &l) {
      return preferred && preferred != l.track && l.source.window &&
             !l.source.menu && !l.source.systemDialog && l.interest < 3;
    };
    Live *next = nullptr;
    senderChanges = false;
    for (auto &[_, l] : live) {
      if (!l.track || !l.interest)
        continue;
      if (reporting && (!l.configuredHz || l.configuredBackground != isBackground(l)))
        l.configureDue = true;
      if (!l.configureDue)
        continue;
      if (peer.updatingVideo(l.track)) {
        senderChanges = true;
        continue;
      }
      if (next)
        senderChanges = true;
      if (!next || l.track == preferred)
        next = &l;
    }
    if (!next)
      return;
    if (!reporting && peer.controlPending()) {
      senderChanges = true;
      return;
    }
    next->configureDue = false;
    configureSender(*next, isBackground(*next));
    timing.completed("sender");
  }
  void changeVideo(bool selectionChanged = false) {
    SYSTEM_POWER_STATUS power{};
    auto onBattery = GetSystemPowerStatus(&power) && power.ACLineStatus == 0;
    const bool powerChanged = batteryLimited != (onBattery || macBattery);
    const bool routeChanged = routeLocal != peer.localNetwork() || routeUdp != peer.udpPath();
    routeLocal = peer.localNetwork();
    routeUdp = peer.udpPath();
    batteryLimited = onBattery || macBattery;
    rateLimit = !peer.udpPath() ? 30u : onBattery || macBattery ||
                    !peer.localNetwork() ? 60u : 120u;
    const auto previous = policy;
    policy =
        zeph::interactiveVideo(profile, peer.localNetwork(), peer.udpPath(), onBattery || macBattery,
                          customFps, customKbps, useDetail);
    policy = zeph::withFrameRate(policy, rateRequested, peer.localNetwork(), peer.udpPath(),
                                 onBattery || macBattery, profile == 5);
    // A periodic power/route refresh must not reconfigure all encoders
    // when the negotiated limits are unchanged.
    // Auto and Balanced can have identical global defaults on the WAN.
    // Their live windows can still differ (video motion, battery or data saver).
    if (!(previous == policy) || powerChanged || routeChanged || selectionChanged)
      for (auto &[_, l] : live) {
        if (routeChanged) {
          l.activity = {};
          l.pacing = {};
          l.sendDelay = {};
          l.sendWindow = {};
        }
        l.configuredHz = 0;
        if (l.track && l.interest) l.configureDue = senderChanges = true;
        if (detail && l.track && !streamPolicy(l).stillDelay) {
          detail->forget(l.track);
          l.observingStill = false;
          l.repeat = {};
        }
      }
    // A global Smooth preset can coexist with one Office window. Keep one
    // detail channel and admit individual tracks using their own policy.
    bool enabled = videoClient && useDetail;
    if (enabled) {
      if (!detail)
        try {
          detail = std::make_unique<zeph::StillPublisher>(
              peer.port(zeph::Stream::Detail));
        } catch (...) {
        }
      if (detail) {
        // Lossless detail uses the same underlying TCP stream as input.
        // Leave room for initial keyframes and the first control round trip.
        if (peer.streamRelay())
          detail->profile(std::max(1500u, policy.stillDelay),
                          std::min(96u, policy.stillKiB));
        else
          detail->profile(policy.stillDelay, policy.stillKiB);
      }
    }
    enabled = enabled && bool(detail);
    if (detailEnabled != enabled) {
      for (auto &[_, l] : live) {
        if (!l.track)
          continue;
        if (!enabled && detail)
          detail->forget(l.track);
        l.observingStill = false;
      }
      if (!enabled)
        send(message(L"detailReset"));
      else
        scan = {};
      // Keep the sequence space for the lifetime of the connection.
      detailEnabled = enabled;
    }
  }
  bool mediaCommand(const std::wstring &action, const J &j, uint64_t op) {
#ifdef ZP_WINDOWS_QUICK
    if (action == L"connectionCheck") {
      auto now = Clock::now();
      if (!checkup && now >= nextCheck && mayCheckWindows() && number(j, L"request")) {
        nextCheck = now + 750ms;
        checkEpoch = epoch;
        checkTicket = number(j, L"request");
        checkup = zeph::health::inspectWindows();
      }
      return true;
    }
#endif
    if (action == L"media") {
      videoClient = true;
      const auto oldProfile = profile, oldRate = rateRequested;
      selectCodec(j);
      profile = unsigned(std::min<uint64_t>(number(j, L"profile"), 6));
      customFps = unsigned(std::min<uint64_t>(number(j, L"fps"), 240));
      customKbps = unsigned(std::min<uint64_t>(number(j, L"kbps"), 64000));
      useDetail = j.GetNamedBoolean(L"detail", true);
      macBattery = j.GetNamedBoolean(L"battery", false);
      const auto lowData = j.GetNamedBoolean(L"lowData", false);
      if (lowData != macLowData) {
        macLowData = lowData;
        if (!routeLocal)
          for (auto &[id, l] : live)
            if (autoPicture(l)) l.configureDue = senderChanges = true;
      }
      changeVideo(oldProfile != profile || oldRate != rateRequested);
      return true;
    }
    if (action == L"verifyStill") {
      zeph::StillId key{number(j, L"track"), number(j, L"serial")};
      if (detail && detail->confirm(key)) {
        zeph::traceVideo("still", " track=", key.track, " rev=", key.revision);
        auto result = message(L"still");
        num(result, L"track", key.track);
        num(result, L"serial", key.revision);
        send(result);
      }
      return true;
    }
    if (action == L"report") {
      if (videoClient) {
        auto reply = message(L"report");
        num(reply, L"op", op);
        send(reply);
      }
      return true;
    }
    if (action == L"videoDelay") {
      auto it = live.find(number(j, L"id"));
      const auto lag = j.GetNamedNumber(L"extraMs", -1);
      const bool recovered = j.GetNamedBoolean(L"recovered", false);
      if (!videoClient || it == live.end() ||
          !(peer.localNetwork() || peer.streamRelay() || peer.nonLocalUdp()) ||
          gate.waitingForLink() ||
          gate.version() != number(j, L"inputVersion") ||
          !(lag >= 0 && lag <= 5000 && lag == std::floor(lag)))
        return true;
      auto &l = it->second;
      if (l.interest >= 2 && l.presented && l.track &&
          l.track == number(j, L"track") &&
          l.geometry == number(j, L"geometry")) {
        const auto now = Clock::now();
        const bool local = peer.localNetwork() && peer.udpPath();
        if (recovered) {
          if ((local || (l.avc && peer.udpPath())) &&
              l.pacing.recovered(unsigned(lag), now, local))
            timing.recovered(l.track, unsigned(lag));
        } else if (lag >= zeph::videoDelayThresholdMs) {
          l.pacing.feedback(unsigned(lag), now, local);
          ++l.delayReports;
        }
      }
      return true;
    }
    if (action == L"videoSeen" || action == L"videoFallback") {
      auto it = live.find(number(j, L"id"));
      if (!videoClient || it == live.end())
        return true;
      auto &l = it->second;
      if (l.codec == zeph::VideoCodec::VP8 || !l.interest || l.track != number(j, L"track") ||
          l.geometry != number(j, L"geometry"))
        return true;
      if (action == L"videoSeen") {
        l.videoConfirmed = true;
        if (l.configuredHz && l.configuredHz != streamCeiling(l, streamPolicy(l).hz))
          l.configureDue = senderChanges = true;
      } else {
        useSoftware(l);
      }
      return true;
    }
    if (action != L"visibility")
      return false;
    auto it = live.find(number(j, L"id"));
    if (!videoClient || it == live.end() || !j.HasKey(L"level"))
      return true;
    auto &l = it->second;
    auto level = number(j, L"level");
    if (level > 3 || !l.track || l.track != number(j, L"track") ||
        l.geometry != number(j, L"geometry"))
      return true;
    if (personalDisplay() && fusion && l.source.window && !l.source.menu && !l.source.systemDialog &&
        j.HasKey(L"windowProfile") && j.HasKey(L"windowRate")) {
      const auto next = zeph::WindowPicture::bounded(number(j, L"windowProfile"),
                                                     number(j, L"windowRate"));
      if (l.picture != next) {
        l.picture = next;
        l.activity = {};
        l.configureDue = senderChanges = true;
        l.cadence = {};
        if (detail && !streamPolicy(l).stillDelay) {
          detail->forget(l.track);
          l.observingStill = false;
          l.repeat = {};
        }
      }
    }
    if (l.interest != level) {
      const auto before = l.interest;
      l.interest = unsigned(level);
      if (l.source.window && l.activity.playback && autoPicture(l))
        l.configureDue = senderChanges = true;
      if (level == 3) {
        // AppKit can report a new key window before Windows switches focus.
        if (l.configuredBackground)
          l.configureDue = senderChanges = true;
        l.lastUse = Clock::now();
        if (l.poolLimited)
          scan = {};
      }
      l.cadence = {};
      l.localTail = false;
      if (level < 2) {
        l.pacing = {};
        l.sendDelay = {};
        l.sendWindow = {};
        l.scrolling = {};
      }
      if (!level) {
        if (inputSource == l.id)
          release("hidden");
        if (detail)
          detail->forget(l.track);
        peer.idle(l.track);
        l.capture.reset();
        l.presented = false;
      } else if (!before) {
        // Never let a queued pre-hide RTP frame count as the wake frame.
        stopTrack(l);
        l.interest = unsigned(level);
        l.retry = {};
        scan = {};
      } else if (level >= 2 && before == 1) {
        // Merely uncovered. Unlike a minimized window, the same WGC
        // source and permission stayed live throughout the occlusion.
        if (!detail || !detail->uncover({l.track, number(j, L"stillSerial")}))
          l.repeat = {};
      }
    }
    return true;
  }
  void reportMedia(uint64_t preferredTrack) {
    if (!videoClient)
      return;
    auto now = Clock::now();
    if (now >= powerCheck || (now >= nextReport &&
        (routeLocal != peer.localNetwork() || routeUdp != peer.udpPath()))) {
      changeVideo();
      powerCheck = now + 20s;
    }
    auto resume = [this](auto key) {
      auto j = message(L"resumeVideo");
      num(j, L"track", key.track);
      num(j, L"serial", key.revision);
      send(j);
    };
    if (detail && !detail->tick(resume, preferredTrack)) {
      detail.reset();
      detailEnabled = false;
      send(message(L"detailReset"));
    }
    timing.completed("detail");
    rebalanceSenders(preferredTrack, now >= nextReport);
    // Query only while the user is operating the active publication or
    // while its queue is draining. Do not send extra reports to the viewer.
    auto active = live.find(inputSource);
    if (preferredTrack && (active == live.end() || active->second.track != preferredTrack))
      active = std::find_if(live.begin(), live.end(), [=](const auto &entry) {
        return entry.second.track == preferredTrack;
      });
    // A playing video can congest the WLAN with no keyboard or mouse
    // activity. Monitor that foreground stream while frames are changing.
    const bool monitor = active != live.end() && active->second.track &&
                         active->second.interest >= 2 &&
                         (now < active->second.responsiveUntil ||
                          (active->second.presented && peer.udpPath() &&
                           now - active->second.lastFrame <= 250ms) ||
                          active->second.pacing.sendingSlowly(now));
    // Consume a completed sample on the next host poll. Waiting for
    // another statistics request adds a full interval to backpressure.
    if (monitor) {
      auto &l = active->second;
      const auto mean = peer.takeSendDelay(l.track, l.sendWindow, now);
      if (mean >= 0) {
        l.pacing.sender(mean, now, peer.localNetwork() && peer.udpPath());
        zeph::traceVideo("queue", " track=", l.track, " ms=", mean,
                         " cap=", l.pacing.limit(streamPolicy(l).hz, now));
      }
    }
    if (now < nextReport && (!monitor || now < nextSendSample))
      return;
    nextSendSample = now + zeph::SendWindow::period;
    auto stats = peer.statistics(now >= nextReport);
    timing.completed("sample");
    if (now < nextReport)
      return;
    nextReport = now + 1s;
    auto report = message(L"videoStats");
#ifdef ZP_WINDOWS_QUICK
    // The temporary desktop shows the local confirmation. It may observe
    // an existing offer but may never create a new offer.
    if (offeredRelease && workspace && approved && linked && linkedGrant.personal() &&
        !retained && !watch && !agentSession && !background && !transferView && !closing &&
        (rights & zeph::Input) && !workspace->cancel && !workspace->grantRevoked) {
      std::lock_guard lock(workspace->versionMutex);
      if (workspace->releaseOp == offeredRelease && !workspace->releaseStep.empty()) {
        num(report, L"releaseOp", offeredRelease);
        str(report, L"releaseStep", to_hstring(workspace->releaseStep));
        num(report, L"releasePercent", workspace->releasePercent);
        if (workspace->releaseStep == "downloading") {
          num(report, L"releaseSpeed", workspace->releaseSpeed);
          num(report, L"releaseSecondsLeft", workspace->releaseSecondsLeft);
          report.Insert(L"releaseResuming", JsonValue::CreateBooleanValue(workspace->releaseResuming));
        }
        if (workspace->releaseStep == "dismissed" || workspace->releaseStep == "busy" ||
            workspace->releaseStep == "wizard")
          offeredRelease = 0;
      }
    }
#endif
    if (firstSubmit >= 0) {
      const auto &p = peer.startup();
      J start;
      num(start, L"gather", p.gather);
      num(start, L"relay", p.relay);
      num(start, L"local", p.local);
      num(start, L"remote", p.remote);
      num(start, L"route", p.route);
      num(start, L"channel", p.channel);
      num(start, L"verified", p.verified);
      num(start, L"granted", acceptedAt);
      num(start, L"capture", firstReadback);
      num(start, L"submit", firstSubmit);
      report.Insert(L"startup", start);
    }
    num(report, L"fps", policy.hz);
    num(report, L"pictureRequest", pictureRequest);
    num(report, L"rateLimit", rateLimit);
    const auto capabilities = zeph::videoCapabilities();
    report.Insert(L"encodeChroma", JsonValue::CreateBooleanValue(capabilities.chroma));
    report.Insert(L"encodeHevc", JsonValue::CreateBooleanValue(capabilities.hevc));
    report.Insert(L"encode10", JsonValue::CreateBooleanValue(capabilities.main10));
    report.Insert(L"encodeAvc", JsonValue::CreateBooleanValue(capabilities.avc));
    num(report, L"kbps", policy.kbps);
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
      num(report, L"resident", memory.WorkingSetSize);
    FILETIME started{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &started, &exited, &kernel,
                        &user)) {
      auto count = [](FILETIME t) {
        return (uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime;
      };
      num(report, L"cpuMs", double(count(kernel) + count(user)) / 1e4);
    }
    const auto reportAt = GetTickCount64();
    num(report, L"time", reportAt);
    JsonArray rows;
    for (auto &[id, l] : live) {
      if (!l.track)
        continue;
      if (l.codec != zeph::VideoCodec::VP8 && l.interest && !l.videoConfirmed &&
          l.videoDeadline != Clock::time_point{} && now > l.videoDeadline) {
        useSoftware(l);
        continue;
      }
      auto s = detail ? detail->stats(l.track) : zeph::StillStats{};
      J row;
      num(row, L"track", l.track);
      num(row, L"captured", l.captures);
      num(row, L"inputToFrame", l.inputToFrame);
      num(row, L"delayReports", l.delayReports);
      num(row, L"pushed", l.pushed);
      num(row, L"repeat", l.repeated);
      num(row, L"detailBytes", s.bytes);
      num(row, L"exact", s.commits);
      if (detailEnabled && l.format != Capture::Format::PQ10 &&
          (s.commits || s.retries))
        num(row, L"stillRetries", s.retries);
      num(row, L"interest", l.interest);
      row.Insert(L"avc", JsonValue::CreateBooleanValue(l.avc));
      pictureFields(row, l);
      row.Insert(L"poolLimited", JsonValue::CreateBooleanValue(l.poolLimited));
      row.Insert(L"fallback",
                 JsonValue::CreateBooleanValue(l.softwareFallback || l.poolLimited));
      num(row, L"target", l.interest ? l.target : 0u);
      if (l.yielding && l.interest)
        row.Insert(L"yielding", JsonValue::CreateBooleanValue(true));
      const auto windows = l.sendWindow.takeSummary(now);
      if (l.interest >= 2 && windows.count) {
        num(row, L"shortSendPeakMs", windows.peakMs);
        num(row, L"shortSendSamples", windows.count);
      }
      row.Insert(L"configured", JsonValue::CreateBooleanValue(l.configuredHz != 0));
      const auto before = streamPolicy(l);
      const bool slow = l.pacing.sendingSlowly(now) || l.pacing.limit(60, now) < 45;
      l.activity.sample(slow, now < l.responsiveUntil || l.scrolling.active(now),
                        l.interest >= 2 && !l.yielding && autoPicture(l),
                        l.source.window && l.interest == 2);
      const auto plan = streamPolicy(l);
      if (before.hz != plan.hz || before.kbps != plan.kbps) {
        l.configureDue = senderChanges = true;
        l.cadence = {};
      }
      if (l.picture.custom() || autoPicture(l)) {
        num(row, L"windowRate", plan.hz);
        num(row, L"windowKbps", plan.kbps);
        num(row, L"activityKind", l.activity.kind(autoPicture(l), batteryLimited,
                                                 now < l.responsiveUntil, macLowData && !routeLocal));
      }
      bool measured = false;
      for (auto &m : stats)
        if (m.track == l.track) {
          if (l.interest >= 2) {
            timing.sender(m, l.avc, l.reduced, l.target, l.captures, l.pushed,
                          l.repeated, windows, reportAt);
            measured = true;
            const double mean = l.sendDelay.observe(m.packets, m.packetDelayMs);
            if (mean >= 0 && mean <= 60000)
              num(row, L"packetSendMs", mean);
            if (m.targetKbps > 0 && m.targetKbps <= 64000)
              num(row, L"encoderKbps", m.targetKbps);
          }
          num(row, L"encoded", m.frames);
          num(row, L"sent", m.delivered);
          num(row, L"bytes", m.bytes);
          num(row, L"width", m.width);
          num(row, L"height", m.height);
          num(row, L"encodeMs", m.codecMs);
          num(row, L"rtt", m.rttMs);
          num(row, L"lost", m.lost);
          num(row, L"efficient", m.efficient);
          str(row, L"codec", to_hstring(m.codec));
          str(row, L"encoder", to_hstring(m.implementation));
          str(row, L"limited", to_hstring(m.limited));
          break;
        }
      if (!measured)
        l.sendDelay = {};
      rows.Append(row);
      if (rows.Size() >= 96)
        break;
    }
    report.Insert(L"rows", rows);
    timing.completed("stats");
    send(report);
    timing.completed("report");
  }
  Clock::time_point nextBackgroundStart{};
  uint64_t backgroundCursor{};
  zeph::PointerState samplePointer() const {
    CURSORINFO info{sizeof(info)};
    if (background || !GetCursorInfo(&info) || info.flags != CURSOR_SHOWING)
      return {};
    const auto point = info.ptScreenPos;
    const HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
    if (!hit || panel.owns(hit))
      return {};
    // A monitor preview and a window can cover the same point. Prefer the
    // focused monitor during desktop control, otherwise the exact top window.
    const Live *choice = nullptr;
    for (const auto &[id, l] : live) {
      const auto &s = l.source;
      if (!l.track || !l.capture || !l.presented || !l.interest ||
          !PtInRect(&s.rect, point))
        continue;
      if (s.window) {
        if (!fusion || !(rights & zeph::Fusion) || hit != s.window ||
            !current(s) || !options.allowsFusionWindow(s, catalog.apps, rules))
          continue;
      } else if ((fusion && !preview) || !(rights & zeph::Desktop) ||
                 (!allScreens && display != s.display)) {
        continue;
      }
      if (id == inputSource) {
        choice = &l;
        break;
      }
      if (!choice || s.window)
        choice = &l;
    }
    if (!choice)
      return {};
    const auto &r = choice->source.rect;
    return zeph::pointerState(
        choice->id, choice->track, choice->geometry, gate.version(),
        zeph::systemPointer(info.hCursor),
        gate.paused() || !(rights & zeph::Input) ||
            choice->restricted.value_or(false),
        (double(point.x - r.left) + .5) / (r.right - r.left),
        (double(point.y - r.top) + .5) / (r.bottom - r.top));
  }
  void sendPointer() {
    const auto now = Clock::now();
    if (!separatePointer || now < pollPointer)
      return;
    pollPointer = now + 32ms;
    const auto current = samplePointer();
    if (current == lastPointer && (!current.id || now < repeatPointer))
      return;
    repeatPointer = now + 1s;
    lastPointer = current;
    auto j = message(L"pointer");
    num(j, L"inputVersion", gate.version());
    num(j, L"id", current.id);
    if (current.id) {
      num(j, L"track", current.track);
      num(j, L"geometry", current.geometry);
      num(j, L"shape", unsigned(current.shape));
      j.Insert(L"observing", JsonValue::CreateBooleanValue(current.observing));
      if (current.observing) {
        num(j, L"x", current.x);
        num(j, L"y", current.y);
      }
    }
    send(j);
  }
  void feedVideo() {
    // A large background copy must not sit in front of the user's
    // current input target when both frames are due in the same poll.
    const auto foreground = GetForegroundWindow();
    auto preferred = live.end();
    uint64_t playbackTrack{}, playbackArea{};
    unsigned playbackHz{};
    unsigned visible = 0;
    pollHz = 0;
    for (auto it = live.begin(); it != live.end(); ++it) {
      const auto &l = it->second;
      if (!l.track || !l.interest)
        continue;
      ++visible;
      // The global profile may be Economy while a single editor is set
      // to 120 fps. Use the active capture budget, not an unrelated cap.
      if (l.interest >= 2 && l.capture && !l.yielding)
        pollHz = std::max(pollHz, l.target ? l.target : policy.hz);
      // Keep one visible player smooth next to a document. Never promote
      // it to the foreground sender or override a competing input queue.
      if (l.interest == 2 && l.capture && l.avc && l.videoConfirmed && !l.yielding &&
          l.source.window && !l.source.owner && l.source.window != foreground &&
          it->first != inputSource && autoPicture(l)) {
        const auto hz = l.activity.backgroundRate(routeLocal, routeUdp, batteryLimited, macLowData);
        const auto area = uint64_t(l.activity.motion.width) * l.activity.motion.height;
        if (hz && area > playbackArea) {
          playbackTrack = l.track;
          playbackArea = area;
          playbackHz = hz;
        }
      }
      if (!l.capture ||
          (preferred != live.end() && preferred->first == inputSource))
        continue;
      if (it->first == inputSource ||
          (l.source.window && l.source.window == foreground) ||
          (l.interest == 3 &&
           (preferred == live.end() ||
            (!preferred->second.source.window && preferred->second.interest < 3))) ||
          (preferred == live.end() && !l.source.window &&
           (!allScreens || l.source.primary)))
        preferred = it;
    }
    const bool streamRelay = peer.streamRelay();
    timing.completed("before-video");
    const auto competingHz = preferred != live.end() && preferred->second.interest >= 2
                                 ? preferred->second.pacing.competingHz(Clock::now()) : 0u;
    auto submit = [&](auto &entry) {
      auto &[id, l] = entry;
      const auto plan = streamPolicy(l);
      auto now = Clock::now();
      if (!l.capture || !l.interest)
        return;
      // Track negotiation and the first Windows capture request overlap.
      // Never wait on an OS call, and never adopt a late item for a new HWND.
      try {
        if (!l.capture->ready()) {
          if (now - l.started > 3s) {
            stopTrack(l);
            l.retry = now + 1s;
            scan = {};
          }
          return;
        }
        if (!l.presented && l.source.window && !current(l.source)) {
          stopTrack(l);
          scan = {};
          return;
        }
      } catch (...) {
        if (l.format != Capture::Format::SDR) {
          l.colorFailed = true;
          useSoftware(l);
        } else {
          stopTrack(l);
          l.retry = now + 1s;
          scan = {};
        }
        return;
      }
      const bool backOff = competingHz && l.presented && l.videoConfirmed && l.interest == 2 &&
                           l.source.window && !l.source.owner && !l.source.menu &&
                           !l.source.systemDialog && preferred->first != id &&
                           l.source.window != foreground && id != inputSource &&
                           now >= l.responsiveUntil;
      // A click or clear queue must not wait for a 2 fps background timer.
      if (l.yielding && !backOff) {
        l.yielding = false;
        l.cadence = {};
      }
      // Do not line up background GPU readbacks ahead of a newly received
      // input batch. Keep occasional refreshes even during a long drag.
      if (visible > 1 && preferred != live.end() && preferred->first != id &&
          l.presented && now - l.lastFrame < 200ms && peer.controlPending())
        return;
      // A static WGC surface may only yield one image. Keep it in the
      // frame pool until this publication can send, instead of losing it
      // to SDP negotiation and then waiting for the 125 ms retry timer.
      if (!l.presented && now - l.started < 250ms && !peer.videoReady(l.track))
        return;
      const auto refreshPending = [&] {
        try {
          l.capture->latest();
        } catch (...) {
          stopTrack(l);
          l.retry = Clock::now() + 1s;
          scan = {};
        }
      };
      if (l.avc && peer.localNetwork() && peer.udpPath() &&
          zeph::waitingForFirstPicture(l.videoConfirmed, l.pushed, l.lastFrame, now)) {
        refreshPending();
        return;
      }
      if (!l.cadence.due(now)) {
        // Use the actual capture budget, including per-display caps. Only
        // refresh the pending WGC frame; no extra GPU copy or video packet.
        if (l.interest >= 2 && now < l.responsiveUntil && plan.hz >= 30) {
          const auto cap = l.pacing.limit(plan.hz, now);
          const auto hz = l.target ? std::min(l.target, cap) : cap;
          const bool wheel = inputSource == id && l.scrolling.preferRecent(now, hz);
          if (hz <= 30 && (!l.source.window || wheel || l.pacing.sendingSlowly(now)) &&
              (peer.localNetwork() || peer.nonLocalUdp()))
            refreshPending();
        }
        return;
      }
      const bool front = !l.source.window || foreground == l.source.window ||
                         inputSource == id;
      // Window discovery may start a dozen high-resolution keyframes at
      // once. Pace only new background sources, never a focused window.
      const bool transient = l.source.window && (l.source.menu || l.source.systemDialog ||
          (l.source.owner && l.source.owner == foreground));
      const bool paced = zeph::paceBackground(streamRelay, visible, front, l.interest, transient);
      // All monitors keep their normal desktop frame rate. Only their
      // first keyframe competes with the current display at connection.
      const bool lead = front && (l.source.window || preferred == live.end() ||
                                  preferred->first == id);
      const bool waitForLead = zeph::staggerFirstFrame(
          visible, lead, l.interest, l.source.owner || l.source.menu);
      if (!l.presented && (paced || waitForLead) && now < nextBackgroundStart) {
        l.lastFrame = now;
        return;
      }
      const bool starting = now - l.started < 1700ms;
      unsigned fps = now < l.responsiveUntil && front
                         ? plan.hz
                         : plan.foreground(l.interest, front,
                               !competingHz && l.track == playbackTrack ? playbackHz : 0u);
      if (starting && !paced && !(waitForLead && l.avc))
        fps = std::max(std::min(plan.hz, 24u), fps);
      fps = streamCeiling(l, fps);
      fps = l.pacing.limit(fps, now);
      l.yielding = backOff && fps > competingHz;
      if (l.yielding)
        fps = competingHz;
      l.target = fps;
      const bool afterInput = l.avc && front && l.interest >= 2 &&
                              now < l.responsiveUntil && fps >= 30;
      if (l.localTail && (!afterInput || !peer.localNetwork() || paced)) {
        l.localTail = false;
        l.repeat = l.lastFrame + zeph::videoRepeatDelay(starting, paced, false);
      }
      auto r = l.source.rect;
      auto width = r.right - r.left, height = r.bottom - r.top;
      try {
        const bool reduce = !zeph::wideChroma(l.codec) && l.format != Capture::Format::PQ10 &&
                            front && l.interest >= 2 &&
                            l.scrolling.reduce(now, width, height,
                                               peer.nonLocalUdp(), l.avc,
                                               plan.sharp);
        const bool restored = l.reduced && !reduce;
        const bool canRetry = !reduce && !l.avc && !starting && !paced && front &&
                              l.interest >= 2 && fps >= 30 && !plan.sharp &&
                              peer.nonLocalUdp();
        const bool nativeRetry = l.scrolling.takeNativeRetry(now, canRetry);
        const bool useStill = l.format != Capture::Format::PQ10 && detailEnabled &&
                              detail && plan.stillDelay;
        const bool refill = useStill && !l.observingStill && l.presented && l.interest >= 2 &&
                            !l.source.menu && !l.source.systemDialog && !l.restricted.value_or(true) &&
                            (!l.source.window || (current(l.source) && !isPopupSurface(l.source)));
        bool updated = false, resumed = false, outlineChanged = false;
        l.capture->frame(width, height, [&](auto pixels, int stride) {
          timing.completed("readback");
          if (firstReadback < 0)
            peer.startup().mark(firstReadback);
          ++l.captures;
          zeph::traceVideo("capture", " track=", l.track, " n=", l.captures);
          const bool high = l.format == Capture::Format::PQ10;
          const bool popup = !high && isPopupSurface(l.source);
          if (popup) {
            const bool blank = zeph::WindowCorners::isBlankPopup(
                pixels, width, height, stride);
            if (blank != l.blankPopup) {
              l.blankPopup = blank;
              outlineChanged = true;
            }
            if (blank) {
              l.cornerInsets.clear();
              l.cadence.captured(l.capture->sampleTime(), fps);
              return;
            }
          } else if (l.blankPopup) {
            l.blankPopup = false;
            outlineChanged = true;
          }
          if (!high && l.source.window) {
            auto shape = zeph::WindowCorners::measure(pixels, width, height,
                                                      stride, popup);
            outlineChanged |=
                l.cornerInsets != shape || (popup && l.captures == 1);
            if (l.cornerInsets != shape)
              l.cornerInsets = std::move(shape);
          }
          if (outlineChanged) {
            publishOutline(l);
            outlineChanged = false;
          }
          std::vector<uint8_t> menuScratch;
          const uint8_t *framePixels = pixels;
          int frameStride = stride;
          if (popup) {
            static bool cachedLight = true;
            static Clock::time_point themeChecked{};
            if (themeChecked == Clock::time_point{} ||
                now - themeChecked > 5s) {
              DWORD value = 1, size = sizeof(value);
              if (RegGetValueW(HKEY_CURRENT_USER,
                               L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                               L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr,
                               &value, &size) == ERROR_SUCCESS)
                cachedLight = value != 0;
              themeChecked = now;
            }
            framePixels = zeph::WindowCorners::compositeMenuBackdrop(
                pixels, width, height, stride, l.cornerInsets, cachedLight,
                menuScratch, frameStride);
          }
          l.observingStill = useStill;
          const bool changed = !useStill ||
              detail->observe(l.track, width, height, framePixels, frameStride, &resumed,
                              preferred != live.end() && preferred->first == id &&
                                  l.interest >= 2,
                              peer.streamRelay() ? std::max(1500u, plan.stillDelay) : plan.stillDelay,
                              peer.streamRelay() ? std::min(96u, plan.stillKiB) : plan.stillKiB);
          const bool waitingDuplicate =
              !changed && afterInput && !paced && fps == plan.hz &&
              peer.localNetwork() &&
              (l.localTail || l.operated != Clock::time_point{});
          const auto sample = l.capture->sampleTime();
          l.cadence.captured(sample, fps, waitingDuplicate);
          if (!changed)
            return;
          if (l.interest >= 2 && !l.yielding && autoPicture(l))
            l.activity.motion.observe(framePixels, width, height, frameStride, high);
          if (l.codec != zeph::VideoCodec::VP8 && !l.videoConfirmed &&
              l.videoDeadline == Clock::time_point{})
            l.videoDeadline = Clock::now() +
                (peer.localNetwork() && peer.udpPath() ? 2000ms : 4500ms);
          if (l.operated != Clock::time_point{} && l.operated <= sample) {
            auto elapsed = std::chrono::duration<double, std::milli>(
                               Clock::now() - l.operated)
                               .count();
            l.inputToFrame = elapsed < 1500. ? elapsed : -1;
            l.operated = {};
          }
          if (high) {
            if (!peer.pushP010(l.track, width + (width & 1), height + (height & 1),
                               reinterpret_cast<const uint16_t *>(pixels), stride / 2))
              throw std::runtime_error("P010 video frame");
          } else {
            peer.push(l.track, width, height, framePixels, frameStride, reduce);
          }
          zeph::traceVideo("push", " track=", l.track, " n=", l.captures,
                           " fps=", fps, " resumed=", resumed);
          l.reduced = reduce;
          l.scrolling.submitted(Clock::now(), restored, canRetry && !resumed);
          if (firstSubmit < 0)
            peer.startup().mark(firstSubmit);
          timing.completed("submit");
          if (l.nextPush.gesture) {
            if (l.nextPush.geometry == l.geometry &&
                l.nextPush.track == l.track)
              l.nextPush.record("push");
            l.nextPush = {};
          }
          updated = true;
          ++l.pushed;
        }, (rights & zeph::Input) && (visible > 1 || uint64_t(width) * height >= 1920u * 1080u),
           refill);
        timing.completed("frame");
        if (outlineChanged)
          publishOutline(l);
        if (l.capture->reading() || l.blankPopup)
          return;
        if (updated) {
          if (!l.presented && visible > 1) {
            const auto pixels = uint64_t(width) * height;
            if (paced || streamRelay)
              nextBackgroundStart = Clock::now() +
                  (streamRelay ? zeph::relayStartDelay(pixels)
                               : zeph::backgroundStartDelay(
                                     peer.localNetwork(), visible, plan.hz,
                                     plan.kbps, l.avc, pixels));
            else if (const auto gap = zeph::firstKeyframeGap(
                         peer.localNetwork(), visible, l.avc, pixels);
                     gap.count())
              nextBackgroundStart = Clock::now() + gap;
          }
          l.presented = true;
          l.lastFrame = Clock::now();
          // Never reissue input. A newer captured image always supersedes
          // the retry, and existing backlog or an exact still suppresses it.
          const auto delay = zeph::firstVideoRepeat(
              starting, paced, resumed && l.interest >= 2, afterInput,
              peer.localNetwork(), peer.nonLocalUdp());
          l.repeat = l.lastFrame + delay;
          l.localTail = delay == zeph::localTailDelay;
        } else if (l.presented &&
                   (restored || nativeRetry ||
                    zeph::videoRepeatDue(now, l.repeat, l.localTail, l.operated,
                                         fps))) {
          // A held, lossless image is already native. Never replace it with
          // a stale repeat, even if its video preview was downscaled.
          if (!detail || !detail->stats(l.track).held) {
            l.reduced = l.reduced && reduce;
            peer.repeat(l.track, l.reduced);
            l.scrolling.submitted(Clock::now(), restored, canRetry);
            zeph::traceVideo("repeat", " track=", l.track, " n=", l.captures,
                             " local_tail=", l.localTail, " native_retry=", nativeRetry);
            ++l.repeated;
          } else {
            l.reduced = false;
          }
          l.localTail = false;
          // Advance the next repeat, without increasing the stream's
          // steady-state repeat budget on a quiet WAN desktop.
          const auto base = nativeRetry && now < l.repeat ? l.repeat : Clock::now();
          // The first repeat can reach the viewer before the ordered
          // resume notice. Give an otherwise static screen one more turn.
          const bool waking = l.repeat == Clock::time_point{};
          l.repeat = base + zeph::videoRepeatDelay(starting, paced, waking);
        } else if (!l.presented && now - l.lastFrame > 3s) {
          stopTrack(l);
          l.retry = Clock::now() + 1s;
          scan = {};
        }
      } catch (...) {
        if (l.format != Capture::Format::SDR) {
          l.colorFailed = true;
          useSoftware(l);
          return;
        }
        stopTrack(l);
        l.retry = Clock::now() + 1s;
        scan = {};
      }
    };
    if (visible > 4) {
      const auto until = Clock::now() + (pollHz >= 90 ? 4ms : pollHz >= 60 ? 6ms : 10ms);
      zeph::captureTurn(live, preferred, backgroundCursor, submit, [&] {
        return Clock::now() >= until || peer.controlPending();
      });
    } else {
      zeph::captureFirst(live.begin(), live.end(), preferred, submit);
    }
    timing.completed("capture");
    // A Windows focus change does not always change AppKit visibility.
    // Promote only the selected stream without waiting up to one second
    // for stats. Old streams return to background on the usual sweep.
    const bool selected = preferred != live.end() && preferred->second.interest >= 2;
    if (selected && preferred->second.configuredBackground)
      preferred->second.configureDue = senderChanges = true;
    reportMedia(selected ? preferred->second.track : 0);
    timing.completed("stats");
  }

  bool startsAtDistance(const J &j, bool longOnly = false) const {
    auto it = live.find(inputSource);
    const auto x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
    if (it == live.end() || !(x >= 0 && x < 1 && y >= 0 && y < 1))
      return false;
    const auto &r = it->second.source.rect;
    POINT to{r.left + LONG(x * (r.right - r.left)),
             r.top + LONG(y * (r.bottom - r.top))};
    POINT step{};
    if (longOnly && !zeph::dragThresholdPoint(drag.origin, to, step))
      return false;
    return zeph::outsideDragThreshold(drag.origin, to) && drag.pressedLeaf &&
           WindowFromPoint(to) == drag.pressedLeaf;
  }

  bool stillAt(const Source &s, POINT expected) {
    POINT pos{};
    return (!s.window || (s.window == focus && current(s))) &&
           GetCursorPos(&pos) && pos.x == expected.x && pos.y == expected.y &&
           !destroyed.contains(drag.pressedLeaf) &&
           WindowFromPoint(pos) == drag.pressedLeaf &&
           GetAncestor(drag.pressedLeaf, GA_ROOT) == focus;
  }
  bool ownsDrag() const {
    GUITHREADINFO ui{sizeof(ui)};
    DWORD pid{};
    const auto thread = GetWindowThreadProcessId(focus, nullptr);
    return thread && GetGUIThreadInfo(thread, &ui) && ui.hwndActive == focus &&
           !ui.hwndMenuOwner && !ui.hwndMoveSize && ui.hwndCapture &&
           GetWindowThreadProcessId(ui.hwndCapture, &pid) && pid == focusPid;
  }
  bool sameDrag(const J &first, const J &next) const {
    if (number(next, L"op") <= number(first, L"op") ||
        !buttons.matches(pointerEdge(next)))
      return false;
    for (auto field : {L"epoch", L"track", L"geometry", L"inputVersion"})
      if (number(next, field) != number(first, field))
        return false;
    return true;
  }
  // Wait for a drop target only for an already completed burst, never
  // during continuous physical dragging. Preserve a real intermediate
  // move when present. No key, command or pulse may be overtaken.
  int dragBurst(const J &first) const {
    const J *last = &first, *up = selection.following();
    if (up && up->GetNamedString(L"action", L"") == L"move") {
      if (!sameDrag(first, *up))
        return 0;
      last = up;
      up = selection.following(2);
    }
    if (!up || up->GetNamedString(L"action", L"") != L"up" ||
        !sameDrag(*last, *up) ||
        last->GetNamedNumber(L"x", -1) != up->GetNamedNumber(L"x", -1) ||
        last->GetNamedNumber(L"y", -1) != up->GetNamedNumber(L"y", -1) ||
        !startsAtDistance(*last, true) || !ownsDrag())
      return 0;
    return last == &first ? 1 : 2;
  }
  bool finishMotion(const Source &s, const J &up) {
    const auto point = *drag.destination;
    drag.destination.reset();
    INPUT move{};
    if (!interactiveDesktop() || !stillAt(s, drag.last) ||
        WindowFromPoint(point) != drag.pressedLeaf ||
        !zeph::pointerMove(point, move) || !beforeInjection(up) || !focused() ||
        sendRemoteInput(1, &move) != 1)
      return false;
    drag.last = point;
    return true;
  }

  // Preserve control sequence order (including pulses) during the brief
  // Word selection or PowerPoint drop handoff. Check ownership again
  // before dispatch. Normal clicks and drags never enter this queue.
  void flushSelection(bool cancel = false) {
    if (!selection.waiting())
      return;
    using Step = zeph::SelectionInput<J>::Step;
    const auto &head = selection.front();
    const auto version = number(head, L"inputVersion");
    auto it = live.find(inputSource);
    const bool starting = selection.starting();
    const bool pointer =
        starting || selection.targeting() || selection.dropping();
    const bool owned = pointer ? buttons.size() == 1 && !buttons.local() &&
                                     buttons.matches(pointerEdge(head))
                               : buttons.empty();
    const bool same = !cancel && focused() && it != live.end() &&
                      inputSource == number(head, L"id") &&
                      epoch == number(head, L"epoch") && it->second.presented &&
                      !isInputRestricted(it->second) &&
                      it->second.track == number(head, L"track") &&
                      it->second.geometry == number(head, L"geometry") &&
                      keys.empty() && !pointerKeys.any() && owned &&
                      (rights & zeph::Input) && beforeInjection(head);
    GUITHREADINFO info{sizeof(info)};
    const auto thread =
        same && !pointer ? GetWindowThreadProcessId(focus, nullptr) : 0;
    bool known = thread && GetGUIThreadInfo(thread, &info) &&
                 info.hwndActive == focus && info.hwndFocus &&
                 GetAncestor(info.hwndFocus, GA_ROOT) == focus;
    const auto now = Clock::now();
    auto step = selection.sample(
        now, same, known ? reinterpret_cast<uintptr_t>(info.hwndFocus) : 0,
        info.hwndCapture || info.hwndMenuOwner || info.hwndMoveSize);
    if (step == Step::Wait)
      return;
    bool consumed = false;
    if (step == Step::Dispatch && (starting || selection.staged())) {
      auto &source = it->second.source;
      if (!stillAt(source, starting ? drag.origin : drag.last) ||
          (selection.staged() && !ownsDrag())) {
        step = Step::Cancel;
      } else if (starting) {
        const auto burst = dragBurst(head);
        if (zeph::PointerTrace::enabled())
          std::cout << "drag-burst moves=" << burst
                    << " wait_ms=" << selection.heldMs(now) << "\n";
        if (burst) {
          drag.single = burst == 1;
          control(head);
          drag.single = false;
          consumed = true;
          if (drag.moves && (drag.destination || burst == 2)) {
            selection.crossed(Clock::now());
            return;
          }
        }
      } else if (selection.targeting()) {
        const bool realMove = !drag.destination;
        bool arrived = false;
        if (realMove) {
          if (startsAtDistance(head, true)) {
            control(head);
            consumed = true;
            arrived = drag.moves == 2;
          }
        } else {
          arrived = finishMotion(source, head);
        }
        if (arrived) {
          if (zeph::PointerTrace::enabled())
            std::cout << "drag-target real=" << realMove
                      << " wait_ms=" << selection.heldMs(now) << "\n";
          selection.arrived(Clock::now(), realMove);
          return;
        }
        step = Step::Cancel;
      }
    }
    std::cout << (starting  ? "drag-start="
                  : pointer ? "drop="
                            : "selection=")
              << (step == Step::Dispatch ? "ready" : "cancelled")
              << " gap_ms=" << selection.gapMs()
              << " wait_ms=" << selection.heldMs(now) << "\n";
    auto batch = selection.take();
    if (consumed)
      batch.pop_front();
    // Invalidate the entire old generation on cancellation. An old key-up
    // or the rest of the same burst must never reach a different text box.
    if (step == Step::Cancel && gate.accepts(version)) {
      gate.invalidate();
      updateAccess(pointer ? "drop-cancelled" : "selection-cancelled");
    }
    // Only the first record was deferred for the press. Pass subsequent
    // bounded records through the usual ordering checks so a queued up
    // still follows the crossing. Never issue an additional press or up.
    bool first = !consumed;
    for (auto &record : batch) {
      if (first || !starting || step != Step::Dispatch)
        control(record);
      else
        receiveControl(std::move(record), 4096);
      first = false;
      if (closing)
        break;
    }
  }
  void receiveControl(J j, size_t bytes) {
    const auto action = j.GetNamedString(L"action", L"");
    if (selection.waiting()) {
      if (selection.room(bytes) && action != L"blur" && action != L"goodbye" &&
          action != L"activate" && action != L"down" && action != L"mode" &&
          action != L"display" && action != L"preview" &&
          action != L"background" && action != L"transferView" &&
          action != L"restoreAll" && action != L"prepareHD") {
        selection.append(std::move(j));
        return;
      }
      flushSelection(true);
    }
    const auto now = Clock::now();
    const bool letter =
        action == L"key" && selection.letter(now, number(j, L"vk"),
                                             j.GetNamedBoolean(L"down", false),
                                             buttons.empty() && keys.empty());
    const bool starting = action == L"move" && !drag.moves &&
                          selection.rapidStart(drag.start, now) &&
                          number(j, L"gesture") && startsAtDistance(j);
    const bool drop = action == L"up" && drag.moves &&
                      selection.rapidDrag(drag.start, drag.crossing, now);
    const bool pointer = (starting || drop) && buttons.size() == 1 &&
                         buttons.contains(0) &&
                         buttons.matches(pointerEdge(j)) && !buttons.local() &&
                         keys.empty() && !pointerKeys.any();
    if ((letter || pointer) && number(j, L"op") > lastControl &&
        selection.room(bytes) && number(j, L"epoch") == epoch &&
        inputSource == number(j, L"id") && (rights & zeph::Input) &&
        gate.accepts(number(j, L"inputVersion")) && focused() &&
        (pointer ? focusedExecutable(L"powerpnt.exe")
                 : focusedExecutable(L"winword.exe", true))) {
      if (starting)
        selection.startDrag(drag.start, now, std::move(j));
      else if (drop)
        selection.startDrop(drag.crossing, now, std::move(j));
      else
        selection.start(now, std::move(j));
      flushSelection();
      return;
    }
    control(j);
  }
  bool retakeClick(const J &j, uint64_t op) {
    const auto id = number(j, L"id");
    const auto target = live.find(id);
    const auto activity = gate.activitySerial();
    const auto x = j.GetNamedNumber(L"x", -1), y = j.GetNamedNumber(L"y", -1);
    if (!(x >= 0 && y >= 0) || !std::isfinite(x) || !std::isfinite(y) ||
        !focusProtocol || !gate.canRetake() || !grantedForClick() ||
        !number(j, L"gesture") || number(j, L"button") != 0 ||
        target == live.end() || !target->second.presented ||
        isInputRestricted(target->second) || !target->second.interest ||
        !buttons.empty() || !keys.empty() || !panel.pollActivity() ||
        activity != gate.activitySerial() || !grantedForClick() ||
        !zp_accept(state.get(), epoch, id, number(j, L"geometry"),
                   number(j, L"track"), op) ||
        !gate.retake(number(j, L"inputVersion"), GetTickCount64()))
      return false;
    // Only this complete primary click crosses the boundary. No old key,
    // held pointer or queued drag is restamped with the new generation.
    updateAccess("human-retake");
    if (gate.paused() || !grantedForClick())
      return false;
    auto click = message(L"input");
    num(click, L"id", id);
    num(click, L"epoch", epoch);
    num(click, L"inputVersion", gate.version());
    num(click, L"gesture", number(j, L"gesture"));
    num(click, L"count", 1);
    click.Insert(L"x", JsonValue::CreateNumberValue(j.GetNamedNumber(L"x", -1)));
    click.Insert(L"y", JsonValue::CreateNumberValue(j.GetNamedNumber(L"y", -1)));
    if (!operate(target->second, click, L"down"))
      return false;
    if (!operate(target->second, click, L"up")) {
      release("retake-interrupted");
      return false;
    }
    desktopSelection.accepted(L"down");
    return true;
  }
  bool grantedForClick() const {
    return approved && !watch && !agentSession && !background && !transferView &&
           !preview && (rights & zeph::Input) && !automation.writing() &&
           !panel.requested() && (!workspace || (!workspace->cancel &&
             !workspace->grantRevoked && workspace->pauseRequest != 1));
  }
  void control(const J &j) {
    if (!approved || !interactiveDesktop())
      return;
    pollLink();
    auto action = std::wstring(j.GetNamedString(L"action", L""));
    auto op = number(j, L"op"), e = number(j, L"epoch");
    const bool edge = action == L"down" || action == L"up";
    clickTrace(j, action).record("received");
    inputFailure = nullptr;
    bool ok = false;
    bool alreadyReleased = false;
    if (op > lastControl && e == epoch) {
      lastControl = op;
      if (action == L"pulse") {
        if (pulse.echo(gate, number(j, L"token"), GetTickCount64()))
          updateAccess();
        return;
      }
      if (action == L"linkHold") {
        if (focusProtocol && !agentSession && !watch && pulse.enabled() &&
            gate.accepts(number(j, L"inputVersion"))) {
          pulse.transport(gate, false, GetTickCount64());
          updateAccess("viewer-link-stalled");
          pollLink();
        }
        return;
      }
      // A handed-off session exposes only the scoped agent API. Never
      // enable its raw input, desktop video or file/clipboard controls.
      if (agentSession && action != L"agent" && action != L"agentCancel" &&
          action != L"goodbye")
        return;
      if (!agentSession && mediaCommand(action, j, op))
        return;
      if (action == L"goodbye") {
        if (!agentSession && workspace && workspace->unified && linked &&
            !workspace->folder && !watch && !gate.paused() && !fastEntry &&
            zeph::granted(rights, zeph::agentMinimum)) {
          const auto mask = number(j, L"agentMask");
          if (mask && mask <= zeph::knownRights) {
            std::lock_guard guard(workspace->trustMutex);
            if (!workspace->cancel && !workspace->grantRevoked &&
                workspace->pauseRequest != 1)
              workspace->agentInvite.offer(
                  bool(account), account ? account->binding() : peer.remoteKey(),
                  to_string(j.GetNamedString(L"agentNonce", L"")), linkedGrant,
                  rights, uint32_t(mask), GetTickCount64(), zeph::utcSeconds());
          }
        }
        privacy.stop();
        closing = true;
        release("viewer-quit");
        automation.cancel();
        return;
      }
      if (action == L"soundOutput") {
        auto token = number(j, L"token");
        auto it = voices.find(token);
        if (personalSound() && it != voices.end() && it->second.speakers &&
            audible(0, true) && j.HasKey(L"mute"))
          workspace->muteRemote = j.GetNamedBoolean(L"mute");
        return;
      }
      if (action == L"soundStop") {
        stopAudio(number(j, L"token"));
        return;
      }
      if (action == L"sound") {
        requestSound(j, op);
        return;
      }
      // Never queue a click against a moving desktop. Keep real link probes,
      // revocations, audio and local stop live throughout display changes.
      if (layout.changing() && action != L"agentCancel" &&
          !(action == L"privacy" && !j.GetNamedBoolean(L"enabled", true))) {
        // A user may switch back while auto-layout is moving one window.
        // Retain only the return request, bound to the same session and grant.
        if (action == L"restoreAll" && fusion && !transferView && (rights & zeph::Layout) &&
            layoutCommand.source && !layoutCommand.returnOp && layoutCommand.epoch == epoch &&
            gate.accepts(number(j, L"inputVersion"))) {
          layoutCommand.returnOp = op;
          layoutCommand.returnVersion = gate.version();
          return;
        }
        auto ack = message(L"ack");
        num(ack, L"op", op);
        num(ack, L"id", number(j, L"id"));
        str(ack, L"action", action);
        str(ack, L"reason", L"layout-changing");
        ack.Insert(L"ok", JsonValue::CreateBooleanValue(false));
        send(ack);
        return;
      }
      if (action == L"agent") {
        agentRequest(j, op);
        return;
      }
      if (action == L"agentCancel") {
        automation.cancel();
        return;
      }
      const bool mayControl =
          gate.accepts(number(j, L"inputVersion")) && (rights & zeph::Input);
      const bool keyDown =
          action == L"key" && j.GetNamedBoolean(L"down", false);
      if (action == L"dropPreview") {
        if (mayControl && !gate.waitingForLink())
          previewDrop(j, op);
        return;
      }
      if (mayControl && (action == L"down" || keyDown)) {
        released = {};
        dismissal = {};
        if (number(j, L"id") != ribbonFollow.menu.source)
          ribbonFollow = {};
      }
      if (edge && !mayControl)
        inputFailure = (rights & zeph::Input) ? L"input-changed" : L"view-only";
      if (mayControl && action != L"blur" && action != L"followFocus" &&
          automation.writing())
        automation.cancel();
      const bool staleView =
          pulse.enabled() && (gate.waitingForLink() ||
                              number(j, L"inputVersion") != gate.version());
      if (action == L"retake") {
        ok = retakeClick(j, op);
#ifdef ZP_WINDOWS_QUICK
      } else if (action == L"releaseOffer") {
        // A personal session can check or download a signed update from
        // this device's own mirror. Installation is always a local decision.
        if (!staleView && mayControl && personalDisplay() && workspace->unified &&
            grantedForClick() && beforeInjection(j) && interactiveDesktop()) {
          const auto version = zeph::reportedBuild(to_string(j.GetNamedString(L"build", L"")));
          const auto ticket = to_string(j.GetNamedString(L"downloadTicket", L""));
          const bool requestOK = !j.HasKey(L"downloadTicket") || (ticket.size() == 43 &&
              ticket.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos);
          if (requestOK && version.size() == 19 && version.starts_with("phase1-") &&
              version.find_first_not_of("0123456789abcdef", 7) == std::string::npos &&
              version != zeph::buildId() && Clock::now() >= nextReleaseOffer) {
            std::lock_guard lock(workspace->versionMutex);
            if (workspace->releaseOffer.empty()) {
              workspace->releaseOffer = version;
              workspace->releaseTicket = ticket;
              workspace->releaseOp = offeredRelease = op;
              workspace->releaseStep.clear();
              workspace->releasePercent = 0;
              nextReleaseOffer = Clock::now() + 15s;
              ok = true;
            }
          }
        }
      } else if (!staleView && mayControl && mayUseTray() &&
                 (action == L"trayRefresh" || action == L"trayOpen")) {
        const auto now = Clock::now();
        if (action == L"trayRefresh") {
          if (now >= trayUntil)
            tray.refresh();
          ok = true;
        } else {
          ok = tray.open(std::wstring(j.GetNamedString(L"key", L"")));
          if (ok)
            gate.human(GetTickCount64());
        }
        if (ok) {
          trayUntil = now + 8s;
          trayCheck = {};
        }
#endif
      } else if (action == L"viewerInfo") {
        auto raw = std::wstring(j.GetNamedString(L"viewerName", L""));
        std::wstring clean;
        clean.reserve(std::min<size_t>(raw.size(), 48));
        for (wchar_t ch : raw) {
          if (ch >= 0x20 && ch != 0x7f)
            clean.push_back(ch);
        }
        while (!clean.empty() && clean.front() == L' ')
          clean.erase(clean.begin());
        while (!clean.empty() && clean.back() == L' ')
          clean.pop_back();
        if (clean.size() > 48)
          clean.resize(48);
        if (!clean.empty())
          panel.setPeerName(clean);
        ok = true;
      } else if (action == L"privacy" && j.HasKey(L"enabled")) {
        const bool on = j.GetNamedBoolean(L"enabled");
        if (!on || (!staleView && mayControl))
          ok = setPrivacy(j, on);
      } else if (action == L"matchDesktop" && j.HasKey(L"enabled")) {
        const bool on = j.GetNamedBoolean(L"enabled");
        if (!on || (!staleView && mayControl))
          ok = setDesktopMatch(j, on);
      } else if (staleView && (action == L"transferView" || action == L"background" ||
                        action == L"restoreAll" || action == L"prepareHD" || action == L"mode" ||
                        action == L"display" || action == L"preview")) {
        ok = false;
      } else if (action == L"transferView") {
        bool hide = j.GetNamedBoolean(L"hide", false);
        if (hide ? !background && !fusion &&
                       (rights & (zeph::fileRights | zeph::Forward))
                 : transferView) {
          background = transferView = hide;
          if (hide) {
            privacy.stop();
            if (layout.desktopMode())
              layout.restore();
            // Reopen on return with synchronization off. Do not change the
            // scope of the active Exchange or recreate the tunnel.
            clipboard.reset();
            board.reset();
            clipMode = 0;
          } else {
            beginClipboard();
          }
          gate.invalidate();
          reset();
          dataPanel();
          refresh();
          std::cout << "transfers-only=" << hide << "\n";
          ok = true;
        }
      } else if (transferView) {
        ok = false;
      } else if (action == L"background" &&
                 zeph::granted(rights, zeph::Background)) {
        background = j.GetNamedBoolean(L"hide", false);
        if (background) {
          privacy.stop();
          if (layout.desktopMode())
            layout.restore();
        }
        gate.invalidate();
        reset();
        refresh();
        ok = true;
      } else if (action == L"prepareHD" && fusion && !preview && !background && !localRestore &&
                 mayControl && !watch && !agentSession && !retained && linkedGrant.personal() &&
                 zeph::granted(rights, zeph::Layout | zeph::Fusion) &&
                 buttons.empty() && keys.empty() && !pointerKeys.any()) {
        const auto target = j.GetNamedString(L"display", L"");
        const auto key = j.GetNamedString(L"virtualKey", L"");
        if (!key.empty() && key.size() <= 32) {
          for (const auto &screen : displays()) {
            if (screen.display != std::wstring_view(target) || !WindowLayout::eligible(screen))
              continue;
            const auto request = displayIntent(j, true);
            release("prepare-hd");
            if (beginLayoutChange(op, &screen, request)) {
              restoreDelay = unsigned(std::min<uint64_t>(120, number(j, L"delay")));
              return;
            }
            break;
          }
        }
      } else if (action == L"restoreAll" && (rights & zeph::Layout)) {
        release("restore-all");
        automation.cancel();
        if (fusion && layout.active() && !layout.desktopMode() && beginLayoutChange(op))
          return;
        ok = layout.restore();
        panel.status(layout.movedApps());
        gate.invalidate();
        updateAccess();
        scan = {};
      } else if (background) {
        ok = false;
      } else if (action == L"sas") {
        if (canElevateHuman()) {
          if (auto *b = zeph::bridge::activeClient(); b && b->connected())
            ok = b->sendSas();
        }
      } else if (action == L"mode" || action == L"display" ||
                 action == L"preview") {
        bool nextFusion = fusion, nextPreview = preview;
        bool nextAll = j.GetNamedBoolean(L"allScreens", false);
        std::wstring selected = j.GetNamedString(L"display", display).c_str();
        const bool valid = std::any_of(live.begin(), live.end(), [&](auto &kv) {
          return !kv.second.source.window &&
                 kv.second.source.display == selected;
        });
        if (action == L"mode")
          nextFusion = j.GetNamedString(L"mode", L"") == L"fusion";
        else if (action == L"display")
          nextFusion = false;
        nextPreview = nextFusion && action == L"preview" &&
                      j.GetNamedBoolean(L"show", true);
        if (valid && j.HasKey(L"resumeScreens") &&
            (action != L"display" || j.GetNamedBoolean(L"fitVirtual", false) ||
             !sameDesktopOutputs(j, selected, nextAll))) {
          inputFailure = L"display-missing";
        } else if (valid && (!nextFusion || (rights & zeph::Fusion)) &&
            ((nextFusion && !nextPreview) || (rights & zeph::Desktop)) &&
            (action != L"preview" || fusion)) {
          if (layout.desktopMode() && (nextFusion || nextAll || selected != display)) {
            release("leave-desktop-match");
            if (!layout.restore())
              inputFailure = L"display-restore";
          }
          if (nextPreview)
            privacy.stop();
          display = selected;
          preview = nextPreview;
          allScreens = nextAll && (!nextFusion || nextPreview);
          if (action == L"preview") {
            release("switch-view");
            gate.invalidate();
            lastVersion = gate.version();
            auto changed = message(L"access");
            stateFields(changed);
            send(changed);
          } else {
            if (!nextFusion && (layout.active() || !layout.display().empty()) &&
                !layout.desktopMode() &&
                !j.GetNamedBoolean(L"keepLayout", false)) {
              release("leave-fusion");
              layout.restore();
              panel.status(layout.movedApps());
            }
            bool switchingView = fusion != nextFusion && action == L"mode";
            fusion = nextFusion;
            // A single explicit pick of a virtual output can carry the Mac
            // geometry. Validate again after releasing the previous display.
            // Always keep the selected desktop usable if tuning was refused.
            if (action == L"display" && j.GetNamedBoolean(L"fitVirtual", false) &&
                !nextAll && mayControl && !inputFailure)
              matchSelectedScreen(j, true);
            reset(switchingView, true);
          }
          refresh();
          ok = true;
        }
      } else if (action == L"cancelDrop") {
        if (drop && drop->ticket == to_string(j.GetNamedString(L"ticket", L""))) {
          forgetDrop();
          ok = true;
        }
      } else if (action == L"finishDrop") {
        if (!staleView && mayControl && finishDrop(j, op))
          return;
      } else if (action == L"temporaryRetention") {
        const auto days = number(j, L"days");
        ok = !staleView && mayControl && j.HasKey(L"days") && days <= 30 &&
             setTemporaryRetention(int(days));
      } else if (action == L"openDocument") {
        if (mayControl && beginOpen(j, op))
          return;
      } else if (action == L"launchAdmin") {
        // A separate verb prevents an older host from treating this as Open.
        // The only payload is a key from this session's published catalog.
        const std::wstring key(j.GetNamedString(L"app", L""));
        const auto app = catalog.apps.find(key);
        const auto shown = publishedApps.find(L"a" + key);
        if (mayControl && !staleView && grantedForClick() && adminSession() &&
            j.Size() == 5 && !adminRequest && shown != publishedApps.end() &&
            shown->second.admin && app != catalog.apps.end() && app->second.id == key &&
            options.allowsLaunch(app->second) && !blocked(app->second, rules) &&
            (adminRequest = requestAdminLaunch(app->second))) {
          gate.human(GetTickCount64());
          adminOperation = op;
          return; // Report the Shell outcome after the user responds to UAC.
        }
        inputFailure = adminRequest ? L"busy" : L"denied";
      } else if (action == L"launch" && fusion && mayControl &&
                 (rights & zeph::Launch)) {
        gate.human(GetTickCount64());
        auto app =
            catalog.apps.find(std::wstring(j.GetNamedString(L"app", L"")));
        ok = app != catalog.apps.end() && !blocked(app->second, rules) &&
             options.allowsLaunch(app->second) &&
             std::none_of(
                 launches.begin(), launches.end(),
                 [&](auto &launch) { return launch.app == app->first; }) &&
             launchApp(app->second);
        if (ok) {
          Launch launch{
              op, app->first, {}, Clock::now() + std::chrono::seconds(12)};
          for (const auto &[id, l] : live)
            if (l.source.app == launch.app)
              launch.existing.insert(id);
          launches.push_back(std::move(launch));
        }
      } else if (mayControl || action == L"blur") {
        auto id = number(j, L"id");
        auto it = live.find(id);
        const bool keyUp = action == L"key" && !keyDown;
        // A menu can take focus inside the same receive batch as its
        // opening press. Do the same cleanup as the outer event loop
        // before testing the position or geometry of the old target.
        if (id == inputSource && (action == L"up" || keyUp))
          releaseLostFocus();
        if (!desktopSelection.allows(action)) {
          inputFailure = L"select-after-return";
        } else if (it != live.end() && it->second.presented &&
                   zp_accept(state.get(), e, id, number(j, L"geometry"),
                             number(j, L"track"), op)) {
          if (action != L"blur" && action != L"followFocus")
            gate.human(GetTickCount64());
          if (action == L"beginDrop") {
            if (!staleView && beginDrop(it->second, j, op))
              return;
          } else {
            ok = operate(it->second, j, action);
          }
          if (ok)
            desktopSelection.accepted(action);
          if (ok && action == L"layout" && layoutCommand.source == id && layoutCommand.op == op)
            return; // finishLayoutChange sends the result once the window settles.
          if (ok && (action == L"move" || action == L"zoom" || action == L"down" ||
                     action == L"key" || action == L"text" || action == L"wheel" ||
                     action == L"desktopShortcut"))
            peer.noteInteraction();
          if (!ok && edge && !inputFailure)
            inputFailure = L"pointer-invalid";
          if (ok && (action == L"down" || action == L"key" ||
                     action == L"text" || action == L"wheel" ||
                     action == L"desktopShortcut")) {
            auto &l = it->second;
            const auto now = Clock::now();
            // Wake once at the start of a burst. Continual wheels and key
            // repeats must not bypass either the user's cap or backpressure.
            if (l.interest && now >= l.responsiveUntil && streamPolicy(l).hz >= 30 &&
                l.pacing.limit(streamPolicy(l).hz, now) == streamPolicy(l).hz)
              l.cadence = {};
            if (l.operated == Clock::time_point{} || now >= l.responsiveUntil)
              l.operated = now;
            l.scrolling.input(action == L"wheel", now);
            zeph::traceVideo("input", " track=", l.track, " op=", op);
            l.responsiveUntil = now + 450ms;
          }
        } else if (edge)
          inputFailure = it == live.end() || !it->second.presented
                             ? L"source-unavailable"
                             : L"mapping-changed";
        if (!ok && action == L"activate" && buttons.empty())
          release("activation-rejected");
        if (!ok && mayControl && (action == L"up" || keyUp) &&
            buttons.empty() && keys.empty() &&
            gate.accepts(number(j, L"inputVersion"))) {
          const zeph::InputSurface target{e, id, number(j, L"track"),
                                          number(j, L"geometry"), number(j, L"inputVersion")};
          alreadyReleased = keyUp
              ? released.takeKey(target, GetTickCount64(), number(j, L"vk"))
              : released.take(target, GetTickCount64(), pointerEdge(j));
        }
        if (!ok && id == inputSource &&
            ((action == L"up" && buttons.matches(pointerEdge(j))) ||
             action == L"blur" ||
             (action == L"key" && !j.GetNamedBoolean(L"down", false))))
          release("invalid-release");
      }
    } else if (edge)
      inputFailure = e != epoch ? L"epoch-changed" : L"operation-order";
    auto ack = message(L"ack");
    num(ack, L"op", op);
    num(ack, L"id", number(j, L"id"));
    if (action == L"activate" && ok) {
      const auto &actual = live.at(inputSource);
      num(ack, L"target", actual.id);
      num(ack, L"targetTrack", actual.track);
      num(ack, L"targetGeometry", actual.geometry);
    }
    str(ack, L"action", action);
    if (action == L"display" && j.GetNamedBoolean(L"fitVirtual", false) && ok) {
      const bool applied = layout.desktopMode() && layout.matchedDisplay();
      ack.Insert(L"matched", JsonValue::CreateBooleanValue(applied));
      if (!applied)
        str(ack, L"matchReason", inputFailure ? inputFailure : L"display-denied");
    }
    if (action == L"prepareHD")
      ack.Insert(L"matched", JsonValue::CreateBooleanValue(ok && layout.matchedDisplay()));
    if (edge) {
      num(ack, L"button", pointerEdge(j).button);
      num(ack, L"gesture", number(j, L"gesture"));
      num(ack, L"track", number(j, L"track"));
      num(ack, L"geometry", number(j, L"geometry"));
      num(ack, L"inputVersion", number(j, L"inputVersion"));
    }
    if (!ok && inputFailure)
      str(ack, L"reason", inputFailure);
    if (alreadyReleased)
      ack.Insert(L"released", JsonValue::CreateBooleanValue(true));
    ack.Insert(L"ok", JsonValue::CreateBooleanValue(ok));
    send(ack);
    zeph::hostTrace(std::cout, "op=", op, " source=", number(j, L"id"),
                    " geom=", number(j, L"geometry"), " action=", to_string(action),
                    " ok=", ok, " target=", inputSource, " epoch=", epoch,
                    inputFailure ? " reason=" + to_string(inputFailure) : "",
                    alreadyReleased ? " released=1" : "");
  }

public:
  Host(const std::string &address, const std::filesystem::path &rules,
       Workspace *workspace = nullptr)
      : account(workspace ? workspace->account : nullptr),
        connection(account
                       ? account->attach()
                       : std::make_unique<zeph::Peer>(
                             true, address, *loadHostKey(rules.parent_path()))),
        peer(*connection), ruleFile(rules), workspace(workspace),
        options(workspace ? workspace->prefs
                          : HostOptions::load(rules.parent_path())),
        gate(options.delay, localControlHeld), panel(gate, options.tr),
        layout(rules.parent_path(),
               workspace ? &workspace->layoutRecovery : nullptr) {
    destroyed.clear();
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
    if (auto *b = zeph::bridge::ensureActiveConnected(true); b && b->connected()) {
      b->syncStateFile(L"device-id.txt", id, false);
      std::cout << "bridge=connected\n";
    } else {
      std::cout << "bridge=not-connected\n";
    }
    device = to_hstring(id);
  }
  ~Host() {
    privacy.stop();
    elevatedControlActive.store(false, std::memory_order_relaxed);
    if (workspace && agentSession)
      workspace->agentSharing = false;
    endData();
    release("session-ended");
    automation.cancel();
    // Do not keep HWND references, WGC sessions or hardware encoders
    // alive while the layout destructor waits for other applications.
    for (auto &[id, l] : live)
      stopTrack(l);
    live.clear();
    captureContext.clear();
    destroyed.clear();
  }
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
    // Standby and consent never acquire an active session timing lease.
    std::optional<zeph::MediaSession> mediaSession;
    winrt::handle pace{CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_MODIFY_STATE | SYNCHRONIZE)};
    std::shared_ptr<winrt::handle> controlReady;
    LocalApproval approval;
    zeph::PairCode pairCode;
    std::string pairBinding;
    bool canOfferNearby = false, pendingCode = false;
    bool localOnly = false, enrollOwner = false;
    std::optional<Workspace::HdUpgrade> confirmedHd;
    bool confirmed = false, rememberMac = false, supportsPulse = false;
    bool artworkRequested = false;
    bool supportsConsentResult = false;
    uint32_t desktopWaitProtocol = 0;
    bool offerLockReturn = false, followDesktop = false;
    struct DesktopRefusal {
      zeph::LocalGrant original;
      Clock::time_point deadline;
    };
    std::optional<DesktopRefusal> refusal;
    DesktopSession desktopSession;
    uint64_t fileVersion = 0;
    bool quickRequested = false, preferFusion = false, pairingInvited = false;
    auto checkTrust = Clock::now();
    const auto domain = account ? TrustDomain::Account : TrustDomain::Lan;
    const bool canRemember = workspace && (!account ||
        (workspace->unified && !account->temporary() && !account->binding().empty()));
    auto trustId = [this]() -> const std::string & {
      return account ? account->binding() : peer.remoteKey();
    };
    auto permission = [&]() -> zeph::LocalGrant {
      if (canRemember && zeph::deviceId(trustId())) {
        std::lock_guard guard(workspace->trustMutex);
        const auto trust = loadTrust(workspace->state, domain);
        auto it = trust.entries.find(trustId());
        if (it != trust.entries.end() && it->second.valid(zeph::utcSeconds()))
          return it->second;
      }
      return {};
    };
    auto returnToAccount = [&] {
      if (account && approved && linked && canRemember && !workspace->cancel &&
          !workspace->grantRevoked && permission() == linkedGrant)
        workspace->returnAccount = true;
    };
    auto invalidated = [&] {
      release("trust-invalid");
      automation.cancel();
      if (supportsConsentResult && linked)
        peer.finish(workspace && workspace->grantChanged
                        ? R"({"type":"trustChanged"})" : R"({"type":"trustInvalid"})");
      std::cout << "stop=trust-invalid\n";
      return 0;
    };
    auto discardDesktop = [&] {
      // Do not deliver releases or retain a selection across desktops.
      gate.invalidate();
      keys.clear();
      pointerKeys = {};
      buttons.reset([](unsigned) {});
      release("desktop-unavailable");
      automation.cancel();
      endData();
      catalog.cancelPending();
    };
    auto desktopUnavailable = [&] {
      discardDesktop();
      // Send a terminal reason only to an already connected personal viewer
      // that negotiated it. Never infer a lock from an inaccessible desktop.
      const bool locked = offerLockReturn && approved && fastEntry && linked &&
          workspace && workspace->unified && !workspace->cancel &&
          !workspace->grantRevoked && !gate.explicitPause() && !watch &&
          !agentSession && !background && !transferView && !layout.active() &&
          !preview && linkedGrant.personal() && desktopSession.locked() &&
          permission() == linkedGrant &&
          (!account || zeph::desktopAccountMatches(
              linkedGrant.rights, account->ceiling(), account->temporary(),
              peer.remoteKey(), account->peerIdentity()));
      if (layout.active())
        layout.onTransportLoss(restoreDelay);
      if (confirmed && supportsConsentResult)
        peer.finish(locked ? R"({"type":"desktopLocked"})"
                           : R"({"type":"desktopUnavailable"})");
      // This only returns a valid signed device to the account lobby.
      // All media, capability grants and input versions die with this Host.
      if (!gate.explicitPause())
        returnToAccount();
      if (approved && workspace && workspace->unified)
        workspace->desktopInterrupted = true;
      std::cout << "stop=desktop-unavailable\n";
      return 0;
    };
    // Keep local cancellation, expired trust and a viewer ending the
    // session distinct from a desktop that is still unavailable.
    enum class DesktopEnd { Unavailable, Timeout, Peer, Trust };
    DesktopEnd desktopEnd = DesktopEnd::Unavailable;
    auto finishDesktopWait = [&] {
      if (workspace && workspace->grantRevoked)
        return invalidated();
      if ((workspace && workspace->cancel) || panel.requested()) {
        std::cout << "stop=local-button\n";
        return 0;
      }
      if (desktopEnd == DesktopEnd::Trust)
        return invalidated();
      if (desktopEnd == DesktopEnd::Peer || desktopEnd == DesktopEnd::Timeout) {
        if (desktopEnd == DesktopEnd::Timeout) {
          peer.finish(R"({"type":"desktopTimeout"})");
          std::cout << "stop=desktop-timeout\n";
        } else {
          std::cout << "stop=viewer-quit\n";
        }
        returnToAccount();
        return 0;
      }
      return desktopUnavailable();
    };
    // Live secure-desktop takeover (UAC / Win+L lock screen) via Session 1
    // LocalSystem bridge: keeps the exact same WebRTC session alive, streams
    // real Winlogon frames, injects owner input, and seamlessly restores the
    // normal desktop / fusion windows when Windows returns to Default.
    auto serveSecureDesktop = [&]() -> bool {
      auto *b = zeph::bridge::ensureActiveConnected(true);
      if (!b || !b->connected() || !canElevateHuman() || gate.explicitPause()) {
        std::cout << "desktop=secure-skipped bridge=" << (b && b->connected())
                  << " elevate=" << canElevateHuman()
                  << " explicitPause=" << gate.explicitPause() << "\n";
        return false;
      }
      if (workspace && workspace->unified)
        workspace->stage = Workspace::Stage::DesktopAway;
      panel.waitForDesktop(true);
      updateElevationHook();

      auto pumpPulseOnly = [&] {
        pollLink();
        for (auto &e : account ? account->pump(peer) : peer.poll()) {
          if (e.kind != zeph::Event::Control)
            continue;
          J pkt{nullptr};
          if (!J::TryParse(to_hstring(e.text), pkt))
            continue;
          const auto op = number(pkt, L"op");
          if (op > lastControl)
            lastControl = op;
          if (pkt.GetNamedString(L"action", L"") == L"pulse") {
            if (pulse.echo(gate, number(pkt, L"token"), GetTickCount64()))
              updateAccess();
          }
        }
      };

      // Probe initial Winlogon frame. When in Fusion mode on an unlocked session
      // (UAC / Windows Security / Firewall dialog), wait briefly for the dialog
      // HWND to appear so we can float ONLY the dialog box in Fusion mode
      // instead of switching the user to a full-screen desktop.
      zeph::bridge::FrameInfo initFi{};
      int width = GetSystemMetrics(SM_CXSCREEN);
      int height = GetSystemMetrics(SM_CYSCREEN);
      if (width <= 0 || height <= 0) {
        width = 1920;
        height = 1080;
      }
      const bool tryDialogCrop = fusion && desktopSession.unlocked();
      const int maxProbes = tryDialogCrop ? 10 : 1;
      for (int attempt = 0; attempt < maxProbes; ++attempt) {
        pumpPulseOnly();
        b->grabFrame(initFi, nullptr);
        if (initFi.ok && initFi.width > 0 && initFi.height > 0) {
          width = int(initFi.width);
          height = int(initFi.height);
          if (!tryDialogCrop || (initFi.dialogW > 0 && initFi.dialogH > 0))
            break;
        }
        if (interactiveDesktop() && desktopSession.unlocked())
          break;
        std::this_thread::sleep_for(45ms);
      }

      if (interactiveDesktop() && desktopSession.unlocked()) {
        panel.waitForDesktop(false);
        return true;
      }

      const bool fusionDialog =
          tryDialogCrop && initFi.ok && initFi.dialogW > 0 && initFi.dialogH > 0;

      uint64_t secureSourceId = 1;
      uint64_t secureTrack = 0;
      int cropX = 0, cropY = 0, cropW = width, cropH = height;
      int cropDpi = 96;
      std::wstring secureApp;
      std::wstring secureDisplay = display.empty() ? L"\\\\.\\DISPLAY1" : display;

      if (fusionDialog) {
        secureSourceId = ++serial;
        secureTrack = zp_bind(state.get(), secureSourceId, 1);
        cropX = initFi.dialogX;
        cropY = initFi.dialogY;
        cropW = initFi.dialogW;
        cropH = initFi.dialogH;
        cropDpi = initFi.dialogDpi ? int(initFi.dialogDpi) : 96;
        secureApp = L"zephpane.uac";
      } else {
        discardDesktop();
        reset();
        live.clear();
        secureSourceId = 1;
        secureTrack = zp_bind(state.get(), secureSourceId, 1);
      }

      auto sendSecureDisplay = [&] {
        auto disp = message(L"display");
        str(disp, L"display", L"\\\\.\\DISPLAY1");
        disp.Insert(L"primary", JsonValue::CreateBooleanValue(true));
        num(disp, L"x", 0);
        num(disp, L"y", 0);
        num(disp, L"width", width);
        num(disp, L"height", height);
        num(disp, L"dpi", 96);
        send(disp);
      };

      auto sendSecureSource = [&](uint64_t geom) {
        auto src = message(L"source");
        num(src, L"id", secureSourceId);
        num(src, L"track", secureTrack);
        src.Insert(L"avc", JsonValue::CreateBooleanValue(false));
        num(src, L"geometry", geom);
        str(src, L"app", secureApp);
        str(src, L"display", fusionDialog ? secureDisplay : L"\\\\.\\DISPLAY1");
        str(src, L"title", fusionDialog ? L"Windows 安全提示" : L"Windows 安全桌面");
        num(src, L"x", cropX);
        num(src, L"y", cropY);
        num(src, L"width", cropW);
        num(src, L"height", cropH);
        num(src, L"dpi", cropDpi);
        num(src, L"owner", 0);
        if (fusionDialog)
          src.Insert(L"secureDialog", JsonValue::CreateBooleanValue(true));
        send(src);
      };

      if (fusionDialog) {
        auto appMsg = message(L"app");
        str(appMsg, L"app", secureApp);
        str(appMsg, L"title", L"Windows 安全提示");
        str(appMsg, L"icon", L"");
        send(appMsg);
      } else {
        auto j = message(L"reset");
        str(j, L"device", device);
        j.Insert(L"remembered", JsonValue::CreateBooleanValue(linked));
        j.Insert(L"retained", JsonValue::CreateBooleanValue(retained));
        j.Insert(L"quickEntry", JsonValue::CreateBooleanValue(fastEntry));
        j.Insert(L"viewOnly", JsonValue::CreateBooleanValue(false));
        j.Insert(L"personal", JsonValue::CreateBooleanValue(true));
        j.Insert(L"secureDesktop", JsonValue::CreateBooleanValue(true));
        j.Insert(L"sas", JsonValue::CreateBooleanValue(true));
        num(j, L"trustDays", linkedGrant.days);
        num(j, L"trustScope", linkedGrant.rights);
        str(j, L"mode", L"desktop");
        num(j, L"rights", zeph::Desktop | zeph::Input);
        num(j, L"pointerVersion", 1);
        num(j, L"mediaVersion", 2);
        gate.invalidate();
        lastVersion = gate.version();
        num(j, L"inputVersion", lastVersion);
        j.Insert(L"paused", JsonValue::CreateBooleanValue(gate.paused()));
        j.Insert(L"linkPaused", JsonValue::CreateBooleanValue(gate.waitingForLink()));
        send(j);
        sendSecureDisplay();
      }

      uint64_t geom = 1;
      sendSecureSource(geom);
      const bool published = peer.publish(secureTrack, zeph::VideoCodec::VP8, true);
      if (published)
        peer.configureVideo(secureTrack, 30, 6000, false);

      std::vector<uint8_t> cropBuf;
      auto nextFrame = Clock::now();
      auto nextTrust = Clock::now() + 1s;
      Clock::time_point defaultSince{};
      bool escalateToFull = false;

      auto cleanupSecure = [&] {
        b->releaseKeys();
        if (published)
          peer.remove(secureTrack);
        if (fusionDialog) {
          auto rmS = message(L"remove");
          str(rmS, L"key", L"s" + std::to_wstring(secureSourceId));
          send(rmS);
          auto rmA = message(L"remove");
          str(rmA, L"key", L"a" + secureApp);
          send(rmA);
        }
      };

      std::cout << "desktop=secure-active mode="
                << (fusionDialog ? "fusion-dialog" : "fullscreen")
                << " rect=" << cropX << "," << cropY << "," << cropW << "x"
                << cropH << " dpi=" << cropDpi << "\n";
      while (true) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT) {
            cleanupSecure();
            return false;
          }
          if (!workspace || !workspace->dispatch(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
          }
        }
        if (panel.requested() && workspace)
          workspace->cancel = true;
        if ((workspace && (workspace->cancel || workspace->grantRevoked ||
                           workspace->pauseRequest == 1)) ||
            !panel.sameSession(canElevateHuman()) || !b->connected()) {
          cleanupSecure();
          return false;
        }
        const auto now = Clock::now();
        if (now >= nextTrust) {
          nextTrust = now + 1s;
          if (permission() != linkedGrant) {
            desktopEnd = DesktopEnd::Trust;
            cleanupSecure();
            return false;
          }
        }

        // Keep real bidirectional heartbeat alive so Mac never hits linkHold.
        pollLink();

        // If user locked Windows while a floating UAC dialog was open, switch
        // cleanly to full-screen secure desktop mode.
        if (fusionDialog && !desktopSession.unlocked()) {
          escalateToFull = true;
          break;
        }

        // Check if Windows has returned to the ordinary interactive desktop.
        if (interactiveDesktop() && desktopSession.unlocked()) {
          if (defaultSince == Clock::time_point{})
            defaultSince = now;
          else if (now - defaultSince >= 180ms)
            break;
        } else {
          defaultSince = {};
        }

        for (auto &e : account ? account->pump(peer) : peer.poll()) {
          if (e.kind == zeph::Event::Fault) {
            desktopEnd = DesktopEnd::Peer;
            cleanupSecure();
            return false;
          }
          if (e.kind == zeph::Event::Interrupted || e.kind == zeph::Event::Rejoined) {
            pulse.transport(gate, e.kind == zeph::Event::Interrupted,
                            GetTickCount64());
            updateAccess();
            pollLink();
            continue;
          }
          if (e.kind != zeph::Event::Control)
            continue;
          J pkt{nullptr};
          if (!J::TryParse(to_hstring(e.text), pkt))
            continue;
          const auto op = number(pkt, L"op");
          if (op > lastControl)
            lastControl = op;
          const auto action = std::wstring(pkt.GetNamedString(L"action", L""));
          if (action == L"goodbye") {
            desktopEnd = DesktopEnd::Peer;
            cleanupSecure();
            return false;
          }
          if (action == L"pulse") {
            if (pulse.echo(gate, number(pkt, L"token"), GetTickCount64()))
              updateAccess();
            continue;
          }
          if (action == L"interest" || action == L"video" ||
              action == L"visibility" || action == L"videoSeen" ||
              action == L"videoDelay" || action == L"report")
            continue;
          const uint64_t pktId = uint64_t(pkt.GetNamedNumber(L"id", 0));
          bool ok = false;
          if (fusionDialog && pktId && pktId != secureSourceId &&
              action != L"sas" && action != L"blur") {
            ok = false;
          } else if (action == L"activate" || action == L"followFocus") {
            ok = true;
          } else if (action == L"blur") {
            b->releaseKeys();
            ok = true;
          } else if (action == L"close" && fusionDialog) {
            INPUT esc[2]{zeph::keyInput(VK_ESCAPE, true),
                         zeph::keyInput(VK_ESCAPE, false)};
            ok = b->sendInput(2, esc, remoteInputTag()) == 2;
          } else if (action == L"sas") {
            ok = b->sendSas();
          } else if (action == L"move" || action == L"down" || action == L"up" ||
                     action == L"wheel" || action == L"zoom") {
            const double rx = pkt.GetNamedNumber(L"x", -1);
            const double ry = pkt.GetNamedNumber(L"y", -1);
            if (rx >= 0 && ry >= 0 && cropW > 0 && cropH > 0) {
              const LONG px = cropX + LONG(std::clamp(rx, 0.0, 1.0) * double(cropW - 1));
              const LONG py = cropY + LONG(std::clamp(ry, 0.0, 1.0) * double(cropH - 1));
              INPUT mv{};
              if (zeph::pointerMove(POINT{px, py}, mv))
                ok = b->sendInput(1, &mv, remoteInputTag()) == 1;
            }
            if (action == L"down" || action == L"up") {
              const int which = int(pkt.GetNamedNumber(L"button", 0));
              INPUT btn{};
              if (zeph::buttonInput(action == L"down", which, btn))
                ok = b->sendInput(1, &btn, remoteInputTag()) == 1;
            } else if (action == L"wheel") {
              INPUT wh{};
              wh.type = INPUT_MOUSE;
              wh.mi.dwFlags = pkt.GetNamedBoolean(L"horizontal", false)
                                  ? MOUSEEVENTF_HWHEEL
                                  : MOUSEEVENTF_WHEEL;
              const double delta = std::clamp(pkt.GetNamedNumber(L"delta", 0),
                                              -1200.0, 1200.0);
              wh.mi.mouseData = DWORD(LONG(delta));
              ok = b->sendInput(1, &wh, remoteInputTag()) == 1;
            }
          } else if (action == L"key") {
            const auto vk = WORD(pkt.GetNamedNumber(L"vk", 0));
            const bool down = pkt.GetNamedBoolean(L"down", false);
            if (vk > 0 && vk < 256) {
              INPUT ki = zeph::keyInput(vk, down);
              ok = b->sendInput(1, &ki, remoteInputTag()) == 1;
            }
          } else if (action == L"text") {
            const auto text = std::wstring(pkt.GetNamedString(L"text", L""));
            if (!text.empty() && text.size() <= 256) {
              std::vector<INPUT> batch;
              batch.reserve(text.size() * 2);
              for (wchar_t ch : text) {
                INPUT d{};
                d.type = INPUT_KEYBOARD;
                d.ki.wScan = ch;
                d.ki.dwFlags = KEYEVENTF_UNICODE;
                INPUT u = d;
                u.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                batch.push_back(d);
                batch.push_back(u);
                if (batch.size() >= 60) {
                  b->sendInput(UINT(batch.size()), batch.data(), remoteInputTag());
                  batch.clear();
                }
              }
              if (!batch.empty())
                b->sendInput(UINT(batch.size()), batch.data(), remoteInputTag());
              ok = true;
            }
          }
          if (pkt.HasKey(L"op")) {
            auto ack = message(L"ack");
            num(ack, L"op", op);
            num(ack, L"id", pktId ? pktId : secureSourceId);
            str(ack, L"action", action);
            ack.Insert(L"ok", JsonValue::CreateBooleanValue(ok));
            if (ok && (action == L"activate" || action == L"followFocus")) {
              num(ack, L"target", secureSourceId);
              num(ack, L"targetTrack", secureTrack);
              num(ack, L"targetGeometry", geom);
            }
            send(ack);
          }
        }

        if (published && now >= nextFrame) {
          zeph::bridge::FrameInfo fi{};
          b->grabFrame(fi, [&](const uint8_t *bgra, int fw, int fh, int stride) {
            if (fusionDialog) {
              if (fi.dialogW > 0 && fi.dialogH > 0) {
                const int nx = std::clamp(int(fi.dialogX), 0, std::max(0, fw - 2));
                const int ny = std::clamp(int(fi.dialogY), 0, std::max(0, fh - 2));
                const int nw = std::min(int(fi.dialogW), fw - nx) & ~1;
                const int nh = std::min(int(fi.dialogH), fh - ny) & ~1;
                const int ndpi = fi.dialogDpi ? int(fi.dialogDpi) : cropDpi;
                if (nw >= 180 && nh >= 120 &&
                    (nx != cropX || ny != cropY || nw != cropW || nh != cropH ||
                     ndpi != cropDpi)) {
                  cropX = nx;
                  cropY = ny;
                  cropW = nw;
                  cropH = nh;
                  cropDpi = ndpi;
                  sendSecureSource(++geom);
                }
              }
              if (cropX + cropW <= fw && cropY + cropH <= fh && cropW > 0 && cropH > 0) {
                const int cStride = cropW * 4;
                cropBuf.resize(size_t(cStride) * size_t(cropH));
                for (int row = 0; row < cropH; ++row) {
                  std::memcpy(cropBuf.data() + size_t(row) * cStride,
                              bgra + size_t(cropY + row) * stride + size_t(cropX) * 4,
                              size_t(cStride));
                }
                peer.push(secureTrack, cropW, cropH, cropBuf.data(), cStride);
              }
            } else {
              if (fw != width || fh != height) {
                width = fw;
                height = fh;
                cropW = fw;
                cropH = fh;
                sendSecureSource(++geom);
              }
              peer.push(secureTrack, fw, fh, bgra, stride);
            }
          });
          nextFrame = now + 33ms;
        }
        std::this_thread::sleep_for(12ms);
      }

      // Seamlessly return to the normal desktop / fusion windows.
      cleanupSecure();
      panel.waitForDesktop(false);
      panel.clearLockBoundary();
      if (fusionDialog) {
        if (!escalateToFull) {
          // Existing Mac Fusion windows stayed open; simply trigger a fresh scan
          // so any WGC captures that paused on Winlogon resume cleanly.
          scan = {};
        }
      } else {
        gate.invalidate();
        lastVersion = gate.version();
        reset();
        refresh();
        if (supportsPulse && (rights & zeph::Input)) {
          pulse.begin(peer.localNetwork(), GetTickCount64());
          pollLink();
        }
      }
      std::cout << "desktop=secure-returned mode="
                << (fusionDialog ? "fusion-dialog" : "fullscreen") << "\n";
      return true;
    };

    // This loop has no capture, catalog, input, automation or data path.
    // Hold the authenticated control channel only. A disconnection, lock,
    // local stop, lost grant or timeout always ends this attempt.
    auto waitForDesktop = [&]() -> bool {
      if (!desktopWaitProtocol || !approved || (!fastEntry && !followDesktop) || !linked ||
          !supportsPulse || !supportsConsentResult || !workspace ||
          !workspace->unified || watch || agentSession || background ||
          transferView || layout.active() || preview || gate.explicitPause() ||
          gate.waitingForLink() ||
          !zeph::canWaitForDesktop(rights, linkedGrant.rights, fusion,
                                   desktopWaitProtocol, linkedGrant.personal()))
        return false;
      discardDesktop();
      reset();
      live.clear();
      const auto valid = [&] {
        if (panel.requested() || !panel.sameSession() || workspace->cancel ||
            workspace->grantRevoked || workspace->pauseRequest == 1 ||
            gate.explicitPause() || !desktopSession.unlocked())
          return false;
        if (permission() != linkedGrant ||
            (account && !zeph::desktopAccountMatches(
                linkedGrant.rights, account->ceiling(), account->temporary(),
                peer.remoteKey(), account->peerIdentity()))) {
          desktopEnd = DesktopEnd::Trust;
          return false;
        }
        return true;
      };
      if (!valid())
        return false;
      workspace->stage = Workspace::Stage::DesktopAway;
      panel.waitForDesktop(true);
      const bool fresh = desktopWaitProtocol == zeph::reconnectControl;
      auto pause = message(L"desktopWait");
      if (fresh)
        pause.Insert(L"reconnect", JsonValue::CreateBooleanValue(true));
      if (followDesktop)
        pause.Insert(L"follow", JsonValue::CreateBooleanValue(true));
      send(pause);
      std::cout << "desktop=waiting\n";
      if (fresh)
        std::cout << "desktop=fresh-connection-required\n";
      const auto began = GetTickCount64();
      zeph::DesktopReturn wait(began);
      using State = zeph::DesktopReturn::State;
      std::wstring ticket;
      bool acknowledged = false;
      auto review = Clock::now();
      while (true) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT)
            return false;
          if (!workspace->dispatch(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
          }
        }
        if (panel.requested())
          workspace->cancel = true;
        if (workspace->cancel || workspace->grantRevoked ||
            workspace->pauseRequest == 1 || gate.explicitPause() ||
            !panel.sameSession())
          return false;
        if (Clock::now() >= review) {
          if (!valid())
            return false;
          review = Clock::now() + 500ms;
        }
        const auto now = GetTickCount64();
        const auto stage = wait.update(now, true, interactiveDesktop());
        if (stage == State::End) {
          if (now >= began && now - began >= zeph::DesktopReturn::timeoutMs)
            desktopEnd = DesktopEnd::Timeout;
          return false;
        }
        if (stage == State::Ready && ticket.empty()) {
          GUID id{};
          wchar_t text[39]{};
          if (!valid() || FAILED(CoCreateGuid(&id)) ||
              !StringFromGUID2(id, text, 39))
            return false;
          ticket = text;
          auto ready = message(L"desktopReady");
          str(ready, L"ticket", ticket);
          send(ready);
          std::cout << "desktop=ready\n";
        }
        bool resume = false;
        for (auto &e : account ? account->pump(peer) : peer.poll()) {
          if (e.kind == zeph::Event::Fault || e.kind == zeph::Event::Interrupted ||
              e.kind == zeph::Event::Rejoined || e.kind == zeph::Event::Pair)
            return false;
          if (e.kind != zeph::Event::Control || e.text.size() > 512)
            continue;
          J packet{nullptr};
          if (!J::TryParse(to_hstring(e.text), packet))
            return false;
          const auto action = packet.GetNamedString(L"action", L"");
          if (action == L"goodbye") {
            desktopEnd = DesktopEnd::Peer;
            return false;
          }
          if (action != L"desktopResume" && action != L"desktopReconnect")
            continue;
          if (acknowledged || (action == L"desktopReconnect") != fresh)
            return false;
          // Only the new, single-use ticket is accepted. Never put an old
          // command back in the input queue, even after a successful return.
          if (resume || ticket.empty() || packet.Size() != 3 ||
              number(packet, L"epoch") != epoch ||
              packet.GetNamedString(L"ticket", L"") != std::wstring_view(ticket))
            return false;
          resume = true;
        }
        if (resume) {
          if (wait.update(GetTickCount64(), valid(), interactiveDesktop()) != State::Ready)
            return false;
          if (fresh) {
            // Acknowledge exactly one request and wait only for goodbye.
            // Never republish media or reopen data channels on this Peer.
            auto response = message(L"desktopReconnect");
            str(response, L"ticket", ticket);
            send(response);
            acknowledged = true;
            std::cout << "desktop=reconnect-confirmed\n";
            continue;
          }
          gate.holdForLink(true, GetTickCount64());
          gate.invalidate();
          reset();
          if (!valid() || !interactiveDesktop())
            return false;
          returningToDesktop = ticket;
          desktopSelection.requireClick();
          gate.beginHandoff(GetTickCount64());
          lastVersion = gate.version();
          panel.waitForDesktop(false);
          pulse.begin(peer.localNetwork(), GetTickCount64());
          refresh();
          pollLink();
          std::cout << "desktop=resumed\n";
          return true;
        }
        std::this_thread::sleep_for(35ms);
      }
    };
    if (workspace && !account)
      workspace->waitForPair();
    for (;;) {
      timing.completed("wait");
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        // PeekMessage can run synchronous broadcasts before returning the
        // next queued event. Time them separately from a local repaint.
        timing.completed("message-queue");
        if (!approval.dispatchKey(msg) && !(workspace && workspace->dispatch(msg))) {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
        timing.completed(msg.message == WM_PAINT ? "local-paint" : "local-messages");
      }
      timing.completed("message-queue");
      if (layout.pollReturns()) {
        scan = {};
        if (approved && interactiveDesktop())
          sendDisplayAccess();
      }
      if (privacy.pending() && privacy.poll(personalDisplay() && workspace->allowPrivacy.load() && grantedForClick() &&
              !gate.paused() && desktopSession.unlocked() && interactiveDesktop()) &&
          approved && !closing && interactiveDesktop())
        sendDisplayAccess();
      if (panel.requested()) {
        if (workspace)
          workspace->cancel = true;
        std::cout << "stop=local-button\n";
        return 0;
      }
      if (auto chosen = layout.changing() ? std::nullopt : panel.takeRestore()) {
        if (chosen->empty())
          localRestore = true;
        else
          returnedLocally.insert(*chosen);
        release("local-restore");
        automation.cancel();
        layout.restore(*chosen);
        panel.status(layout.movedApps());
        gate.invalidate();
        scan = {};
      }
      if (workspace && workspace->grantRevoked)
        return invalidated();
      if (workspace && workspace->cancel)
        return 0;
      if (refusal && Clock::now() >= refusal->deadline)
        return 1;
      if (approved && workspace && workspace->unified) {
        const int request = workspace->pauseRequest.exchange(-1);
        if (request >= 0)
          gate.pause(request != 0, GetTickCount64());
      }
      if (!workspace && _kbhit() && tolower(_getch()) == 'q') {
        std::cout << "stop=console-q\n";
        return 0;
      }
      if (approved && !panel.sameSession(canElevateHuman()))
        return desktopUnavailable();
      if ((approved || approval.pending()) &&
          (!interactiveDesktop() || (approved && canElevateHuman() && !desktopSession.unlocked()))) {
        if (approved && serveSecureDesktop())
          continue;
        if (waitForDesktop())
          continue;
        return finishDesktopWait();
      }
      if (approved && agentSession &&
          !agentLease.live(GetTickCount64(), zeph::utcSeconds())) {
        automation.cancel();
        peer.finish(R"({"type":"agentExpired"})");
        returnToAccount();
        return 0;
      }
      if (approved && linked && Clock::now() >= checkTrust) {
        checkTrust = Clock::now() + 1s;
        if (permission() != linkedGrant)
          return invalidated();
      }
      if (approved)
        releaseLostFocus();
      if (approved)
        tickData();
      if (layout.changing())
        finishLayoutChange();
      timing.completed("access");
      pollLink();
      timing.completed("control");
      if (!layout.changing())
        panel.refreshDisplay();
      timing.completed("local-panel");
      updateAccess();
      if (approved && workspace && workspace->unified) {
        using Stage = Workspace::Stage;
        const auto state = gate.explicitPause()    ? Stage::Paused
                           : gate.waitingForLink() ? Stage::Link
                           : gate.paused()         ? Stage::Local
                                                   : Stage::Sharing;
        if (workspace->stage.load() != state)
          workspace->stage = state;
      }
      // Creating a new stream for an Office toolbar can take longer
      // than the first-letter deadline. Keep servicing local input, link
      // state, rule changes and the ordered control channel. Defer only
      // routine discovery and frame creation while the handoff is pending.
      timing.completed("access");
      if (approved && !layout.changing() && !selection.waiting() &&
          (Clock::now() >= scan || !destroyed.empty() ||
           windowChange.poll(Clock::now(), [&](uint64_t id, uint64_t geometry) {
             auto i = live.find(id);
             if (i == live.end() || i->second.geometry != geometry)
               return false;
             const auto &l = i->second;
             return !current(l.source) ||
                    (l.closePending && !IsWindowEnabled(l.source.window));
           })))
        refresh();
      auto events = account ? account->pump(peer) : peer.poll();
      timing.completed("transport");
      for (auto &e : events) {
        if (refusal && e.kind != zeph::Event::Control) {
          if (e.kind == zeph::Event::Open || e.kind == zeph::Event::Route ||
              e.kind == zeph::Event::ServiceStatus)
            continue;
          return 1;
        }
        if (e.kind == zeph::Event::Fault) {
          privacy.stop();
          if (approved && layout.active() && !closing) {
            endData();
            release("transport-loss");
            automation.cancel();
            layout.onTransportLoss(restoreDelay);
            std::cout << "layout=transport-loss seconds=" << restoreDelay
                      << "\n";
          }
          if (approval.pending())
            std::cout << "consent=abandoned\n";
          if (e.text == "peer closed" ||
              (account && approved && e.text == "account-closed")) {
            returnToAccount();
            std::cout << "stop=peer-closed\n";
            return 0;
          }
          std::cerr << e.text << "\n";
          return 1;
        }
        if (e.kind == zeph::Event::Interrupted || e.kind == zeph::Event::Rejoined) {
          const bool down = e.kind == zeph::Event::Interrupted;
          pulse.transport(gate, down, GetTickCount64());
          updateAccess("link-rejoin");
          if (!down)
            pollLink();
          continue;
        }
        if (e.kind == zeph::Event::Route) {
          std::cout << "ICE " << e.text << "\n";
          for (auto &[_, l] : live) {
            l.sendDelay = {};
            l.sendWindow = {};
            l.pacing.sender(0, Clock::now());
          }
          changeVideo();
        }
        if (e.kind == zeph::Event::Pair) {
          if (account && account->peerIdentity() != peer.remoteKey())
            return 1;
          const auto known = permission();
          auto *b = zeph::bridge::ensureActiveConnected(false);
          const bool bridgeReady = b && b->connected();
          std::cout << "bridge=" << (bridgeReady ? "connected" : "unavailable") << "\n";
          if (!interactiveDesktop() && !(bridgeReady && known.personal() && (known.rights & zeph::Input))) {
            // Pair authenticates both devices, but does not identify the
            // request. Give every peer the same short window to confirm.
            // Never enter consent, enrollment or sharing on this connection.
            refusal = DesktopRefusal{known, Clock::now() + 3s};
            continue;
          }
          // One local invitation opens one prompt, never an approval.
          pairingInvited = workspace && workspace->trustedOnly &&
                           workspace->takePairing(GetTickCount64());
          canOfferNearby = !account && workspace && workspace->unified &&
                           (!workspace->trustedOnly || options.nearby || pairingInvited) &&
                           !workspace->folder && peer.localNetwork();
          if (canOfferNearby)
            pairBinding = e.text;
          if (workspace && workspace->trustedOnly && !pairingInvited &&
              !known.rights && !canOfferNearby) {
            peer.finish(R"({"type":"pairRequired"})");
            return 0;
          }
          if (workspace) {
            workspace->stage = Workspace::Stage::Verify;
            workspace->paired();
          }
          approval.show(to_hstring(e.text).c_str(), options.tr,
                        canRemember,
                        account ? account->ceiling() : zeph::knownRights,
                        workspace && workspace->folder
                            ? workspace->folder.path()
                            : std::filesystem::path{},
                        workspace && workspace->unified ? &workspace->consent
                                                        : nullptr,
                        known.rights != 0 || canOfferNearby || (account && account->personal()));
          std::cout << "consent=pending\n";
        }
        if (e.kind == zeph::Event::Control && !approved) {
          if ((!refusal && !approval.pending()) || e.text.size() > 512)
            return 1;
          if (confirmed && pendingCode) {
            pendingCode = false;
            const auto answer = J::Parse(to_hstring(e.text));
            if (answer.Size() != 2 || answer.GetNamedString(L"action", L"") != L"pairProof" ||
                !peer.localNetwork() || !interactiveDesktop() || approval.expired())
              return 1;
            const auto receipt = pairCode.accept(to_string(answer.GetNamedString(L"proof", L"")));
            if (receipt.empty() || !approval.verifiedCode()) {
              peer.finish(R"({"type":"consentDenied"})");
              return 0;
            }
            sendPairing(zeph::PairCode::receiptMessage(receipt));
            std::cout << "peer=verified\n";
            continue;
          }
          if (confirmed)
            return 1;
          auto confirm = J::Parse(to_hstring(e.text));
          watch = confirm.GetNamedBoolean(L"viewOnly", false);
          const auto initialView = confirm.GetNamedString(L"view", refusal ? L"" : L"desktop");
          preferFusion = initialView == L"standard" || initialView == L"hd";
          const auto agentMask = number(confirm, L"agentMask");
          const bool nearby = number(confirm, L"pairCode") == 1;
          localOnly = workspace && workspace->unified && workspace->localApproval;
          // Distinct versions prevent downgrades to an ordinary quick entry.
          if (confirm.GetNamedString(L"action", L"") != L"confirm" ||
              number(confirm, L"version") != (nearby ? 5u : agentMask ? 4u : watch ? 3u : 2u))
            return 1;
          const auto first = confirm.HasKey(L"protoMin") ? number(confirm, L"protoMin") : 2;
          const auto last = confirm.HasKey(L"protoMax") ? number(confirm, L"protoMax") : 2;
          const unsigned common = zeph::commonProtocol(first, last);
          if (workspace) {
            std::lock_guard lock(workspace->versionMutex);
            workspace->releaseOffer.clear();
            workspace->releaseTicket.clear();
            workspace->releaseStep.clear();
            workspace->releaseOp = 0;
            workspace->releasePercent = 0;
            workspace->peerBuild = zeph::reportedBuild(to_string(confirm.GetNamedString(L"build", L"")));
            workspace->peerProtocol = common;
            workspace->peerProtocolMin = common ? int(first) : 0;
            workspace->peerProtocolMax = common ? int(last) : 0;
            workspace->protocolRejected = !common;
          }
          if (!common) {
            auto rejection = message(L"protocolMismatch");
            versionFields(rejection);
            peer.finish(to_string(rejection.Stringify()));
            return 1;
          }
          confirmed = true;
          fileVersion = number(confirm, L"fileVersion");
          focusProtocol = number(confirm, L"focusVersion") == 1;
          separatePointer = number(confirm, L"pointerVersion") == 1;
          supportsPulse = number(confirm, L"inputHeartbeat") == 1;
          artworkRequested = number(confirm, L"artworkVersion") == 1;
          if (number(confirm, L"sdpZip") == 1)
            peer.allowCompactDescription();
          supportsConsentResult = number(confirm, L"consentResult") == 1;
          followDesktop = number(confirm, L"desktopFollow") == 1;
          const auto waitVersion = number(confirm, L"desktopWait");
          if (waitVersion == zeph::resumeControl || waitVersion == zeph::reconnectControl)
            desktopWaitProtocol = static_cast<uint32_t>(waitVersion);
          offerLockReturn = desktopWaitProtocol == zeph::reconnectControl &&
                            number(confirm, L"lockReturn") == 1;
          if (refusal) {
            const auto grant = permission();
            if (Clock::now() >= refusal->deadline || !canRemember ||
                !workspace->unified || workspace->folder || localOnly ||
                workspace->cancel || workspace->grantRevoked || workspace->grantChanged ||
                workspace->pauseRequest == 1 || !grant.personal() ||
                grant != refusal->original || !supportsPulse || !supportsConsentResult ||
                !offerLockReturn || number(confirm, L"version") != 2 ||
                !confirm.GetNamedBoolean(L"remember", false) ||
                !confirm.GetNamedBoolean(L"quick", false) ||
                !confirm.GetNamedBoolean(L"personal", false) ||
                confirm.GetNamedBoolean(L"viewOnly", true) ||
                confirm.GetNamedBoolean(L"fresh", true) ||
                confirm.GetNamedBoolean(L"retain", true) ||
                confirm.HasKey(L"agentMask") || confirm.HasKey(L"agentNonce") ||
                confirm.HasKey(L"pairCode") || confirm.HasKey(L"documentRequest") ||
                (initialView != L"desktop" && initialView != L"standard") ||
                !zeph::canWaitForDesktop(grant.rights, grant.rights, preferFusion,
                                         desktopWaitProtocol, true) ||
                (!account && !workspace->trustedOnly) ||
                (account && (!account->personal() || account->temporary() ||
                             account->ceiling() != grant.rights ||
                             account->peerIdentity() != peer.remoteKey())))
              return 1;
            peer.finish(R"({"type":"desktopUnavailable"})");
            if (account)
              workspace->returnAccount = true;
            std::cout << "stop=desktop-unavailable-before-share\n";
            return 0;
          }
          selectCodec(confirm);
          rememberMac = canRemember && confirm.GetNamedBoolean(L"remember", false);
          quickRequested = rememberMac && !workspace->folder &&
                           confirm.GetNamedBoolean(L"quick", false);
          const bool fresh = rememberMac && confirm.GetNamedBoolean(L"fresh", false);
          const auto onceLimit = number(confirm, L"oneUse");
          if (confirm.HasKey(L"oneUse") &&
              ((!confirm.GetNamedBoolean(L"fresh", false) &&
                !(account && account->temporary())) ||
               watch || (account && account->personal()) || nearby || quickRequested || agentMask ||
               !zeph::validOneUse(onceLimit)))
            return 1;
          if (nearby) {
            if (!canOfferNearby || !supportsPulse || !supportsConsentResult ||
                !peer.localNetwork() || quickRequested || fresh || agentMask ||
                !workspace->admitNearby(GetTickCount64()) || !interactiveDesktop()) {
              peer.finish(R"({"type":"pairRequired"})");
              return 0;
            }
            if (localOnly) {
              if (!approval.requireLocal(0, watch, rememberMac))
                return 1;
              sendPairing(zeph::PairCode::localConfirmation);
              continue;
            }
            auto pin = zeph::PairCode::generate();
            const auto offer = pairCode.offer(pairBinding, pin);
            const bool shown = !offer.empty() &&
                approval.nearby(std::wstring(pin.begin(), pin.end()), rememberMac, watch);
            SecureZeroMemory(pin.data(), pin.size());
            if (!shown)
              return 1;
            pendingCode = true;
            sendPairing(zeph::PairCode::offerMessage(offer));
            continue;
          }
          if (quickRequested || fresh)
            linkedGrant = permission();
          if (account && account->personal()) {
            // Do not grant from a roster or an incoming request. Wait for
            // a signed pair on the approved DTLS connection, then re-read
            // the local policy in case of a concurrent revocation.
            if (!quickRequested || !supportsPulse || fresh || agentMask ||
                !confirm.GetNamedBoolean(L"personal", false) ||
                !workspace->unified || account->temporary() ||
                account->peerIdentity() != peer.remoteKey())
              return 1;
            std::lock_guard lock(workspace->trustMutex);
            auto trust = loadTrust(workspace->state, domain);
            const auto now = zeph::utcSeconds();
            auto result = trust.personalOffer(trustId(), now);
            // Only a live signed request matching the exact Windows prompt
            // may upgrade a legacy grant. Recheck it again before saving.
            const auto upgrade = std::exchange(workspace->hdUpgrade, std::nullopt);
            if (upgrade) {
              if (watch || initialView != L"hd" ||
                  !upgrade->matches(trust, trustId(), account->ceiling(), now))
                return 1;
              confirmedHd = upgrade;
              result = {account->ceiling(), upgrade->prior.since,
                        zeph::LocalGrant::indefinite, zeph::LocalGrant::Personal};
            }
            if (!result.rights || (account->ceiling() & ~result.rights) ||
                (watch && (account->ceiling() & ~zeph::viewingRights))) {
              peer.finish(R"({"type":"pairRequired"})");
              return 0;
            }
            enrollOwner = confirmedHd || !trust.entries.contains(trustId());
            linkedGrant = result;
          }
          if (agentMask) {
            if (localOnly) {
              peer.finish(R"({"type":"consentDenied"})");
              return 0;
            }
            if (!quickRequested || fresh || watch || !supportsPulse ||
                !workspace || !workspace->unified || initialView != L"standard" ||
                agentMask > zeph::knownRights ||
                (account && account->ceiling() != agentMask))
              return 1;
            std::lock_guard lock(workspace->trustMutex);
            auto &invite = workspace->agentInvite;
            if (!invite.consume(bool(account), trustId(),
                                to_string(confirm.GetNamedString(L"agentNonce", L"")),
                                linkedGrant, uint32_t(agentMask), GetTickCount64(),
                                zeph::utcSeconds()))
              return 1;
            agentLease = invite;
            invite = {};
            agentSession = background = true;
            workspace->agentSharing = true;
            rights = uint32_t(agentMask);
          }
          const bool keep = fresh && linkedGrant.rights &&
                            confirm.GetNamedBoolean(L"retain", false);
          if ((quickRequested && !linkedGrant.rights) ||
              (workspace && workspace->trustedOnly && !pairingInvited &&
               !quickRequested &&
               !(fresh && linkedGrant.rights))) {
            peer.finish(R"({"type":"pairRequired"})");
            return 0;
          }
          if (quickRequested && localOnly) {
            const auto ceiling = account ? account->ceiling() : zeph::knownRights;
            const auto exact = zeph::sessionScope(linkedGrant.rights & ceiling, watch);
            if (!exact || !approval.requireLocal(exact, watch))
              return 1;
            if (confirm.GetNamedBoolean(L"personal", false))
              sendPairing(zeph::PairCode::localConfirmation);
          }
          if (!quickRequested) {
            if (!keep)
              linkedGrant = {};
            approval.confirm(rememberMac, watch, keep, initialView == L"hd",
                             fresh && initialView == L"standard" &&
                                 confirm.GetNamedBoolean(L"documentRequest", false),
                             uint32_t(onceLimit));
          }
          std::cout << "peer=verified\n";
          continue;
        }
        if (e.kind == zeph::Event::Control && approved) {
          if (readRules() != rules)
            refresh();
          receiveControl(J::Parse(to_hstring(e.text)), e.text.size());
          if (closing) {
            returnToAccount();
            std::cout << "stop=viewer-quit\n";
            return 0;
          }
        }
      }
      timing.completed("control");
      if (approved && selection.waiting()) {
        if (readRules() != rules)
          refresh();
        flushSelection();
      }
      if (approval.pending()) {
        const bool expired = approval.expired();
        if (expired || approval.decision() == IDNO) {
          std::cout << (expired ? "consent=expired\n" : "consent=denied\n");
          // The confirmed, authenticated peer opted into a terminal result.
          // No capabilities, device metadata or window records are sent.
          if (account && !account->temporary() && account->personal() &&
              workspace && !workspace->cancel)
            workspace->returnAccount = true;
          if (confirmed && supportsConsentResult)
            peer.finish(expired ? R"({"type":"consentExpired"})"
                                : R"({"type":"consentDenied"})");
          return 0;
        }
        if (confirmed && (approval.decision() == IDYES || (quickRequested && !localOnly))) {
          const bool bridgeReady =
              zeph::bridge::activeClient() && zeph::bridge::activeClient()->connected();
          const bool allowSecureEntry =
              bridgeReady && quickRequested && linkedGrant.personal() && !watch &&
              !agentSession && !localOnly && (linkedGrant.rights & zeph::Input);
          if (!interactiveDesktop() && !allowSecureEntry)
            return desktopUnavailable();
          fastEntry = quickRequested;
          const auto ceiling = account ? account->ceiling() : zeph::knownRights;
          if (!agentSession)
            rights = zeph::sessionScope(
                (fastEntry ? linkedGrant.rights : approval.rights()) & ceiling,
                watch);
          if (!(rights & (zeph::Desktop | zeph::Fusion)))
            return 1;
          if (fastEntry) {
            if (localOnly && approval.rights() != rights)
              return 1;
            if (enrollOwner) {
              // A refused or abandoned first request must leave no grant.
              std::lock_guard lock(workspace->trustMutex);
              auto trust = loadTrust(workspace->state, domain);
              const auto now = zeph::utcSeconds();
              const bool current = confirmedHd
                  ? confirmedHd->matches(trust, trustId(), linkedGrant.rights, now)
                  : !trust.entries.contains(trustId()) &&
                    trust.personalOffer(trustId(), now).rights == linkedGrant.rights;
              if (!account || !account->personal() || workspace->cancel || !current ||
                  !trust.rememberPersonal(trustId(), linkedGrant, now) ||
                  !saveTrust(workspace->state, trust, domain))
                return 1;
              workspace->savedPair = true;
            }
            if (permission() != linkedGrant)
              return 1;
            linked = true;
          } else if (workspace && rememberMac && approval.remember()) {
            std::lock_guard guard(workspace->trustMutex);
            auto trust = loadTrust(workspace->state, domain);
            const auto now = zeph::utcSeconds();
            auto owner = zeph::LocalGrant::owner(now);
            if (watch) {
              owner.rights = zeph::viewingRights;
              owner.options = zeph::LocalGrant::Personal;
            }
            const bool saved = approval.personal()
                ? !account && canOfferNearby && !agentSession && owner.rights == rights &&
                      trust.rememberPersonal(trustId(), owner, now)
                : trust.remember(trustId(), rights, now, approval.days(),
                                 approval.persist(), bool(account));
            if (!saved || !saveTrust(workspace->state, trust, domain))
              return 1;
            linkedGrant = trust.entries.at(trustId());
            linked = true;
            workspace->savedPair = workspace->unified && !account;
          } else if (linkedGrant.rights) {
            // Extra rights belong to this session alone. Keep monitoring the
            // original grant, including revocation during manual approval.
            if (permission() != linkedGrant)
              return 1;
            retained = linked = true;
          }
          if (linked && workspace && account && !account->temporary() &&
              !account->binding().empty()) {
            try {
              // A proof joins two already verified rows on this viewer. It
              // never creates a LAN grant or unlocks LAN discovery.
              routeProof = zeph::card::sign(*loadHostKey(workspace->state),
                                             account->binding());
            } catch (...) {
              routeProof.clear(); // A damaged LAN key must not block service.
            }
          }
          if (linked && workspace) {
            // The UI blocks grant changes during verification. Publish the
            // exact key before changing stage to Sharing.
            std::lock_guard guard(workspace->trustMutex);
            workspace->agentInvite = {};
            workspace->grantPeer = trustId();
          }
          fusion = !(rights & zeph::Desktop) ||
                   (preferFusion && (rights & zeph::Fusion));
          const auto extras = fastEntry && !agentSession && !watch
                                  ? linkedGrant.options : 0u;
          allowWriteback = !watch && zeph::granted(rights, zeph::fileRights) &&
              (fastEntry ? bool(extras & zeph::LocalGrant::WriteBack) : approval.writeback());
          allowRecycle = !watch && fileVersion >= 6 &&
              zeph::granted(rights, zeph::fileRights) &&
              (fastEntry ? bool(extras & zeph::LocalGrant::Recycle) : approval.recycle());
          allowDocuments = !watch &&
              zeph::granted(rights, zeph::Fusion | zeph::Launch | zeph::Input | zeph::FileReceive) &&
              (fastEntry ? bool(extras & zeph::LocalGrant::OpenDocuments) : approval.openDocuments());
          if (workspace && workspace->folder && fileVersion < 5) {
            rights &= ~(zeph::fileRights | zeph::ClipFile);
            allowDocuments = allowWriteback = allowRecycle = false;
            std::cout << "exchange=viewer-missing-shared-folder-support\n";
          }
          pendingCode = false;
          pairCode.clear();
          auto targets = fastEntry || watch ? zeph::Targets{} : approval.targets();
          approval.close();
          // An idle listener is not a new share. Only an authorized session
          // may shorten a pending recovery, before its first capture.
          if (!agentSession)
            layout.prepareShare();
          panel.show(options.theme, rights, trustId());
          if (rights & (zeph::Input | zeph::Automate))
            gate.beginHandoff(GetTickCount64());
          observeHandoff();
          // A first pairing is eligible only after its exact personal
          // grant has actually been saved. Local confirmation still wins.
          followDesktop = followDesktop && linked && linkedGrant.personal() &&
              !retained && !localOnly && !watch && !agentSession && canRemember &&
              (!account || (account->personal() && !account->temporary())) &&
              zeph::canWaitForDesktop(rights, linkedGrant.rights, fusion,
                                      zeph::reconnectControl, true);
          if (followDesktop)
            desktopWaitProtocol = zeph::reconnectControl;
          if ((desktopWaitProtocol && (fastEntry || followDesktop)) ||
              (linked && linkedGrant.personal() && !watch && !agentSession))
            desktopSession.observe(panel.clipboardOwner());
          separateArtwork = artworkRequested && (rights & zeph::Fusion) &&
                            peer.port(zeph::Stream::Artwork).begin();
          beginData(std::move(targets));
          approved = true;
          peer.startup().mark(acceptedAt);
          if (pace && (rights & zeph::Input)) {
            auto wake = std::make_shared<winrt::handle>(
                CreateEventW(nullptr, FALSE, FALSE, nullptr));
            if (*wake && peer.onControlReady(
                             [wake] { SetEvent(wake->get()); }))
              controlReady = std::move(wake);
          }
          lastVersion = gate.version();
          std::cout << "grants=" << rights << "\n";
          std::cout << "consent=approved\n";
          timing.completed("approval");
          updateElevationHook();
          if (interactiveDesktop() && desktopSession.unlocked()) {
            reset();
            refresh();
          }
          if (supportsPulse && (rights & zeph::Input)) {
            pulse.begin(peer.localNetwork(), GetTickCount64());
            pollLink();
          }
          if (pulse.enabled() || !(rights & ~zeph::viewingRights))
            peer.allowLinkRecovery();
        }
      }
      if (approved) {
        if (!interactiveDesktop() || (canElevateHuman() && !desktopSession.unlocked())) {
          if (serveSecureDesktop())
            continue;
          if (waitForDesktop())
            continue;
          return finishDesktopWait();
        }
        pollLink();
        tickAdminLaunch();
        tickDocument();
        tickDropPreview();
        tickDrop();
        tickFinderDrag();
        tickSound();
#ifdef ZP_WINDOWS_QUICK
        tickTray();
        finishCheck();
#endif
      }
      if (approved && automation.sourceId()) {
        auto target = agentTarget(automation.sourceId());
        automation.poll(target ? &*target : nullptr,
                        [this](J value) { send(value); });
      }
      // After crossing the drag threshold the active drop and its feedback
      // must remain visible. Discovery is still deferred until release.
      if (!approved || (background && voices.empty()))
        mediaSession.reset();
      else if (!mediaSession)
        mediaSession.emplace();
      // Leave the last presentation in place while the worker moves windows.
      // No frames or pointer positions from intermediate screens may escape.
      if (approved && !layout.changing() && (!selection.waiting() || selection.staged())) {
        feedVideo();
        sendPointer();
      }
      timing.completed("poll");
      if (approved && !background && (rights & zeph::Input) && peer.controlPending())
        continue;
      if (!approved || background) {
        std::this_thread::sleep_for(15ms);
      } else {
        LARGE_INTEGER due{};
        due.QuadPart = -(pollHz >= 90                  ? 17000LL
                         : inputSource || pollHz >= 60 ? 30000LL
                                                      : 65000LL);
        if (pace &&
            SetWaitableTimer(pace.get(), &due, 0, nullptr, nullptr, FALSE)) {
          // Wake the normal loop only. Desktop and input authorization
          // are checked there before the ordered queue is processed.
          if (controlReady && (rights & zeph::Input)) {
            HANDLE waits[]{pace.get(), controlReady->get()};
            WaitForMultipleObjects(2, waits, FALSE, 16);
          } else {
            WaitForSingleObject(pace.get(), 16);
          }
        } else {
          std::this_thread::sleep_for(4ms);
        }
      }
    }
  }
};
int wmain(int argc, wchar_t **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if ((argc == 4 || argc == 5) && !wcscmp(argv[1], L"--system-helper")) {
    init_apartment(apartment_type::multi_threaded);
    const bool isTest = argc == 5 && !wcscmp(argv[4], L"test");
    return zeph::bridge::runSystemHelper(argv[2], argv[3], isTest);
  }
  if (argc == 2 && !wcscmp(argv[1], L"--speaker-session"))
    return SpeakerLease::run();
  const bool login = argc == 2 && !wcscmp(argv[1], L"--login");
#ifdef ZP_WINDOWS_QUICK
  std::wstring bridgeNonce;
  const bool hasBridge =
      argc == 5 && !wcscmp(argv[3], L"--bridge") &&
      zeph::bridge::validNonce(argv[4]);
  if (hasBridge)
    bridgeNonce = argv[4];
  const bool managedTest =
      (argc == 3 || hasBridge) && !wcscmp(argv[1], L"--managed-test");
  const bool managed =
      managedTest || ((argc == 3 || hasBridge) && !wcscmp(argv[1], L"--managed"));
  if (managed && !zeph::managed::active(argv[2]))
    return ERROR_ACCESS_DENIED;
  const bool recovered = argc >= 2 && !wcscmp(argv[1], L"--recovered");
  const DWORD previousExit =
      recovered && argc == 4 ? SessionRecovery::readExit(argv[3]) : 0;
  if (recovered && argc != 3 && !previousExit)
    return 2;
#else
  constexpr bool recovered = false, managed = false;
#endif
  const bool gui = login || recovered || managed || argc == 1 ||
                   (argc == 3 && !wcscmp(argv[1], L"--workspace"));
#ifdef ZP_WINDOWS_QUICK
  const bool smoke = argc == 2 && !wcscmp(argv[1], L"--workspace-smoke");
  init_apartment(gui || smoke ? apartment_type::single_threaded
                              : apartment_type::multi_threaded);
#else
  init_apartment(apartment_type::multi_threaded);
#endif
  try {
#ifdef ZP_WINDOWS_QUICK
    if (argc == 5 && !wcscmp(argv[1], L"--crash-recovery"))
      return SessionRecovery::monitor(argv[2], argv[3], argv[4]);
    if (smoke)
      return smokeQuickWorkspace();
#endif
    if (argc == 5 && !wcscmp(argv[1], L"--layout-guard"))
      return WindowLayout::guard(argv[2], wcstoul(argv[3], nullptr, 10),
                                 argv[4]);
    if (argc == 2 && !wcscmp(argv[1], L"--uia-worker"))
      return zeph::uia::worker();
    if (argc == 2 && !wcscmp(argv[1], L"--version")) {
      std::cout << "Zephpane " << zeph::buildId() << "\n";
      return 0;
    }
    if (argc == 2 && !wcscmp(argv[1], L"--displays")) {
      for (auto &s : displays())
        std::wcout << s.display << L" " << s.rect.left << L"," << s.rect.top
                   << L" " << s.rect.right - s.rect.left << L"x"
                   << s.rect.bottom - s.rect.top << L" primary=" << s.primary
                   << L" dpi=" << s.dpi << L" virtual="
                   << WindowLayout::eligible(s) << L" adapter="
                   << WindowLayout::adapter(s) << L"\n";
      return 0;
    }
    if (argc == 2 && !wcscmp(argv[1], L"--probe")) {
      AppIcons icons;
      auto apps = applications(&icons);
      auto count = apps.size();
      auto rows = windows(apps, {}, &icons);
      icons.finish();
      icons.collect(apps);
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
    if (!gui && argc < 2) {
      std::cerr << "Usage: ZephpaneHost 192.168.x.x:48730 [blacklist.txt]\n";
      return 2;
    }
    if (!interactiveDesktop()) {
      std::cerr << "Start the host in the logged-in Windows desktop.\n";
      return 2;
    }
    std::cout << "Zephpane " << zeph::buildId()
              << " | Q in this console ends sharing\n";
    winrt::handle exclusive(
        CreateMutexW(nullptr, FALSE, L"Local\\ZephpanePhaseOneHost"));
    if (!exclusive || GetLastError() == ERROR_ALREADY_EXISTS) {
#ifdef ZP_WINDOWS_QUICK
      if (managed)
        return ERROR_ALREADY_EXISTS;
      if (exclusive && gui && !login && !recovered && revealQuickWorkspace())
        return 0;
#endif
      std::cerr << "A host already owns this Windows session.\n";
      return 2;
    }
    std::cout << std::unitbuf;
    if (gui) {
      DWORD owners[2]{};
      if (GetConsoleProcessList(owners, 2) == 1)
        FreeConsole();
      std::filesystem::path folder;
      if (!managed && (recovered || argc == 3) &&
          !(recovered && !wcscmp(argv[2], L"-")))
        folder = argv[2];
#ifdef ZP_WINDOWS_QUICK
      // The validation installation never opens the user's daily profile.
      std::unique_ptr<QTemporaryDir> trial;
      if (managedTest) {
        trial = std::make_unique<QTemporaryDir>(
            QDir::tempPath() + "/ZephpaneServiceTrial-XXXXXX");
        if (!trial->isValid())
          return ERROR_PATH_NOT_FOUND;
        folder = trial->path().toStdWString();
        // In the disposable test installation the interactive host has no
        // parent console. Keep ordinary QA timing counters in its temporary
        // directory only, never in the real user's workspace or the service.
        SetEnvironmentVariableW(L"ZP_TRACE_TIMING", L"1");
        SetEnvironmentVariableW(L"ZP_TRACE_VIDEO", L"1");
      }
#endif
#ifdef ZP_WINDOWS_QUICK
      if (!smoke && !managedTest)
        SpeakerLease::recover();
#endif
      Workspace home(folder);
      if (managed)
        home.managedLease = argv[2];
#ifdef ZP_WINDOWS_QUICK
      struct BridgeGuard {
        ~BridgeGuard() {
          elevatedInputHook() = nullptr;
          zeph::bridge::closeActive();
        }
      } bridgeGuard;
      if (managed && !bridgeNonce.empty()) {
        zeph::bridge::configureActive(bridgeNonce, remoteInputTag(), home.state);
        elevatedInputHook() = &bridgeElevatedInput;
        if (auto *b = zeph::bridge::ensureActiveConnected(true); b && b->connected())
          b->syncAllFrom(home.state);
      }
#endif
      if (recovered && !home.prefs.recoverCrash)
        return 0;
      home.recovered = recovered;
#ifdef ZP_WINDOWS_QUICK
      home.previousExit = previousExit;
#endif
      WindowLayout::recoverOnStart(home.state, home.layoutRecovery);
#ifdef ZP_WINDOWS_QUICK
      unsigned trialSession = 0;
      return runQuickWorkspace(home, [&home, &trialSession, &trial, &folder] {
        const auto closeTrial = qScopeGuard([&trial] {
          if (trial) {
            FILE *redirected{};
            _wfreopen_s(&redirected, L"NUL", L"w", stdout);
            _wfreopen_s(&redirected, L"NUL", L"w", stderr);
          }
        });
        if (trial) {
          const auto log = folder / (L"host-" + std::to_wstring(++trialSession) + L".log");
          FILE *redirected{};
          if (_wfreopen_s(&redirected, log.c_str(), L"wx", stdout) ||
              _wfreopen_s(&redirected, L"NUL", L"w", stderr) ||
              _dup2(_fileno(stdout), _fileno(stderr)) != 0)
            return 1;
          std::cout.clear();
          std::cerr.clear();
          std::cout << std::unitbuf << "Zephpane " << zeph::buildId() << " | test instance\n";
        }
        Host host(to_string(home.address), home.state / L"blacklist.txt", &home);
        return host.run();
      }, login || managed);
#else
      while (home.show()) {
        try {
          Host host(to_string(home.address), home.state / L"blacklist.txt",
                    &home);
          home.failed = host.run() != 0;
        } catch (...) {
          home.failed = true;
        }
        home.paired();
        home.account.reset();
      }
      return 0;
#endif
    }
    Host host(to_string(argv[1]), argc > 2 ? argv[2] : L"blacklist.txt");
    return host.run();
  } catch (const hresult_error &e) {
    std::cerr << to_string(e.message()) << "\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
  }
  if (gui)
    MessageBoxW(nullptr,
                L"无法打开主机设置。请检查本机目录和权限。\nCannot open local "
                L"host settings.",
                L"Zephpane", MB_ICONERROR | MB_OK);
  return 1;
}
