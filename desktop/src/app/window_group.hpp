#pragma once

#include "app/workspace.hpp"

#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickWindow>

namespace bacuri::vms::client
{
class WindowGroup final : public QObject
{
    Q_OBJECT
  public:
    WindowGroup(SignInOptions options, bool catalog);
    QQuickWindow* open(const QVariantList& intents = {});
    ~WindowGroup() override;
    void finish();
    QQmlApplicationEngine& engine()
    {
        return engine_;
    }

  private slots:
    void openWindow();
    void connectServer(QString address, bool newWindow);

  private:
    Workspace* workspaceFor(const QUrl& site);
    QQuickWindow* createWindow(Workspace* source, const QVariantList& intents = {});
    void retire(Workspace* source);
    SignInOptions options_;
    QSet<Workspace*> workspaces_;
    QHash<QQuickWindow*, Workspace*> windows_;
    QSet<Workspace*> signingOut_;
    bool finishing_{};
    QQmlApplicationEngine engine_;
    QQmlComponent shell_;
    bool show_catalog_;
};
} // namespace bacuri::vms::client
