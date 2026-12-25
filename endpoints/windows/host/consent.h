#pragma once
#include "tcp.h"
#include "agent-invitation.h"
#include <mutex>
#include <optional>
#include <string>

// The network worker owns the request and its absolute monotonic deadline.
// Only the local workspace can submit an answer, once, for the displayed
// generation. Never wait on the UI thread from the transport thread.
class ConsentChannel {
public:
  struct Request {
    uint64_t id{}, deadline{}, showAfter{};
    std::wstring codes, folder;
    uint32_t maximum{};
    bool offerTrust{}, confirmed{}, watch{}, returning{}, hd{}, documentRequest{};
    std::wstring pin;
    bool savePersonal{}, localOnly{};
    uint32_t fixedScope{};
    bool oneUse{};
  };
  struct Decision {
    uint32_t scope{};
    bool remember{}, writeback{}, documents{}, recycle{};
    zeph::Targets ports;
    int days = zeph::LocalGrant::defaultDays;
    uint32_t persist{};
    bool personal{};
  };

private:
  mutable std::mutex lock;
  uint64_t next{};
  Request request;
  std::optional<Decision> answer;

public:
  uint64_t begin(std::wstring codes, uint32_t ceiling, bool trust,
                 std::wstring folder, uint64_t now, bool known) {
    std::lock_guard guard(lock);
    if (request.id || codes.empty())
      return 0;
    if (!++next)
      ++next;
    request = {next, now + 90000, now + (known ? 1200 : 0), std::move(codes),
               std::move(folder), zeph::sanitize(ceiling), trust};
    answer.reset();
    return next;
  }
  std::optional<Request> visible(uint64_t now) const {
    std::lock_guard guard(lock);
    if (!request.id || answer || now < request.showAfter ||
        now >= request.deadline)
      return {};
    return request;
  }
  void confirm(uint64_t id, bool persistent, bool watch, uint64_t now,
               bool returning = false, bool hd = false,
               bool documents = false, uint32_t onceLimit = 0) {
    std::lock_guard guard(lock);
    if (id && request.id == id && !answer && !request.confirmed) {
      if (onceLimit && (watch || !zeph::validOneUse(onceLimit)))
        return;
      request.confirmed = true;
      request.offerTrust &= persistent;
      request.watch = watch;
      request.returning = returning && request.offerTrust;
      if (onceLimit) {
        request.oneUse = true;
        request.maximum = zeph::sanitize(request.maximum & onceLimit);
        request.offerTrust = false;
      }
      request.maximum = zeph::sessionScope(request.maximum, watch);
      // Display only. Requesting HD never grants Layout or changes defaults.
      request.hd = hd && !watch && zeph::granted(request.maximum, zeph::Layout);
      // A remote hint can explain the task, never grant a bit or suggest a
      // filename. Windows must independently select each requested capability.
      request.documentRequest =
          documents && !watch && !hd &&
          zeph::granted(request.maximum, zeph::Fusion | zeph::Launch |
                                            zeph::Input | zeph::FileReceive);
      request.showAfter = now;
    }
  }
  bool nearby(uint64_t id, uint64_t now, std::wstring pin, bool persist,
              bool watch) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || answer || request.confirmed ||
        now >= request.deadline || !request.folder.empty() ||
        pin.size() != 6 || pin.find_first_not_of(L"0123456789") != pin.npos)
      return false;
    request.pin = std::move(pin);
    request.codes.clear();
    request.offerTrust &= persist;
    request.savePersonal = request.offerTrust;
    request.watch = watch;
    request.confirmed = true;
    request.maximum = zeph::sessionScope(request.maximum, watch);
    request.showAfter = now;
    return true;
  }
  // An optional Windows safety lock applies even to an authenticated
  // quick entry. The user can accept or reject that exact grant only.
  bool requireLocal(uint64_t id, uint64_t now, uint32_t scope, bool watch,
                    bool remember = false) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || answer || request.confirmed ||
        now >= request.deadline || (scope && (remember ||
        !(scope & zeph::viewingRights) || !zeph::granted(request.maximum, scope) ||
        zeph::sessionScope(scope, watch) != scope)))
      return false;
    request.fixedScope = scope;
    request.localOnly = request.confirmed = true;
    request.codes.clear();
    request.watch = watch;
    request.offerTrust &= remember;
    request.savePersonal = request.offerTrust;
    request.maximum = zeph::sessionScope(request.maximum, watch);
    request.showAfter = now;
    return true;
  }
  bool setRemember(uint64_t id, uint64_t now, bool on) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || (request.pin.empty() && !request.localOnly) || answer ||
        !request.offerTrust || now >= request.deadline)
      return false;
    request.savePersonal = on;
    return true;
  }
  // The local button and the authenticated code path atomically consume
  // the very same ticket. Neither can override a refusal or change scope.
  bool allowNearby(uint64_t id, uint64_t now, bool fromCode = false) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || (request.pin.empty() && (!request.localOnly || fromCode)) ||
        answer || !request.confirmed || now >= request.deadline)
      return false;
    using namespace zeph;
    Decision result;
    const bool keep = request.offerTrust && request.savePersonal;
    result.scope = request.fixedScope ? request.fixedScope :
                   sessionScope(keep ? personalRights : standard, request.watch);
    if (!granted(request.maximum, result.scope))
      return false;
    result.remember = result.personal = keep;
    result.days = LocalGrant::indefinite;
    result.writeback = result.documents = keep && !request.watch;
    answer = std::move(result);
    return true;
  }
  bool submit(uint64_t id, uint64_t now, Decision choice) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || answer || now >= request.deadline)
      return false;
    using namespace zeph;
    const auto bits = choice.scope;
    if (!bits) {
      answer = Decision{}; // refusal also works before the peer confirms
      return true;
    }
    if (choice.personal || request.localOnly || !request.pin.empty() || !request.confirmed || now < request.showAfter ||
        !(bits & viewingRights) || sanitize(bits & request.maximum) != bits ||
        ((bits & AgentConnect) &&
         (!granted(bits, agentMinimum) || !(choice.remember || request.returning) ||
          !request.offerTrust || !request.folder.empty())) ||
        (choice.remember &&
         (!request.offerTrust || !LocalGrant::period(choice.days))) ||
        (choice.persist && (!choice.remember ||
                           (choice.persist & ~(bits & optionalSavedRights)))) ||
        // A chosen personal directory is strictly limited to this session.
        (!request.folder.empty() && (choice.persist & (fileRights | ClipFile))) ||
        (choice.persist & ClipFile && !granted(choice.persist, fileRights)) ||
        ((choice.writeback || choice.recycle) && !granted(bits, fileRights)) ||
        (choice.documents &&
         !granted(bits, Fusion | Launch | Input | FileReceive)) ||
        (bool(bits & Forward) != !choice.ports.empty()))
      return false;
    answer = std::move(choice);
    return true;
  }
  std::optional<Decision> decision(uint64_t id) const {
    std::lock_guard guard(lock);
    return id && id == request.id ? answer : std::nullopt;
  }
  void close(uint64_t id) {
    std::lock_guard guard(lock);
    if (id && id == request.id) {
      request = {};
      answer.reset();
    }
  }
};
