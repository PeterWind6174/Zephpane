#pragma once
#include "request.h"
#include "uia.h"
#include <array>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

namespace zeph::uia::detail {
using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonValue;
inline void str(Json &j, const wchar_t *key, std::wstring_view value) {
  j.Insert(key, JsonValue::CreateStringValue(value));
}
inline void num(Json &j, const wchar_t *key, double value) {
  j.Insert(key, JsonValue::CreateNumberValue(value));
}
inline void flag(Json &j, const wchar_t *key, bool value) {
  j.Insert(key, JsonValue::CreateBooleanValue(value));
}
inline Json success() {
  Json j;
  flag(j, L"ok", true);
  return j;
}
inline Json failure(const wchar_t *code, bool uncertain = false) {
  Json j;
  flag(j, L"ok", false);
  str(j, L"error", code);
  if (uncertain)
    flag(j, L"uncertain", true);
  return j;
}

// Private one-shot frame, same executable at both ends. Never serialized into
// the remote request or response. Native identifiers and token key stay local.
struct Job {
  uint32_t magic = 0x5a554101, bytes{};
  DWORD parent{}, pid{}, thread{};
  HWND root{};
  HANDLE cancel{};
  FILETIME birth{}, contentBirth{};
  ULONGLONG deadline{};
  Access scope{};
  HWND provider() const { return scope.content.window ? scope.content.window : root; }
  DWORD providerPid() const { return scope.content.window ? scope.content.pid : pid; }
  std::array<UCHAR, 36> key{}; // 32-byte HMAC key + independent time mask
};
inline void checkTime(const Job &job) {
  require(WaitForSingleObject(job.cancel, 0) == WAIT_TIMEOUT, L"cancelled");
  require(GetTickCount64() < job.deadline, L"timeout");
}
void checkTarget(const Job &job);
Json inspect(const Job &job, const Request &request);
} // namespace zeph::uia::detail
