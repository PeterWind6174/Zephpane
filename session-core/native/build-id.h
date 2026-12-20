#pragma once

namespace zeph {
// Defined once per build, with the same fingerprint as build-id.txt.
const char *buildId() noexcept;
#ifdef _WIN32
const wchar_t *wideBuildId() noexcept;
#endif
} // namespace zeph
