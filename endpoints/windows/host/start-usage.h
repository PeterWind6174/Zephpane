#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <map>
#include <string>
#include <vector>

// Only approved foreground apps in this Fusion session enter the history.
// An unchanged foreground window is polled many times and counts only once.
class StartUsage {
  static constexpr std::size_t maxItems = 12, maxVisits = 64;
  std::deque<std::wstring> visits;
  std::vector<std::wstring> recent, frequent;

  static int rank(const std::vector<std::wstring> &list, const std::wstring &id) {
    const auto it = std::find(list.begin(), list.end(), id);
    return it == list.end() ? 0 : int(it - list.begin()) + 1;
  }

public:
  void foreground(const std::wstring &app) {
    if (app.empty() || (!recent.empty() && recent.front() == app))
      return;
    std::erase(recent, app);
    recent.insert(recent.begin(), app);
    if (recent.size() > maxItems)
      recent.pop_back();

    visits.push_front(app);
    if (visits.size() > maxVisits)
      visits.pop_back();
    // Rebuild only on a switch. Break frequency ties by last use and
    // never propose an app seen only once as a frequent app.
    std::map<std::wstring, int> counts;
    frequent.clear();
    for (const auto &id : visits)
      if (++counts[id] == 1)
        frequent.push_back(id);
    std::erase_if(frequent, [&](const auto &id) { return counts.at(id) < 2; });
    std::stable_sort(frequent.begin(), frequent.end(),
                     [&](const auto &a, const auto &b) {
      return counts.at(a) > counts.at(b);
    });
    if (frequent.size() > maxItems)
      frequent.resize(maxItems);
  }
  int recency(const std::wstring &id) const { return rank(recent, id); }
  int frequency(const std::wstring &id) const { return rank(frequent, id); }
};
