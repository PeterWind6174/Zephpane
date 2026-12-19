#pragma once
#include <chrono>
#include <iostream>
#include <sstream>
#include <windows.h>

namespace zeph {
// Opt-in, local diagnostics for a bounded QA run. Output only timing,
// session-local media counters and rate control results. Never log pixels,
// input, titles, handles or network identities. Use one write per event.
template <class... T> void traceVideo(const char *stage, T... fields) {
  static const bool enabled = [] {
    wchar_t flag[2]{};
    return GetEnvironmentVariableW(L"ZP_TRACE_VIDEO", flag, 2) == 1 &&
           flag[0] == L'1';
  }();
  if (!enabled)
    return;
  using namespace std::chrono;
  auto now = duration_cast<microseconds>(steady_clock::now().time_since_epoch());
  std::ostringstream line;
  line << "video_event=" << stage << " t_us=" << now.count();
  (line << ... << fields);
  line << '\n';
  std::cerr << line.str();
}
} // namespace zeph
