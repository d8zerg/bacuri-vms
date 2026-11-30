#pragma once
#include "site/pending_reply.hpp"

#include "app/workspace.hpp"
#include "archive/archive_query.hpp"

#include <QJsonDocument>
#include <QQmlEngine>
#include <functional>

namespace bacuri::vms::client
{
class InvestigationCases : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList cases READ cases NOTIFY casesChanged FINAL)
    Q_PROPERTY(QVariantList recipients READ recipients NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList materials READ materials NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap materialStatus READ materialStatus NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap releaseOptions READ releaseOptions NOTIFY changed FINAL)
    Q_PROPERTY(QString notice READ notice NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(bool materialsDirty READ materialsDirty NOTIFY changed FINAL)
    Q_PROPERTY(bool canExport READ canExport NOTIFY changed FINAL)

  public:
    explicit InvestigationCases(QObject* parent = nullptr);
    Q_INVOKABLE void start(Workspace* workspace, const QString& site, const QString& id,
                           const QStringList& cameras, const QVariantMap& interval);
    Q_INVOKABLE void close();
    Q_INVOKABLE void select(const QString& id);
    Q_INVOKABLE void addSelection();
    Q_INVOKABLE void removeMaterial(int index);
    Q_INVOKABLE void bookmark(int index, const QString& at, const QString& name);
    Q_INVOKABLE void removeBookmark(int index, int bookmarkIndex);
    Q_INVOKABLE void inspect(int index);
    Q_INVOKABLE void save(const QString& number, const QString& assignee, const QString& notes,
                          const QString& expiry, const QString& reason);
    Q_INVOKABLE QString release(const QString& mode, const QString& reason, bool audio, const QUrl& destination);

    QVariantList cases() const
    {
        return cases_;
    }
    QVariantList recipients() const
    {
        return recipients_;
    }
    QVariantList materials() const
    {
        return materials_;
    }
    QVariantMap current() const
    {
        return current_;
    }
    QVariantMap materialStatus() const
    {
        return materialStatus_;
    }
    QVariantMap releaseOptions() const
    {
        return releaseOptions_;
    }
    QString notice() const
    {
        return notice_;
    }
    bool busy() const
    {
        return operation_.active();
    }
    bool materialsDirty() const
    {
        return dirty_;
    }
    bool canExport() const;

  signals:
    void changed();
    void casesChanged();
    void draftOpened();
    void accessLost();

  private:
    void call(const QString& id, const QByteArray& action, const QJsonObject& body,
              std::function<void(const QJsonDocument&)> apply, std::function<void()> complete = {});
    void loseAccess();
    void refreshRecipients();
    void loadList(const QString& selectId);
    void stopInspection();
    QJsonArray materialDrafts(bool includeBookmarks = true) const;
    QVariantMap accessRevisions() const;

    QPointer<Workspace> workspace_;
    PendingReply operation_, holds_;
    QMetaObject::Connection access_, points_, siteDestroyed_;
    QString site_, profile_, draftId_, notice_;
    QVariantList cases_, recipients_, materials_, selection_;
    QVariantMap current_, materialStatus_, releaseOptions_, revisions_;
    ArchiveQuery archive_;
    bool dirty_{};
};
} // namespace bacuri::vms::client
