#pragma once
#include <windows.h>

namespace zeph {
// Navigation keys share scan codes with the numeric keypad. A missing E0
// prefix changes how applications interpret them, especially with Num Lock.
inline INPUT keyInput(WORD vk, bool down) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = vk;
  input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  // MAPVK_VK_TO_VSC_EX can map VK_LEFT and VK_NUMPAD4 to the same
  // unprefixed code (0x4b). Preserve the requested virtual key distinction.
  if ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ||
      vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN ||
      vk == VK_APPS || vk == VK_DIVIDE || vk == VK_SNAPSHOT || vk == VK_NUMLOCK)
    input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
  return input;
}
} // namespace zeph
