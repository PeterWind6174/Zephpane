#pragma once
#include <array>

// Coordinates in physical pixels in the 2560 × 1440, 96 DPI desktop lab.
// The Windows probe verifies that each point really hits the local panel.
// An unrelated patch of unobstructed background is never proof of exclusion.
namespace panelSample {
inline constexpr std::array offsets{-132, -54, 49, 133};
inline constexpr std::array rows{29, 76, 109, 152};
inline constexpr int target = 88, targetY = 76;
} // namespace panelSample
