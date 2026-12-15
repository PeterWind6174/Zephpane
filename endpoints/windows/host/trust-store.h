#pragma once
#include "trust.h"
#include <filesystem>
std::unique_ptr<zeph::DeviceKey> loadHostKey(const std::filesystem::path &state,
                                             const std::wstring &profile = {},
                                             bool allowAdd = true);
// The two stores deliberately reject each other's contents. LAN records
// use the remote key. Account records use the verified pair binding.
enum class TrustDomain { Lan, Account };
zeph::LocalTrust loadTrust(const std::filesystem::path &state,
                           TrustDomain domain = TrustDomain::Lan);
bool saveTrust(const std::filesystem::path &state,
               const zeph::LocalTrust &trust,
               TrustDomain domain = TrustDomain::Lan);
