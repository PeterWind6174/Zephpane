#pragma once
#include "catalog.h"
#include "session-folder.h"
#include "uia/frame.h"
#include <filesystem>
#include <memory>
#include <optional>
namespace zeph {
class ServiceClient;
}
#include <string>
#include <string_view>

struct Language {
  int value{};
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

struct HostOptions {
  Language tr;
  unsigned delay = 3000;
  std::wstring mac;
  std::set<std::wstring> hide, noLaunch, agentAllow, agentDeny, agentCapture;
  static HostOptions load(const std::filesystem::path &state);
  bool store(const std::filesystem::path &state) const;
  bool allowsView(const App &app) const { return !hide.contains(app.id); }
  bool allowsLaunch(const App &app) const {
    return allowsView(app) && !noLaunch.contains(app.id) && !app.launch.empty();
  }
};

struct Workspace {
  std::filesystem::path state;
  HostOptions prefs;
  std::wstring savedMac;
  unsigned savedDelay{};
  int savedLanguage{};
  void saved() {
    savedMac = prefs.mac;
    savedDelay = prefs.delay;
    savedLanguage = prefs.tr.value;
  }
  std::wstring address;
  SessionFolder folder;
  bool failed = false;
  HWND waiting{};
  std::shared_ptr<zeph::ServiceClient> account;
  bool cancel = false;
  explicit Workspace(const std::filesystem::path &directory);
  ~Workspace();
  bool show();
  void waitForPair();
  void paired();
  bool dispatch(MSG &msg);
};
void setApprovalLanguage(HWND h, const Language &tr);
bool connectAccount(HWND owner, Workspace &workspace);
