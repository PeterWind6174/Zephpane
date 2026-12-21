#pragma once

#include "../service/bridge-names.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <windows.h>

namespace zeph::bridge {

struct FrameInfo {
  bool ok{};
  bool secureDesktop{};
  uint32_t width{};
  uint32_t height{};
  uint32_t stride{};
  uint64_t seq{};
  int32_t dialogX{};
  int32_t dialogY{};
  int32_t dialogW{};
  int32_t dialogH{};
  uint32_t dialogDpi{};
};

class Client {
  mutable std::mutex mu;
  HANDLE pipe{INVALID_HANDLE_VALUE};
  HANDLE frameMap{};
  uint8_t *frameView{};
  std::wstring nonce;
  ULONG tag{};

  bool transact(uint32_t op, const void *req, uint32_t reqSize,
                void *resp, uint32_t respCap, uint32_t &respOut);

public:
  Client() = default;
  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;
  ~Client() { close(); }

  bool connect(std::wstring_view bridgeNonce, ULONG remoteTag,
               int maxAttempts = 80);
  void close();
  bool connected() const;

  bool querySecureDesktop(bool &isSecure);
  UINT sendInput(UINT count, const INPUT *items, ULONG remoteTag);
  bool grabFrame(FrameInfo &info,
                 const std::function<void(const uint8_t *, int, int, int)> &consume);
  bool activateWindow(HWND hwnd);
  bool resizeWindow(HWND hwnd, int x, int y, int w, int h);
  bool closeWindow(HWND hwnd);
  bool sendSas();
  bool releaseKeys();
  bool syncStateFile(std::wstring_view fileName, std::string_view content,
                     bool isPrivate = true);
  void syncAllFrom(const std::filesystem::path &userStateDir);
};

Client *activeClient();
void configureActive(std::wstring_view bridgeNonce, ULONG remoteTag,
                     const std::filesystem::path &userStateDir);
Client *ensureActiveConnected(bool force = false);
bool connectActive(std::wstring_view bridgeNonce, ULONG remoteTag);
void closeActive();

// Fast cached integrity check: true if window belongs to a higher-integrity
// (e.g. Administrator/SYSTEM) process that UIPI blocks Medium SendInput from.
bool windowNeedsElevation(HWND hwnd);
bool cursorTargetNeedsElevation();

// Entry point for `ZephpaneHost.exe --system-helper <nonce> <ownerSid> [test]`
// launched by ZephpaneService in the active console session as LocalSystem.
int runSystemHelper(const std::wstring &bridgeNonce,
                    const std::wstring &ownerSid, bool testInstance);

} // namespace zeph::bridge
