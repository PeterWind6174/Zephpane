#include "trust-store.h"
#include "workspace.h"
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <windows.h>

namespace fs = std::filesystem;
std::unique_ptr<zeph::DeviceKey> loadHostKey(const fs::path &state,
                                             const std::wstring &profile,
                                             bool allowAdd) {
  auto device = std::make_unique<zeph::DeviceKey>();
  if (!profile.empty() &&
      (profile.size() != 64 ||
       profile.find_first_not_of(L"0123456789ABCDEF") != std::wstring::npos))
    throw std::runtime_error("invalid device profile");
  auto file = state / (profile.empty() ? std::wstring(L"lan-device.dat")
                                       : L"service-" + profile + L".dat");
  auto secret = readPrivate(file);
  if (secret.empty()) {
    const std::string_view rawSeed(
        reinterpret_cast<const char *>(device->seed.data()),
        device->seed.size());
    if (!allowAdd || fs::exists(file) || !writePrivate(file, rawSeed))
      throw std::runtime_error("cannot save LAN device identity");
    mirrorMachineState(file.filename().wstring(), rawSeed);
  } else {
    bool valid = secret.size() == device->seed.size();
    if (valid)
      std::memcpy(device->seed.data(), secret.data(), device->seed.size());
    SecureZeroMemory(secret.data(), secret.size());
    if (!valid)
      throw std::runtime_error("device identity unavailable");
  }
  return device;
}
static fs::path trustPath(const fs::path &state, TrustDomain domain) {
  return state / (domain == TrustDomain::Account ? L"service-grants.dat"
                                                  : L"lan-trust.dat");
}
zeph::LocalTrust loadTrust(const fs::path &state, TrustDomain domain) {
  zeph::LocalTrust trust;
  auto data = readPrivate(trustPath(state, domain));
  if (data.empty())
    return trust;
  std::istringstream entries(data);
  std::string line;
  if (!std::getline(entries, line) ||
      (domain == TrustDomain::Account
           ? line != "ZP-SERVICE-1" && line != "ZP-SERVICE-2"
           : line != "ZP-LAN-2" && line != "ZP-LAN-3" && line != "ZP-LAN-4"))
    throw std::runtime_error("unsupported local trust file");
  const bool legacy = line == "ZP-LAN-2";
  const bool extended = line == "ZP-LAN-4" || line == "ZP-SERVICE-2";
  while (std::getline(entries, line)) {
    if (extended && domain == TrustDomain::Account && line.starts_with("!")) {
      const auto key = line.substr(1);
      if (!zeph::deviceId(key) || trust.entries.contains(key) ||
          !trust.blocked.insert(key).second || trust.blocked.size() > 4096)
        throw std::runtime_error("invalid account refusal");
      continue;
    }
    std::istringstream row(line);
    zeph::LocalGrant grant;
    std::string key;
    if (!(row >> key >> grant.rights >> grant.since) ||
        (legacy ? !!(grant.rights & ~zeph::standard) : !(row >> grant.days)) ||
        (extended && !(row >> grant.options)) || !row.eof() || trust.blocked.contains(key) ||
        !zeph::deviceId(key) || !grant.valid(grant.since) ||
        !trust.entries.emplace(key, grant).second || trust.entries.size() > 32)
      throw std::runtime_error("invalid local trust record");
  }
  return trust;
}
bool saveTrust(const fs::path &state, const zeph::LocalTrust &trust,
               TrustDomain domain) {
  std::ostringstream data;
  if (trust.entries.size() > 32 || trust.blocked.size() > 4096 ||
      (!trust.blocked.empty() && domain != TrustDomain::Account))
    return false;
  const bool extended = !trust.blocked.empty() ||
      std::any_of(trust.entries.begin(), trust.entries.end(),
                  [](const auto &e) { return e.second.options != 0; });
  if (domain == TrustDomain::Account)
    data << (extended ? "ZP-SERVICE-2\n" : "ZP-SERVICE-1\n");
  else
    data << (extended ? "ZP-LAN-4\n" : "ZP-LAN-3\n");
  for (const auto &key : trust.blocked) {
    if (!zeph::deviceId(key) || trust.entries.contains(key))
      return false;
    data << '!' << key << '\n';
  }
  for (auto &[k, g] : trust.entries) {
    if (!zeph::deviceId(k) || !g.valid(g.since))
      return false;
    data << k << ' ' << g.rights << ' ' << g.since << ' ' << g.days;
    if (extended)
      data << ' ' << g.options;
    data << '\n';
  }
  const auto target = trustPath(state, domain);
  const auto text = data.str();
  if (!writePrivate(target, text))
    return false;
  mirrorMachineState(target.filename().wstring(), text);
  return true;
}
