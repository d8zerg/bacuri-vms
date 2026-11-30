#pragma once
#include "app/workspace.hpp"

namespace bacuri::vms::client
{
class ShiftHandover : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Workspace* workspace MEMBER workspace_ REQUIRED FINAL)
    Q_PROPERTY(QVariantMap record READ record NOTIFY changed FINAL)
    Q_PROPERTY(QString site MEMBER site_ NOTIFY changed FINAL)
    Q_PROPERTY(QString error MEMBER error_ NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    static QString shiftStart(Workspace* workspace, const QString& site);
    Q_INVOKABLE void check();
    Q_INVOKABLE void refreshAccess();
    Q_INVOKABLE void open(const QString& site, const QString& station = {}, const QString& id = {});
    Q_INVOKABLE void draft();
    Q_INVOKABLE void submit(const QString& note);
    Q_INVOKABLE void accept();
    Q_INVOKABLE void clear();
    QVariantMap record() const;
    bool busy() const
    {
        return reply_;
    }
  signals:
    void changed();
    void incoming();

  private:
    void request(const QByteArray& method, const QString& suffix, const QJsonObject& body,
                 std::function<void()> complete = {});
    void nextSite();
    Workspace* workspace_{};
    QPointer<QNetworkReply> reply_;
    QString site_, station_, error_, requestId_, revision_;
    QString accessRevision() const;
    QStringList remaining_;
    QVariantMap record_;
};
} // namespace bacuri::vms::client
