#pragma once
#include "health.h"
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <functional>

class ConnectionCheck final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantMap report READ report NOTIFY changed)
  Q_PROPERTY(bool running READ running NOTIFY changed)

public:
  ConnectionCheck();
  QVariantMap report() const { return view; }
  bool running() const { return timer.isActive(); }
  quint32 begin(const QVariantMap &profile, QVariantMap snapshot,
                bool remote = false, std::function<bool()> discovered = {});
  void answer(quint64 ticket, quint64 bits);
  void retire() { awaiting = 0; }
  Q_INVOKABLE QString previewReport();
  Q_INVOKABLE QUrl saveReport();
  Q_INVOKABLE void clearPreview() { reviewed.clear(); }

Q_SIGNALS:
  void changed();
  void started();

private:
  QVariantMap view;
  QByteArray reviewed;
  QElapsedTimer elapsed;
  QTimer timer;
  quint32 awaiting{};
  std::function<bool()> nearby;
  zeph::health::Inspection machine;
  std::shared_ptr<std::atomic<int>> internet, interfaceStatus;
  void poll();
  void machineReport(unsigned bits);
};
