#pragma once
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QVariantMap>
#include <memory>

// Local presentation only. Group membership cannot resolve a device, affect
// trust, or supply any connection arguments. The host's UI tickets are transient.
class DeviceGroups final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QStringList names READ names NOTIFY changed)
  Q_PROPERTY(QVariantMap membership READ membership NOTIFY changed)
  Q_PROPERTY(QString sortOrder READ sortOrder NOTIFY orderChanged)
  Q_PROPERTY(QVariantMap localCards READ localCards NOTIFY cardsChanged)
public:
  void bind(QSettings &profile, bool migrate = false);
  void bindHost(bool isolated);
  QStringList names() const { return list; }
  QVariantMap membership() const { return rows; }
  Q_INVOKABLE QString accountKey(const QString &binding) const;
  QString sortOrder() const { return order; }
  QVariantMap localCards() const { return cards; }
  Q_INVOKABLE bool setSortOrder(QString value);
  Q_INVOKABLE bool editPeer(QString key, QString label, bool pinned);
  QString nameFor(const QString &key) const { return rows.value(key).toString(); }
  Q_INVOKABLE bool save(QString name, QString previous = {});
  Q_INVOKABLE bool move(QString name, int step);
  Q_INVOKABLE bool remove(QString name);
  Q_INVOKABLE bool assign(QStringList keys, QString name);
  void unassign(const QString &key);
  void reset();
Q_SIGNALS:
  void changed();
  void orderChanged();
  void cardsChanged();
private:
  std::unique_ptr<QSettings> owned;
  QSettings *profile{};
  QStringList list;
  QVariantMap rows;
  QString order{"recent"};
  QVariantMap cards;
  bool writeCards(const QVariantMap &values);
  bool store(const QStringList &names, const QVariantMap &members);
};
