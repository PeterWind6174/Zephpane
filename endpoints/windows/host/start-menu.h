#pragma once

#include "catalog.h"
#include <QByteArray>
#include <QHash>
#include <QString>
#include <deque>
#include <functional>
#include <future>
#include <stop_token>

// A ranking is metadata on an existing launch identity, never an alternate
// launch target. Link paths, URLs and layout documents stay on this PC.
class StartPins {
  QHash<QString, int> ids, executables;

public:
  using Resolve = std::function<QString(const QString &)>;
  static StartPins parse(const QByteArray &, const Resolve &);
  static StartPins read(std::stop_token);
  int rank(const App &) const;
  int count() const { return int(ids.size() + executables.size()); }
};

class StartMenu {
  std::stop_source stop;
  std::future<StartPins> pending;
  StartPins pins;
  std::deque<std::wstring> recent;
  bool requested{};

public:
  ~StartMenu();
  // Called only for a foreground owner session with launch permission.
  void poll();
  void cancel();
  void foreground(const std::wstring &app);
  int pinned(const App &app) const { return pins.rank(app); }
  int recency(const std::wstring &id) const;
};
