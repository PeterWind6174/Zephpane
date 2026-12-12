#pragma once
#include "trust.h"
#include <filesystem>
std::unique_ptr<zeph::DeviceKey> loadHostKey(const std::filesystem::path &state,
                                             const std::wstring &profile = {});
zeph::LocalTrust loadTrust(const std::filesystem::path &state);
bool saveTrust(const std::filesystem::path &state,
               const zeph::LocalTrust &trust);
