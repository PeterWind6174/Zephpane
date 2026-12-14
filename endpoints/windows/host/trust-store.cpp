#include "trust-store.h"
#include "workspace.h"
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <windows.h>

namespace fs = std::filesystem;
std::unique_ptr<zeph::DeviceKey> loadHostKey(const fs::path &state,
                                             const std::wstring &profile) {
  auto device = std::make_unique<zeph::DeviceKey>();
  if (!profile.empty() &&
      (profile.size() != 64 ||
       profile.find_first_not_of(L"0123456789ABCDEF") != std::wstring::npos))
    throw std::runtime_error("invalid device profile");
  auto file = state / (profile.empty() ? std::wstring(L"lan-device.dat")
                                       : L"service-" + profile + L".dat");
  auto secret = readPrivate(file);
  if (secret.empty()) {
    if (fs::exists(file) ||
        !writePrivate(file, std::string_view(reinterpret_cast<const char *>(
                                                 device->seed.data()),
                                             device->seed.size())))
      throw std::runtime_error("cannot save LAN device identity");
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
zeph::LocalTrust loadTrust(const fs::path &state) {
  zeph::LocalTrust trust;
  auto data = readPrivate(state / L"lan-trust.dat");
  if (data.empty())
    return trust;
  std::istringstream entries(data);
  std::string line;
  if (!std::getline(entries, line) || (line != "ZP-LAN-2" && line != "ZP-LAN-3"))
    throw std::runtime_error("unsupported local trust file");
  const bool legacy = line == "ZP-LAN-2";
  while (std::getline(entries, line)) {
    std::istringstream row(line);
    zeph::LocalGrant grant;
    std::string key;
    if (!(row >> key >> grant.rights >> grant.since) ||
        (legacy ? !!(grant.rights & ~zeph::standard) : !(row >> grant.days)) ||
        !row.eof() ||
        !zeph::deviceId(key) || !grant.valid(grant.since) ||
        !trust.entries.emplace(key, grant).second || trust.entries.size() > 32)
      throw std::runtime_error("invalid local trust record");
  }
  return trust;
}
bool saveTrust(const fs::path &state, const zeph::LocalTrust &trust) {
  std::ostringstream data;
  if (trust.entries.size() > 32)
    return false;
  data << "ZP-LAN-3\n";
  for (auto &[k, g] : trust.entries) {
    if (!zeph::deviceId(k) || !g.valid(g.since))
      return false;
    data << k << ' ' << g.rights << ' ' << g.since << ' ' << g.days << '\n';
  }
  return writePrivate(state / L"lan-trust.dat", data.str());
}
