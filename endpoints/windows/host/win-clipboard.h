#pragma once
#include "clipboard.h"
#include <filesystem>
#include <map>
#include <windows.h>

std::unique_ptr<zeph::ClipboardDevice>
windowsClipboard(HWND owner, const std::filesystem::path &folder,
                 const std::map<std::string, std::string> &locations = {});
size_t clipboardDibSize(const zeph::Clip &item, UINT format);
bool writeClipboardDib(const zeph::Clip &item, UINT format,
                       std::span<uint8_t> out);
zeph::Bytes dibClipboardImage(const zeph::Clip &item);
zeph::Bytes legacyClipboardImage(const zeph::Clip &item);
std::optional<zeph::Clip> readClipboardImage(std::span<const uint8_t> packed);
