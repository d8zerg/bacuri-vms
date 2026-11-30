#pragma once

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <memory>
#include <stop_token>

class QQuickItem;
class QQuickWindow;

namespace bacuri::vms::client
{
class VideoStream;

class OfflineExport : public QObject
{
    Q_OBJECT
    Q_MOC_INCLUDE("QQuickItem")
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
    Q_PROPERTY(QString point READ point NOTIFY changed FINAL)
    Q_PROPERTY(QString codec READ codec NOTIFY changed FINAL)
    Q_PROPERTY(double begin READ begin NOTIFY changed FINAL)
    Q_PROPERTY(double end READ end NOTIFY changed FINAL)
    Q_PROPERTY(double position READ position NOTIFY changed FINAL)
    Q_PROPERTY(bool gap READ gap NOTIFY changed FINAL)
    Q_PROPERTY(bool frame READ frame NOTIFY changed FINAL)
    Q_PROPERTY(bool playing READ playing NOTIFY changed FINAL)
    Q_PROPERTY(bool nextAvailable READ nextAvailable NOTIFY changed FINAL)
    Q_PROPERTY(QString caseNumber READ caseNumber NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList materials READ materials NOTIFY changed FINAL)
    Q_PROPERTY(int material READ material NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap presentation READ presentation NOTIFY changed FINAL)
    Q_PROPERTY(bool sound READ sound NOTIFY changed FINAL)
  public:
    explicit OfflineExport(QObject* parent = nullptr);
    ~OfflineExport() override;
    Q_INVOKABLE QString localPath(const QUrl& file) const
    {
        return file.toLocalFile();
    }
    Q_INVOKABLE void open(const QUrl& bundle, const QUrl& key);
    Q_INVOKABLE void attach(QQuickItem* surface);
    Q_INVOKABLE void seek(double utcMs);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void next();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void selectMaterial(int index);
    Q_INVOKABLE void setSound(bool enabled);
    QString status() const { return status_; }
    QString error() const { return error_; }
    QString point() const;
    QString codec() const;
    double begin() const;
    double end() const;
    double position() const { return double(positionUs_) / 1000; }
    bool gap() const;
    bool frame() const { return frame_; }
    bool playing() const { return playing_; }
    bool nextAvailable() const;
    QString caseNumber() const;
    QVariantList materials() const;
    int material() const
    {
        return material_;
    }
    QVariantMap presentation() const;
    bool sound() const
    {
        return sound_;
    }
  signals:
    void changed();
  private:
    struct Package;
    struct Verification;
    static Verification verify(const QString& bundle, const QString& key, std::stop_token stop);
    void bindWindow(QQuickWindow* window);
    void showAt(qint64 time);
    void update();
    void playbackFailed();
    std::shared_ptr<Package> package_;
    QPointer<QQuickItem> surface_;
    QMetaObject::Connection firstFrame_;
    std::unique_ptr<VideoStream> stream_;
    QFutureWatcher<Verification>* pending_{};
    std::stop_source verificationStop_;
    QTimer timer_;
    QElapsedTimer loading_;
    QString status_, error_;
    qsizetype period_{-1};
    int material_{};
    qint64 positionUs_{};
    bool surfaceReady_{}, frame_{}, playing_{}, forceSoftware_{}, sound_{};
};
}
