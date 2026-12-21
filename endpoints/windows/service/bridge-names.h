#pragma once

#include <string>
#include <string_view>

namespace zeph::bridge {

inline constexpr std::wstring_view pipePrefix = L"\\\\.\\pipe\\ZephpaneBridge.";
inline constexpr std::wstring_view framePrefix = L"Global\\ZephpaneFrame.";
inline constexpr std::wstring_view stopPrefix = L"Global\\ZephpaneBridgeStop.";
inline constexpr std::wstring_view userActivePrefix = L"Global\\ZephpaneBridgeUser.";
inline constexpr std::wstring_view preloginIdlePrefix = L"Global\\ZephpaneBridgeIdle.";
inline constexpr std::wstring_view sasPrefix = L"Global\\ZephpaneBridgeSas.";

inline constexpr size_t maxFrameBytes = 40u * 1024u * 1024u; // Up to 4K/5K BGRA

inline bool validNonce(std::wstring_view nonce) {
  if (nonce.size() != 32)
    return false;
  for (wchar_t c : nonce) {
    if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f')))
      return false;
  }
  return true;
}

inline std::wstring pipeName(std::wstring_view nonce) {
  return std::wstring(pipePrefix) + std::wstring(nonce);
}
inline std::wstring frameMapName(std::wstring_view nonce) {
  return std::wstring(framePrefix) + std::wstring(nonce);
}
inline std::wstring stopEventName(std::wstring_view nonce) {
  return std::wstring(stopPrefix) + std::wstring(nonce);
}
inline std::wstring userActiveEventName(std::wstring_view nonce) {
  return std::wstring(userActivePrefix) + std::wstring(nonce);
}
inline std::wstring preloginIdleEventName(std::wstring_view nonce) {
  return std::wstring(preloginIdlePrefix) + std::wstring(nonce);
}
inline std::wstring sasEventName(std::wstring_view nonce) {
  return std::wstring(sasPrefix) + std::wstring(nonce);
}

} // namespace zeph::bridge
