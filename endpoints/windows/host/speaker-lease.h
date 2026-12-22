#pragma once
#include <memory>

// A same-user companion owns endpoint changes, never the capture thread.
// Losing the pipe (including a parent crash) releases the mute.
class SpeakerLease {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  enum class State { Starting, Released, Muted, Failed };
  SpeakerLease();
  ~SpeakerLease();
  unsigned long process() const;
  State update(bool mute);
  static int run();
  static void recover();
};
