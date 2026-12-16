#pragma once
#include "frame.h"
#include <cstdint>
#include <future>
#include <windows.h>
#include <winrt/Windows.Data.Json.h>

namespace zeph::uia {
// Descriptive only. A negative answer is not a grant or a foreground check.
bool higherIntegrity(DWORD pid) noexcept;
// Positive check for a newly selected ordinary target after a desktop
// switch. The caller is still responsible for the live window and focus.
bool ordinaryProcess(DWORD pid) noexcept;
using Json = winrt::Windows::Data::Json::JsonObject;

// Local facts from the approved live catalog. Never deserialize Access from a
// peer. Reductions in scope or input priority must signal the pending event.
struct Access {
  bool query{}, input{};
  uint64_t epoch{}, sourceId{}, geometry{};
  RECT frame{}; // DWMWA_EXTENDED_FRAME_BOUNDS in physical desktop pixels
  UINT dpi{};
  Content content{};
};

// Call from the host MTA. The request is snapshotted and the manual-reset
// event duplicated before returning. Poll with wait_for(0ms) on the host loop.
// No queues: a second in-flight request returns busy, even if read-only.
std::future<Json> submit(HWND root, DWORD pid, const Json &request,
                         Access access, HANDLE cancelEvent);

// Dispatch --uia-worker just after DPI and MTA initialization, before creating
// the host, acquiring the session mutex, starting WebRTC or logging anything.
int worker() noexcept;
} // namespace zeph::uia
