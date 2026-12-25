#pragma once
#include "workspace.h"
#include <algorithm>
#include <array>

// Both the portable workspace and the Win32 fallback use locally gathered
// identities. Nothing received from a controller may supply an executable.
struct ScopeApplication {
  std::wstring key, label, path;
  bool live{}, framed{}, configured{};
  std::wstring legacyId{};
  bool installed{};

  enum Option : unsigned { Hidden, NoLaunch, Deny, Inspect, Capture, Count };
  struct Flag {
    bool checked{}, editable{};
  };
  struct Access {
    std::array<Flag, Count> flags{};
    bool inherited{};
  };
  bool matches(const std::wstring &query) const {
    return query.empty() || lower(label).find(query) != query.npos ||
           path.find(query) != query.npos || key.find(query) != query.npos ||
           legacyId.find(query) != query.npos;
  }
  Access access(const HostOptions &options) const {
    const bool old = !legacyId.empty() && legacyId != key;
    const bool oldHide = old && options.hide.contains(legacyId);
    const bool oldLaunch = old && options.noLaunch.contains(legacyId);
    const bool denied = options.agentDeny.contains(path);
    const bool allowed = !denied && options.agentAllow.contains(path);
    const bool capture = allowed && options.agentCapture.contains(path);
    const bool verified = live && !path.empty();
    Access a;
    a.inherited = oldHide || oldLaunch;
    a.flags[Hidden] = {oldHide || options.hide.contains(key),
                       !key.empty() && !oldHide};
    a.flags[NoLaunch] = {oldLaunch || options.noLaunch.contains(key),
                         !key.empty() && !oldLaunch};
    a.flags[Deny] = {denied, verified || denied};
    a.flags[Inspect] = {allowed, !denied && (verified || allowed)};
    a.flags[Capture] = {capture, allowed && ((verified && !framed) || capture)};
    return a;
  }
  bool set(HostOptions &options, unsigned field, bool enabled) const {
    const auto state = access(options);
    if (field >= Count || !state.flags[field].editable ||
        state.flags[field].checked == enabled)
      return false;
    auto update = [enabled](auto &list, const auto &value) {
      if (enabled)
        list.insert(value);
      else
        list.erase(value);
    };
    switch (field) {
    case Hidden:
      update(options.hide, key);
      break;
    case NoLaunch:
      update(options.noLaunch, key);
      break;
    case Deny:
      update(options.agentDeny, path);
      break;
    case Inspect:
      update(options.agentAllow, path);
      break;
    case Capture:
      update(options.agentCapture, path);
      break;
    default:
      return false;
    }
    // Clearing a deny must not revive a hidden earlier grant.
    if (state.flags[Deny].checked || options.agentDeny.contains(path))
      options.agentAllow.erase(path);
    if (!options.agentAllow.contains(path))
      options.agentCapture.erase(path);
    return true;
  }
};

using ScopeCatalog = std::vector<ScopeApplication>;
ScopeCatalog scopeApplications(const HostOptions &working);
// Browsing may also request shell artwork. Permission scans never need it.
struct ScopeArtwork {
  AppIcons icons;
  std::map<std::wstring, App> apps;
};
ScopeCatalog scopeLibrary(const HostOptions &working, ScopeArtwork *images);

inline bool scopeVerified(const HostOptions &before, const HostOptions &after,
                          const ScopeCatalog &applications) {
  auto present = [&](const std::wstring &path, bool capture) {
    return !path.empty() && !after.agentDeny.contains(path) &&
           std::any_of(applications.begin(), applications.end(),
                       [&](const auto &app) {
                         return app.live && app.path == path &&
                                (!capture || !app.framed);
                       });
  };
  for (const auto &path : after.agentAllow)
    if ((!before.agentAllow.contains(path) ||
         before.agentDeny.contains(path)) &&
        !present(path, false))
      return false;
  for (const auto &path : after.agentCapture)
    if ((!before.agentCapture.contains(path) ||
         !before.agentAllow.contains(path) ||
         before.agentDeny.contains(path)) &&
        (!after.agentAllow.contains(path) || !present(path, true)))
      return false;
  return true;
}
