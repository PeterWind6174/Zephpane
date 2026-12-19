#pragma once
#include "clipboard.h"
#include <filesystem>
#include <map>
#include <windows.h>

std::unique_ptr<zeph::ClipboardDevice>
windowsClipboard(HWND owner, const std::filesystem::path &folder,
                 const std::map<std::string, std::string> &locations = {});
zeph::Bytes dibClipboardImage(const zeph::Clip &item);
zeph::Bytes legacyClipboardImage(const zeph::Clip &item);
std::optional<zeph::Clip> readClipboardImage(std::span<const uint8_t> packed);
