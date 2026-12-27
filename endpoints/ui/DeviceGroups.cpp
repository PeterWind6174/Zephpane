#include "DeviceGroups.h"
#include <QRegularExpression>
#include <algorithm>

namespace {
constexpr auto section = "deviceGroupsV1";
bool valid(const QString &key) {
  static const QRegularExpression re("\\A(?:lan-[a-f0-9]{32}|(?:account|peer)-[a-f0-9]{64})\\z");
  return re.match(key).hasMatch();
}
QString clean(QString value) {
  static const QRegularExpression control("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
  value = value.simplified().normalized(QString::NormalizationForm_C);
  if (value.size() > 42 || control.match(value).hasMatch()) return {};
  return value;
}
}
QString DeviceGroups::accountKey(const QString &binding) const {
  // Service bindings use upper-case hex. Normalize only the local display
  // key, never the signed binding or its saved authorization record.
  static const QRegularExpression hex("\\A[0-9A-Fa-f]{64}\\z");
  return hex.match(binding).hasMatch() ? "account-" + binding.toLower() : QString{};
}
void DeviceGroups::bind(QSettings &p, bool migrate) {
  profile = &p;
  const auto mode = p.value("deviceOrder").toString();
  order = mode == "name" || mode == "online" || mode == "group" ? mode : "recent";
  cards.clear();
  const auto aliases = p.value("deviceLabels").toMap();
  for (auto it = aliases.cbegin(); it != aliases.cend(); ++it) {
    if (!it.key().startsWith("peer-") || !valid(it.key())) continue;
    const auto item = it.value().toMap();
    const auto name = clean(item.value("label").toString());
    const bool pinned = item.value("pinned").toBool();
    if (pinned || !name.isEmpty())
      cards[it.key()] = QVariantMap{{"label", name}, {"pinned", pinned}};
  }
  const auto data = p.value(section).toMap();
  list.clear();
  rows.clear();
  for (const auto &name : data.value("order").toStringList())
    if (!name.isEmpty() && clean(name) == name && !list.contains(name, Qt::CaseInsensitive))
      list << name;
  const auto saved = data.value("members").toMap();
  for (auto i = saved.cbegin(); i != saved.cend(); ++i)
    if (valid(i.key()) && list.contains(i.value().toString())) rows.insert(i.key(), i.value());
  if (migrate && !p.contains(section)) {
    for (const auto &path : p.allKeys()) {
      if (!path.startsWith("devices/")) continue;
      const QString id = "lan-" + path.sliced(8);
      const QString group = clean(p.value(path).toMap().value("group").toString());
      if (!valid(id) || group.isEmpty()) continue;
      auto it = std::find_if(list.cbegin(), list.cend(), [&](const auto &s) {
        return !s.compare(group, Qt::CaseInsensitive);
      });
      if (it == list.cend()) {
        list << group;
        rows[id] = group;
      } else rows[id] = *it;
    }
  }
}
void DeviceGroups::bindHost(bool isolated) {
  if (isolated) return;
  owned = std::make_unique<QSettings>("Zephpane", "DeviceList");
  bind(*owned);
}
bool DeviceGroups::setSortOrder(QString value) {
  if (order == value) return true;
  if (value != "recent" && value != "name" && value != "online" && value != "group")
    return false;
  if (profile) {
    profile->setValue("deviceOrder", value);
    profile->sync();
    if (profile->status() != QSettings::NoError) return false;
  }
  order = value;
  Q_EMIT orderChanged();
  return true;
}
bool DeviceGroups::writeCards(const QVariantMap &values) {
  if (profile) {
    profile->setValue("deviceLabels", values);
    profile->sync();
    if (profile->status() != QSettings::NoError) return false;
  }
  cards = values;
  Q_EMIT cardsChanged();
  return true;
}
bool DeviceGroups::editPeer(QString key, QString label, bool pinned) {
  // The Windows roster has no persistent UI ticket. Only the hashed trust
  // identity can own a local alias or favorite, never the short display ID.
  const auto name = clean(label);
  if (!key.startsWith("peer-") || !valid(key) ||
      (!label.isEmpty() && name.isEmpty())) return false;
  auto updated = cards;
  if (!pinned && name.isEmpty()) updated.remove(key);
  else updated[key] = QVariantMap{{"label", name}, {"pinned", pinned}};
  return writeCards(updated);
}
bool DeviceGroups::store(const QStringList &names, const QVariantMap &members) {
  if (profile) {
    profile->setValue(section, QVariantMap{{"order", names}, {"members", members}});
    profile->sync();
    if (profile->status() != QSettings::NoError) return false;
  }
  list = names;
  rows = members;
  Q_EMIT changed();
  return true;
}
bool DeviceGroups::save(QString name, QString previous) {
  name = clean(name);
  if (name.isEmpty() || (previous.isEmpty() && list.size() >= 64)) return false;
  auto next = list;
  auto members = rows;
  const auto index = previous.isEmpty() ? next.size() : next.indexOf(previous);
  if (index < 0) return false;
  if (!previous.isEmpty()) next.removeAt(index);
  if (next.contains(name, Qt::CaseInsensitive)) return false;
  next.insert(index, name);
  if (!previous.isEmpty())
    for (auto &value : members)
      if (value.toString() == previous) value = name;
  return store(next, members);
}
bool DeviceGroups::move(QString name, int step) {
  const auto i = list.indexOf(name);
  if (i < 0 || (step != 1 && step != -1) || i+step < 0 || i+step >= list.size()) return false;
  auto next = list;
  next.swapItemsAt(i, i+step);
  return store(next, rows);
}
bool DeviceGroups::remove(QString name) {
  if (!list.contains(name)) return false;
  auto next = list;
  next.removeAll(name);
  auto members = rows;
  for (auto i = members.begin(); i != members.end(); )
    if (i.value().toString() == name) i = members.erase(i);
    else ++i;
  return store(next, members);
}
bool DeviceGroups::assign(QStringList keys, QString name) {
  if ((!name.isEmpty() && !list.contains(name)) || keys.isEmpty() || keys.size()>2)
    return false;
  auto members = rows;
  for (const auto &key : keys) {
    if (!valid(key)) return false;
    if (name.isEmpty()) members.remove(key);
    else members[key] = name;
  }
  return store(list, members);
}
void DeviceGroups::unassign(const QString &key) {
  if (rows.contains(key)) assign({key}, {});
  if (cards.contains(key)) editPeer(key, {}, false);
}
void DeviceGroups::reset() {
  if (!cards.isEmpty()) writeCards({});
  store({}, {});
}
