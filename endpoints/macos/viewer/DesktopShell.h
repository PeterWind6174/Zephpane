#pragma once
#include <QObject>
#include <QPointer>
#include <QWindow>
#include <QVariantList>
#include <memory>

class Viewer;
class DesktopShell final : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool available READ available NOTIFY changed)
  Q_PROPERTY(bool reduceMotion READ reduceMotion NOTIFY changed)
  Q_PROPERTY(bool reduceTransparency READ reduceTransparency NOTIFY changed)
  Q_PROPERTY(bool contrast READ contrast NOTIFY changed)
  Q_PROPERTY(bool hotkeyReady READ hotkeyReady NOTIFY changed)
  Q_PROPERTY(bool anotherViewer READ anotherViewer NOTIFY changed)
  Q_PROPERTY(QString build READ build CONSTANT)
public:
  explicit DesktopShell(Viewer &model);
  ~DesktopShell();
  void attach(QWindow *window);
  bool available() const;
  bool reduceMotion() const;
  bool reduceTransparency() const;
  bool contrast() const;
  bool hotkeyReady() const;
  bool anotherViewer() const;
  QString build() const;
  void show(int section);
  void invoke(int command);
  Viewer &viewer() { return model; }
  Q_INVOKABLE void reveal();
  Q_INVOKABLE QRect transferArea() const;
  Q_INVOKABLE void showQuickPanel(QPointF anchor);
  Q_INVOKABLE QVariantList localApplications() const;
  Q_INVOKABLE void copyText(const QString &value);
  Q_INVOKABLE bool copyAgentConfig(const QString &key);
  Q_INVOKABLE void exitApp();
signals:
  void changed();
  void navigate(int section);
  void openDevicePicker();
  void openFileTab(int tab);

private:
  struct Native;
  std::unique_ptr<Native> native;
  Viewer &model;
  QPointer<QWindow> main;
  void configure();
  void checkOtherViewer();
};
