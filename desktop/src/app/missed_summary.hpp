#pragma once
#include "app/workspace.hpp"
#include <QQueue>

namespace bacuri::vms::client
{
class MissedSummary : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Workspace* workspace MEMBER workspace_ REQUIRED FINAL)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString error MEMBER error_ NOTIFY changed FINAL)
    Q_PROPERTY(bool available READ available NOTIFY changed FINAL)
    Q_PROPERTY(QString since MEMBER since_ NOTIFY changed FINAL)
    Q_PROPERTY(QString until MEMBER until_ NOTIFY changed FINAL)
  public:
    using QObject::QObject;
    Q_INVOKABLE bool layout(const QString& key, const QVariantList& points);
    Q_INVOKABLE void search(bool automatic);
    Q_INVOKABLE void acknowledge();
    Q_INVOKABLE void accessChanged();
    Q_INVOKABLE void clear();
    QVariantList rows() const
    {
        return rows_;
    }
    bool available() const
    {
        return !points_.isEmpty();
    }
    bool busy() const
    {
        return !jobs_.isEmpty() || reply_;
    }
  signals:
    void changed();
    void present();

  private:
    struct Job {
        QString point, start, end;
        QJsonObject cursor;
    };
    void next();
    void fail(const QString& cause);
    void stop();
    Workspace* workspace_{};
    QQueue<Job> jobs_;
    QPointer<QNetworkReply> reply_;
    QHash<QString, QString> revisions_;
    QStringList points_;
    QString layout_, since_, until_, error_;
    QVariantList rows_, collected_;
    qint64 endMs_{};
    bool automatic_{};
};
} // namespace bacuri::vms::client
