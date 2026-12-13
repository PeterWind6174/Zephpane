#pragma once
#include "clipboard.h"
#include <filesystem>
#include <windows.h>

std::unique_ptr<zeph::ClipboardDevice>
windowsClipboard(HWND owner, const std::filesystem::path &folder);
zeph::Bytes dibClipboardImage(const zeph::Clip &item);
zeph::Bytes legacyClipboardImage(const zeph::Clip &item);
std::optional<zeph::Clip> readClipboardImage(std::span<const uint8_t> packed);
