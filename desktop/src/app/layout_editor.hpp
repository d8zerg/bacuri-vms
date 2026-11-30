#pragma once

#include <QQmlEngine>
#include "app/workspace.hpp"

namespace bacuri::vms::client
{
class LayoutEditor : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    bool busy() const
    {
        return bool(reply_);
    }
    QString error() const
    {
        return error_;
    }
    Q_INVOKABLE void save(Workspace* workspace, const QString& site, const QVariantMap& original,
                          const QString& name, bool shared, const QStringList& points);
    Q_INVOKABLE void remove(Workspace* workspace, const QString& site, const QVariantMap& original);
    Q_INVOKABLE void clear();
  signals:
    void changed();
    void saved(QString key);
    void removed();

  private:
    void request(Workspace* workspace, const QString& site, const QString& id, const QByteArray& method,
                 const QJsonObject& body = {}, const QByteArray& condition = {});
    QPointer<QNetworkReply> reply_;
    QString error_;
};
} // namespace bacuri::vms::client
