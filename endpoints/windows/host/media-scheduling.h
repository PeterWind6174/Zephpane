#pragma once
#include <windows.h>
#include <avrt.h>
#include <timeapi.h>

namespace zeph {
// Set and undo scheduling on the same worker. WebRTC can borrow an encode
// thread for more than one stream, so only boost it inside Encode().
class MediaThread {
  HANDLE task{};
  int previous = THREAD_PRIORITY_ERROR_RETURN;

public:
  explicit MediaThread(const wchar_t *group = nullptr) noexcept {
    if (group) {
      DWORD index = 0;
      task = AvSetMmThreadCharacteristicsW(group, &index);
    }
    if (!task) {
      const int value = GetThreadPriority(GetCurrentThread());
      if (value >= THREAD_PRIORITY_BELOW_NORMAL && value < THREAD_PRIORITY_ABOVE_NORMAL &&
          SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL))
        previous = value;
    }
  }
  MediaThread(const MediaThread &) = delete;
  MediaThread &operator=(const MediaThread &) = delete;
  ~MediaThread() {
    if (task)
      AvRevertMmThreadCharacteristics(task);
    else if (previous != THREAD_PRIORITY_ERROR_RETURN)
      SetThreadPriority(GetCurrentThread(), previous);
  }
};

// The high-resolution capture wait remains useful when Windows ignores
// period requests for an occluded process. Short MF/audio sleeps benefit
// from this request only for the lifetime of an authorized session.
class MediaSession {
  MediaThread capture{L"Games"};
  bool raised = timeBeginPeriod(1) == TIMERR_NOERROR;

public:
  MediaSession() = default;
  MediaSession(const MediaSession &) = delete;
  MediaSession &operator=(const MediaSession &) = delete;
  ~MediaSession() {
    if (raised)
      timeEndPeriod(1);
  }
};
} // namespace zeph
