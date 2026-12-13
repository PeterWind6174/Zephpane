#pragma once
#include <filesystem>
#include <memory>
#include <windows.h>
struct Language;
struct ZpFiles;

// Set from the Windows workspace before connecting. The pin keeps all
// ancestors at the chosen identity until the scoped Exchange takes over.
class SessionFolder final {
  std::filesystem::path local;
  std::shared_ptr<ZpFiles> pin;

public:
  explicit operator bool() const { return bool(pin); }
  const std::filesystem::path &path() const { return local; }
  bool select(const std::filesystem::path &folder,
              const std::filesystem::path &state);
  enum class Result { Selected, Canceled, Invalid };
  Result choose(HWND parent, const Language &lang,
                const std::filesystem::path &state);
};
