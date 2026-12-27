#pragma once
#include <algorithm>
#include <iterator>
#include <string_view>

namespace zeph::document {
// Lowercase UTF-8 extension, without the dot. App IDs and file names are
// validated separately. Custom extensions never become executable commands.
inline bool dataExtension(std::string_view ext) {
  if (ext.empty() || ext.size() > 128 || ext.front() == '-' ||
      ext.front() == '+' || ext.front() == '_') return false;
  unsigned count = 0;
  for (unsigned char c : ext) {
    if ((c & 0xc0) != 0x80 && ++count > 32) return false;
    if (!(c >= 128 || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
          c == '-' || c == '_' || c == '+')) return false;
  }
  constexpr std::string_view excluded[] = {
      "exe", "dll", "com", "msi", "msix", "msixbundle", "msp", "mst", "appx",
      "appxbundle", "appinstaller", "application", "app", "zplnk", "lnk", "url",
      "webloc", "website", "scf", "pif", "scr", "cpl", "sys", "ocx", "inf",
      "reg", "hta", "msc", "chm", "hlp", "settingcontent-ms", "search-ms",
      "library-ms", "diagcab", "wsh", "wsf", "wsc", "vbs", "vbe", "jse",
      "bat", "cmd", "ps1", "psm1", "psd1", "ps1xml", "jar", "jnlp", "gadget",
      "docm", "xlsm", "xlam", "xll", "dotm", "pptm", "ppam", "sln", "slnx"};
  return std::ranges::find(excluded, ext) == std::end(excluded);
}
inline bool retentionDays(int days) {
  return days == 0 || days == 1 || days == 7 || days == 14 || days == 30;
}
} // namespace zeph::document
