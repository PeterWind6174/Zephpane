#pragma once

#include "application-scope.h"
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <functional>
#include <future>

// A modal, local edit transaction. The worker only enumerates identities.
// The UI thread rechecks new grants and commits the selected policy once.
class QuickScope final : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool active READ active NOTIFY statusChanged)
  Q_PROPERTY(bool loading READ loading NOTIFY statusChanged)
  Q_PROPERTY(bool saving READ saving NOTIFY statusChanged)
  Q_PROPERTY(bool dirty READ dirty NOTIFY statusChanged)
  Q_PROPERTY(QString error READ error NOTIFY statusChanged)
  Q_PROPERTY(QVariantList apps READ apps NOTIFY listChanged)
  Q_PROPERTY(int current READ current NOTIFY selectionChanged)
  Q_PROPERTY(QVariantMap item READ item NOTIFY selectionChanged)

public:
  using Scan = std::function<ScopeCatalog(const HostOptions &)>;
  explicit QuickScope(Workspace &home, Scan scan = {});
  bool begin();
  bool active() const { return editing; }
  bool loading() const { return editing && worker.valid(); }
  bool saving() const { return submitting; }
  bool dirty() const { return editing && draft != initial; }
  QString error() const { return issue; }
  QVariantList apps() const { return rows; }
  int current() const { return selected; }
  QVariantMap item() const;
  Q_INVOKABLE void search(const QString &query);
  Q_INVOKABLE bool choose(int row);
  Q_INVOKABLE bool change(const QString &ticket, const QString &option,
                          bool enabled);
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void save();

Q_SIGNALS:
  void statusChanged();
  void listChanged();
  void selectionChanged();
  void finished(bool saved);

private:
  Workspace &home;
  Scan scan;
  std::future<ScopeCatalog> worker;
  QTimer timer;
  HostOptions initial, draft;
  ScopeCatalog catalog;
  std::vector<size_t> visible;
  QVariantList rows;
  QString issue, ticket;
  std::wstring filter;
  int selected{-1};
  bool editing{}, submitting{}, discarded{};
  const ScopeApplication *choice() const;
  void list();
  void load(bool saveAfter);
  void complete();
  void close(bool saved);
  void commit();
};
