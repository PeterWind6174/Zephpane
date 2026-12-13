#pragma once
// Built against the same pinned libwebrtc headers as peer.cpp. All access
// to connection objects stays on WebRTC's network thread.
#include "api/make_ref_counted.h"
#include "p2p/base/basic_ice_controller.h"
#include "p2p/base/default_ice_transport_factory.h"
#include "p2p/base/ice_controller_factory_interface.h"
#include "route-selection.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>

namespace zeph::ice {
namespace w = webrtc;
class AutoController final : public w::BasicIceController {
  using Base = w::BasicIceController;
  using Link = w::Connection;
  using Clock = std::chrono::steady_clock;
  const Link *current{};
  Upgrade<Link> upgrade;
  std::optional<Clock::time_point> firstRelay;
  std::function<w::IceRole()> role;
  std::function<bool(const Link *)> removed;
  static Path classify(const Link *c) {
    const auto &a = c->local_candidate(), &b = c->remote_candidate();
    if (a.is_relay() || b.is_relay())
      return path(true, false, false,
                  a.is_relay() ? a.relay_protocol() : b.relay_protocol());
    return path(false,
                a.is_local() && b.is_local() && a.address().IsPrivateIP() &&
                    b.address().IsPrivateIP(),
                a.address().family() == AF_INET6, a.protocol());
  }
  bool ready(const Link *c) const {
    return c && !c->pending_delete() && !c->pruned() && !removed(c) &&
           c->connected() && c->writable() && c->receiving() &&
           c->rtt_samples() > 0;
  }
  static SwitchResult recheck(int millis) {
    SwitchResult result;
    result.recheck_event.emplace(w::IceSwitchReason::ICE_CONTROLLER_RECHECK,
                                 millis);
    return result;
  }

public:
  explicit AutoController(const w::IceControllerFactoryArgs &args)
      : Base(args), role(args.ice_role_func),
        removed(args.is_connection_pruned_func) {}
  void SetSelectedConnection(const Link *selected) override {
    current = selected;
    upgrade = {};
    Base::SetSelectedConnection(selected);
  }
  void OnConnectionDestroyed(const Link *c) override {
    upgrade.forget(c);
    if (current == c)
      current = nullptr;
    Base::OnConnectionDestroyed(c);
  }
  SwitchResult ShouldSwitchConnection(w::IceSwitchReason reason,
                                      const Link *c) override {
    auto result = Base::ShouldSwitchConnection(reason, c);
    // Respect the controlling endpoint's nomination. Never force a pair
    // because of address type alone or override recovery from a weak link.
    if (role() != w::ICEROLE_CONTROLLING)
      return result;
    auto now = Clock::now();
    bool working = ready(current);
    if (current && !working) {
      upgrade = {};
      return result;
    }
    const Link *best = working ? current : nullptr;
    for (auto *link : GetConnections()) {
      if (ready(link) && (!best || classify(link) < classify(best)))
        best = link;
    }
    if (best && !relayed(classify(best)) && !current)
      return {.connection = best};
    if (!current && result.connection &&
        relayed(classify(*result.connection))) {
      if (!firstRelay)
        firstRelay = now;
      if (now - *firstRelay < std::chrono::milliseconds(900))
        return recheck(100);
    }
    if (!working)
      return result;
    if (best != current) {
      if (!upgrade.stable(best, now))
        return recheck(180);
      return {.connection = best};
    }
    upgrade = {};
    if (result.connection && classify(*result.connection) > classify(current))
      return {};
    return result;
  }
  std::vector<const Link *> PruneConnections() override {
    auto result = Base::PruneConnections();
    std::erase_if(result, [&](auto *link) {
      if (link->pending_delete())
        return false;
      return link == current ||
             (current && !current->pending_delete() &&
              (classify(link) < classify(current) ||
               (relayed(classify(link)) && !relayed(classify(current)) &&
                ready(link))));
    });
    return result;
  }
};
class Factory final : public w::IceTransportFactory,
                      private w::IceControllerFactoryInterface {
  std::unique_ptr<w::IceControllerInterface>
  Create(const w::IceControllerFactoryArgs &args) override {
    return std::make_unique<AutoController>(args);
  }

public:
  w::scoped_refptr<w::IceTransportInterface>
  CreateIceTransport(const std::string &name, int component,
                     w::IceTransportInit init) override {
    // DefaultIceTransportFactory replaces the controller factory on init.
    init.set_ice_controller_factory(this);
    return w::make_ref_counted<w::DefaultIceTransport>(
        w::P2PTransportChannel::Create(name, component, std::move(init)));
  }
};
} // namespace zeph::ice
