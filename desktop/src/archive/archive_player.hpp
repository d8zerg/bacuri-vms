#pragma once
#include "archive/archive_query.hpp"

#include "media/video_stream.hpp"
#include "site/site_access.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QQuickItem>
#include <QTimer>

namespace bacuri::vms::client
{
class ArchivePlayer : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QQuickItem* surface MEMBER surface_ REQUIRED FINAL)
    Q_PROPERTY(QQuickItem* standbySurface MEMBER standbySurface_ FINAL)
    Q_PROPERTY(QQuickItem* presentedSurface READ presentedSurface NOTIFY changed FINAL)
    Q_PROPERTY(bool hasPicture READ hasPicture NOTIFY changed FINAL)
    Q_PROPERTY(QSize frameSize READ frameSize NOTIFY changed FINAL)
    Q_PROPERTY(qint64 frameDurationUs READ frameDurationUs NOTIFY positionChanged FINAL)
    Q_PROPERTY(State playbackState READ playbackState NOTIFY changed FINAL)
    Q_PROPERTY(QDateTime position READ position NOTIFY positionChanged FINAL)
    Q_PROPERTY(QVariantMap selection READ selection NOTIFY changed FINAL)
    Q_PROPERTY(qint64 rangeStart READ rangeStart NOTIFY changed FINAL)
    Q_PROPERTY(qint64 rangeEnd READ rangeEnd NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList spans READ spans NOTIFY changed FINAL)
    Q_PROPERTY(QString failure READ failure NOTIFY changed FINAL)
    Q_PROPERTY(QString point READ point NOTIFY changed FINAL)

  public:
    enum State { Closed, Loading, Playing, Paused, Finished, Unavailable };
    Q_ENUM(State)
    explicit ArchivePlayer(QQuickItem* parent = nullptr);
    ~ArchivePlayer() override;
    State playbackState() const
    {
        return state_;
    }
    QDateTime position() const
    {
        return position_;
    }
    QString failure() const
    {
        return failure_;
    }
    QString point() const
    {
        return point_;
    }
    Q_INVOKABLE void open(QObject* site, const QString& point, const QVariantMap& interval);
    Q_INVOKABLE void openAt(QObject* site, const QString& point, const QVariantMap& interval, const QString& at);
    Q_INVOKABLE void openEventTime(QObject* site, const QString& point, const QString& utc);
    Q_INVOKABLE void openAtTime(QObject* site, const QString& point, const QDateTime& at);
    Q_INVOKABLE void openSynchronized(QObject* site, const QString& point, const QVariantMap& interval,
                                      qint64 utcMs, double rate, bool playing, bool preview);
    Q_INVOKABLE void synchronize(qint64 utcMs, double rate, bool playing, bool exact, bool preview);
    QQuickItem* presentedSurface() const
    {
        return presented_ ? presented_ : surface_;
    }
    bool hasPicture() const
    {
        return presented_ != nullptr;
    }
    QSize frameSize() const;
    qint64 frameDurationUs() const;
    Q_INVOKABLE void openBound(QObject* site, const QString& point, const QVariantMap& interval,
                               const QString& binding);
    Q_INVOKABLE void openFresh(QObject* site, const QString& point, const QString& binding);
    QVariantMap selection() const
    {
        return interval_.toVariantMap();
    }
    qint64 rangeStart() const;
    qint64 rangeEnd() const;
    QVariantList spans() const;
    Q_INVOKABLE void seek(qint64 utcMs);
    Q_INVOKABLE void close();
    Q_INVOKABLE void togglePlayback();

  signals:
    void changed();
    void positionChanged();

  private:
    void stop(State state, const QString& failure = {});
    void setState(State state);
    void startArchive(QObject* site, const QString& point, const QVariantMap& interval, const QString& binding,
                      bool fresh);
    void requestSession(const QString& binding, bool fresh);
    void watchPoint();
    [[nodiscard]] std::optional<qint64> presentedTimeUs() const;
    QElapsedTimer recordingWait_;
    void manifest(bool recheck);
    void loadPart(bool initialization);
    void playBlock(DecoderChoice decoder);
    void tick();
    void seekPart();
    void retainFrame();
    void cacheBlock(qsizetype index, QByteArray bytes);
    void prefetchNext();

    QPointer<SiteAccess> site_;
    QPointer<QQuickItem> surface_;
    QPointer<QQuickItem> standbySurface_;
    QPointer<QQuickItem> presented_;
    QPointer<QQuickItem> receiving_;
    QString point_, session_, codec_, failure_, binding_;
    QVariant revision_;
    QJsonObject interval_;
    QJsonArray parts_;
    qsizetype index_{};
    QByteArray block_;
    QList<std::pair<qsizetype, QByteArray>> cachedBlocks_;
    qsizetype cachedBytes_{};
    QPointer<QNetworkReply> read_, check_;
    QPointer<QNetworkReply> prefetch_;
    QMetaObject::Connection rights_, access_, siteDestroyed_;
    QTimer expiry_, watch_, playback_;
    QElapsedTimer startup_;
    QElapsedTimer synchronizedAt_;
    QElapsedTimer drift_;
    std::optional<qint64> pendingSeekUs_;
    bool pauseAfterSeek_{};
    bool synchronized_{};
    bool preview_{};
    int direction_{1};
    double rate_{1};
    qint64 synchronizedUs_{};
    qint64 partStartUs_{}, partEndUs_{};
    QDateTime position_;
    QString catalogAt_;
    ArchiveQuery catalog_;
    quint64 generation_{};
    State state_{Closed};
    std::unique_ptr<VideoStream> stream_;
    std::unique_ptr<VideoStream> retained_;
};
} // namespace bacuri::vms::client
