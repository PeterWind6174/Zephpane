#include "LinkRetry.h"
#include <cstdio>

int main() {
  using namespace zeph;
  auto owner = LocalGrant::owner(1);
  if (!canRetryLink(owner.rights, owner.rights, false, true) ||
      !canRetryLink(owner.rights, viewingRights, true, true))
    return 1;
  if (!owner.setAgent(true) ||
      !canRetryLink(owner.rights, owner.rights, false, true) ||
      canRetryLink(owner.rights, personalRights, false, true) ||
      canRetryLink(personalRights, owner.rights, false, true))
    return 2;
  // Do not infer ownership from a saved bit mask or retry a temporary,
  // reduced, revoked or expanded session.
  if (canRetryLink(personalRights, personalRights, false, false) ||
      canRetryLink(personalRights, viewingRights, true, false) ||
      canRetryLink(standard | Audio, standard | Audio, false, false) ||
      canRetryLink(personalRights, personalRights & ~dataRights, false, true) ||
      canRetryLink(personalRights, personalRights, true, true) ||
      canRetryLink(personalRights, 0, false, true) ||
      canRetryLink(0, viewingRights, true, true))
    return 3;
  if (canRetryLink(standard | AgentConnect, standard | AgentConnect, false, true) ||
      canRetryLink(standard | (1u << 31), viewingRights, true, true) ||
      canRetryLink(Desktop | Launch, Desktop | Launch, false, true) ||
      canRetryLink(Input, Input, false, false))
    return 4;
  if (!canRetryLink(standard, standard, false, false) ||
      !canRetryLink(Desktop | Input, Desktop, true, false) ||
      !canRetryLink(Fusion | Input | Audio, Fusion, true, true) ||
      canRetryLink(Desktop | Input, viewingRights, true, true))
    return 5;
  std::puts("link retry: exact owner, watch, previous grants and changed rights OK");
}
