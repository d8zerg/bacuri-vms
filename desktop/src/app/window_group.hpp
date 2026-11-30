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
    QQuickWindow* openExport(const QUrl& bundle = {}, const QUrl& trustedKey = {});
    ~WindowGroup() override;
    void finish();
    QQmlApplicationEngine& engine()
    {
        return engine_;
    }

  private slots:
    void openWindow();
    void connectServer(QString address, bool newWindow);
    void openWallWindow(QString key, QString screen);
    void openOfflineExport(QUrl bundle);

  private:
    Workspace* workspaceFor(const QUrl& site);
    QQuickWindow* createWindow(Workspace* source, const QVariantList& intents = {});
    void retire(Workspace* source);
    void restorePost(Workspace* source);
    void savePost(Workspace* source);
    void restoreLegacyWalls(Workspace* source);
    void presentWall(QQuickWindow* window, const QString& key, const QString& screen, bool fullScreen = false);
    SignInOptions options_;
    QSet<Workspace*> workspaces_;
    QHash<QQuickWindow*, Workspace*> windows_;
    QSet<Workspace*> signingOut_;
    QSet<Workspace*> restoredPosts_;
    QSet<Workspace*> restoringPosts_;
    QList<QQuickWindow*> creationOrder_;
    QHash<QQuickWindow*, QString> lastView_;
    QHash<Workspace*, QVariantList> lastPlacements_;
    QTimer checkpoint_;
    bool finishing_{};
    QQmlApplicationEngine engine_;
    QQmlComponent shell_;
    bool show_catalog_;
};
} // namespace bacuri::vms::client
