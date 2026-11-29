#pragma once

#include "app/workspace.hpp"

namespace bacuri::vms::client
{
class HelpPortal : public QObject
{
    Q_OBJECT
    QML_ELEMENT
  public:
    using QObject::QObject;
    Q_INVOKABLE void open(Workspace* workspace, const QString& address, const QString& language,
                          const QString& theme, const QString& article, const QString& cause);
    Q_INVOKABLE void cancel();
  signals:
    void failed(QString message);

  private:
    QNetworkAccessManager network_;
    QPointer<QNetworkReply> pending_;
};
} // namespace bacuri::vms::client
