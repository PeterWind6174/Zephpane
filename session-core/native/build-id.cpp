#include "build-id.h"

namespace zeph {
const char *buildId() noexcept { return ZP_BUILD; }
#ifdef _WIN32
#define ZP_WIDE_LITERAL_(s) L##s
#define ZP_WIDE_LITERAL(s) ZP_WIDE_LITERAL_(s)
const wchar_t *wideBuildId() noexcept { return ZP_WIDE_LITERAL(ZP_BUILD); }
#endif
} // namespace zeph
