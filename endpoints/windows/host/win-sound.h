#pragma once
#include "sound.h"
#include <memory>
#include <optional>
#include <vector>

class WindowsSound {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  enum class Status { Starting, Running, Unavailable, Ended };
  // A missing process selects the current multimedia output. Process capture
  // fails closed if the OS cannot isolate exactly that process tree.
  explicit WindowsSound(std::optional<unsigned long> process, unsigned long exclude = 0);
  ~WindowsSound();
  Status take(std::vector<zeph::Stereo> &frames);
#ifdef ZP_SOUND_FIXTURE
  static void prepareOnly();
#endif
};
