#pragma once
#include "site/site_access.hpp"
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <gst/gst.h>

namespace bacuri::vms::client
{
class AudioChannel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed FINAL)
  public:
    explicit AudioChannel(QObject* parent = nullptr);
    ~AudioChannel() override;
    bool active() const
    {
        return !mode_.isEmpty();
    }
    Q_INVOKABLE void start(QObject* site, const QString& point, const QString& mode, qint64 positionMs = 0);
    Q_INVOKABLE void stop();
  signals:
    void changed();
    void failed(QString message);
    void level(qint64 fromMs, qint64 untilMs, double amplitude);

  private:
    void exchange();
    void deviceFailure();
    QPointer<SiteAccess> site_;
    QPointer<QNetworkReply> reply_;
    QMetaObject::Connection rights_, points_;
    QString point_, mode_, device_, session_;
    qint64 cursor_{};
    int sequence_{};
    GstElement* pipeline_{};
    GstElement* endpoint_{};
    QTimer timer_, limit_;
    QElapsedTimer captureWait_;
    quint64 generation_{};
};
} // namespace bacuri::vms::client
