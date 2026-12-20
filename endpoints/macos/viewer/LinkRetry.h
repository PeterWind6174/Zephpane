#pragma once
#include "trust.h"

namespace zeph {
// The saved receipt is validated separately against the local trust store.
constexpr bool canRetryLink(uint32_t saved, uint32_t current, bool watching,
                            bool personal) {
  // Never infer ownership from permission bits. The current scope must
  // exactly equal the original session, including an explicit watch limit.
  const auto ceiling = personal ? personalRights | interactiveAgent : standard;
  return (saved & viewingRights) && !(saved & ~ceiling) &&
         saved == sanitize(saved) && current == sessionScope(saved, watching);
}
} // namespace zeph
