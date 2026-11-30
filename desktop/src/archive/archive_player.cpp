#include "archive/archive_player.hpp"
#include "site/utc_time.hpp"

#include "media/graphics_probe.hpp"
#include <QJsonDocument>
#include <QQuickWindow>
#include <QTimeZone>
#include <algorithm>
#include <climits>

namespace bacuri::vms::client
{
namespace
{
bool usableManifest(const QJsonObject& manifest, const QJsonObject& interval)
{
    const auto parts = manifest.value("parts").toArray();
    if (manifest.value("mime_type") != "video/mp4" || parts.isEmpty())
        return false;
    auto previous = micros(interval.value("start").toString());
    const auto limit = micros(interval.value("end").toString());
    for (const auto& value : parts) {
        const auto part = value.toObject();
        const auto span = part.value("interval").toObject();
        const auto start = micros(span.value("start").toString()), end = micros(span.value("end").toString());
        if (!previous || !limit || !start || !end || *start < *previous || *end <= *start || *end > *limit ||
            !validMediaId(part.value("init_id").toString()) || !validMediaId(part.value("media_id").toString()))
            return false;
        previous = start;
    }
    return true;
}

void playSynchronized(VideoStream& stream, qint64 elapsedNs)
{
    auto* clock = gst_system_clock_obtain();
    const auto now = gst_clock_get_time(clock);
    stream.play_at(clock, now - std::min(now, GstClockTime(elapsedNs)));
    gst_object_unref(clock);
}

bool success(const QNetworkReply& reply, int status, const QString& type)
{
    return reply.error() == QNetworkReply::NoError &&
           reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == status &&
           reply.header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0).trimmed() == type;
}
} // namespace

ArchivePlayer::ArchivePlayer(QQuickItem* parent) : QQuickItem(parent)
{
    connect(&catalog_, &ArchiveQuery::failed, this, [this](const QString& error) { stop(Unavailable, error); });
    connect(&catalog_, &ArchiveQuery::complete, this, [this](const QVariantList& rows) {
        const auto at = catalogAt_;
        const auto stamp = micros(at);
        for (const auto& value : ArchiveQuery::playable(rows)) {
            const auto row = value.toMap();
            const auto span = row.value("interval").toMap();
            const auto start = micros(span.value("start").toString());
            const auto end = micros(span.value("end").toString());
            if (row.value("state") == "recorded" && start && end && stamp && *start <= *stamp && *stamp < *end) {
                const auto point = point_;
                openAt(site_, point, span, at);
                return;
            }
        }
        stop(Unavailable, tr("No recording at this time."));
    });
    expiry_.setSingleShot(true);
    connect(&expiry_, &QTimer::timeout, this, [this] { stop(Unavailable); });
    watch_.setInterval(2000);
    connect(&watch_, &QTimer::timeout, this, [this] { manifest(true); });
    playback_.setInterval(50);
    connect(&playback_, &QTimer::timeout, this, &ArchivePlayer::tick);
}

ArchivePlayer::~ArchivePlayer()
{
    close();
}

void ArchivePlayer::setState(State state)
{
    state_ = state;
    drift_.invalidate();
    emit changed();
}

void ArchivePlayer::close()
{
    stop(Closed);
}

void ArchivePlayer::stop(State state, const QString& failure)
{
    catalog_.cancel();
    catalogAt_.clear();
    failure_ = failure;
    ++generation_;
    disconnect(siteDestroyed_);
    disconnect(rights_);
    disconnect(access_);
    expiry_.stop();
    watch_.stop();
    playback_.stop();
    for (auto* handle : {&read_, &check_, &prefetch_}) {
        if (auto* reply = handle->data()) {
            handle->clear();
            reply->abort();
        }
    }
    stream_.reset();
    retained_.reset();
    presented_ = nullptr;
    block_.clear();
    cachedBlocks_.clear();
    cachedBytes_ = 0;
    if (state != Finished)
        parts_ = {};
    if (site_ && !session_.isEmpty())
        site_->releaseMedia(session_);
    session_.clear();
    pendingSeekUs_.reset();
    pauseAfterSeek_ = false;
    if (state == Closed) {
        point_.clear();
        interval_ = {};
    }
    if (state != Finished && position_.isValid()) {
        position_ = {};
        emit positionChanged();
    }
    setState(state);
}

void ArchivePlayer::retainFrame()
{
    if (standbySurface_ && presented_ && receiving_ == presented_ && stream_) {
        stream_->setPaused(true);
        retained_ = std::move(stream_);
    }
    stream_.reset();
}

qint64 ArchivePlayer::frameDurationUs() const
{
    const auto* current = retained_ ? retained_.get() : stream_.get();
    return current ? current->frameDurationUs() : 0;
}

QSize ArchivePlayer::frameSize() const
{
    const auto* current = retained_ ? retained_.get() : stream_.get();
    return current ? current->frameSize() : QSize{};
}

void ArchivePlayer::open(QObject* source, const QString& point, const QVariantMap& interval)
{
    startArchive(source, point, interval, {}, false);
}

void ArchivePlayer::openAt(QObject* site, const QString& point, const QVariantMap& interval, const QString& at)
{
    open(site, point, interval);
    if (state_ != Loading)
        return;
    const auto instant = micros(at);
    const auto start = micros(interval_.value("start").toString());
    const auto end = micros(interval_.value("end").toString());
    if (!instant || !start || !end || *instant < *start || *instant >= *end) {
        stop(Unavailable);
        return;
    }
    pendingSeekUs_ = *instant;
    pauseAfterSeek_ = true;
}

void ArchivePlayer::openAtTime(QObject* source, const QString& point, const QDateTime& at)
{
    openEventTime(source, point, at.toUTC().toString(Qt::ISODateWithMs));
}

void ArchivePlayer::openEventTime(QObject* source, const QString& point, const QString& utc)
{
    close();
    site_ = qobject_cast<SiteAccess*>(source);
    point_ = point;
    const auto instant = micros(utc);
    if (!instant || !site_ || !site_->ready() || !site_->sessionActions() || site_->point(point).isEmpty()) {
        stop(Unavailable);
        return;
    }
    watchPoint();
    catalogAt_ = utc;
    const auto at = QDateTime::fromMSecsSinceEpoch(*instant / 1000, QTimeZone::UTC);
    setState(Loading);
    catalog_.start(*site_, point_, at.addSecs(-60), at.addSecs(60));
}

void ArchivePlayer::openSynchronized(QObject* site, const QString& point, const QVariantMap& interval,
                                     qint64 utcMs, double rate, bool playing, bool preview)
{
    open(site, point, interval);
    if (state_ == Loading) {
        synchronized_ = true;
        synchronize(utcMs, rate, playing, true, preview);
    }
}

void ArchivePlayer::synchronize(qint64 utcMs, double rate, bool playing, bool exact, bool preview)
{
    if (!synchronized_ || state_ == Closed || state_ == Unavailable)
        return;
    if (utcMs < rangeStart() || utcMs >= rangeEnd()) {
        if (!parts_.isEmpty() && state_ != Finished)
            stop(Finished, tr("No recording at this time."));
        return;
    }
    rate = std::clamp(rate, 0.25, 4.0);
    const bool restart = rate != rate_ || (!playing && state_ == Playing);
    const auto target = utcMs * 1000;
    const auto sincePausedUs = target - synchronizedUs_;
    if (synchronizedAt_.isValid() && target != synchronizedUs_)
        direction_ = target > synchronizedUs_ ? 1 : -1;
    synchronizedAt_.start();
    synchronizedUs_ = target;
    if (!exact && !restart && (state_ == Loading || (!playing && state_ == Paused)))
        return;
    if (playing && !preview && !preview_ && !restart && state_ == Paused && stream_ &&
        position_.isValid() && sincePausedUs >= 0 && sincePausedUs < frameDurationUs() &&
        std::abs(target - position_.toMSecsSinceEpoch() * 1000) < frameDurationUs()) {
        // The exact frame is already prerolled. Resume its pipeline on the common clock.
        playSynchronized(*stream_, qint64(double(sincePausedUs) * 1000 / rate));
        startup_.start();
        playback_.start();
        setState(Playing);
        return;
    }
    if (!exact && !restart && state_ == Playing) {
        const auto frame = presentedTimeUs();
        const auto toleranceUs = std::max<qint64>(80000, frameDurationUs() * 2);
        // The UI position is sampled separately. Check the sink before restarting its decoder.
        if (startup_.elapsed() < 500 || (frame && std::abs(*frame - target) <= toleranceUs)) {
            drift_.invalidate();
            return;
        }
        if (!drift_.isValid())
            drift_.start();
        if (drift_.elapsed() < toleranceUs / 1000)
            return;
    }
    drift_.invalidate();
    if (state_ == Finished) {
        if (!failure_.isEmpty() && std::ranges::none_of(parts_, [target](const QJsonValue& value) {
                const auto span = value.toObject().value("interval").toObject();
                return *micros(span.value("start").toString()) <= target && target < *micros(span.value("end").toString());
            }))
            return;
        const auto id = point_;
        openSynchronized(site_, id, interval_.toVariantMap(), utcMs, rate, playing, preview);
        return;
    }
    rate_ = rate;
    pendingSeekUs_ = target;
    pauseAfterSeek_ = !playing;
    preview_ = preview;
    if (!parts_.isEmpty())
        seekPart();
}

void ArchivePlayer::openBound(QObject* source, const QString& point, const QVariantMap& interval,
                              const QString& binding)
{
    if (binding.toULongLong() == 0) {
        close();
        return;
    }
    startArchive(source, point, interval, binding, false);
}

void ArchivePlayer::openFresh(QObject* source, const QString& point, const QString& binding)
{
    if (binding.toULongLong() == 0) {
        close();
        return;
    }
    const auto now = QDateTime::currentDateTimeUtc();
    startArchive(
        source, point,
        {{"start", now.toString(Qt::ISODateWithMs)}, {"end", now.addMSecs(1).toString(Qt::ISODateWithMs)}},
        binding, true);
}

void ArchivePlayer::startArchive(QObject* source, const QString& point, const QVariantMap& interval,
                                 const QString& binding, bool fresh)
{
    close();
    synchronized_ = false;
    synchronizedAt_.invalidate();
    preview_ = false;
    direction_ = 1;
    rate_ = 1;
    site_ = qobject_cast<SiteAccess*>(source);
    point_ = point;
    binding_ = binding;
    interval_ = QJsonObject::fromVariantMap(interval);
    const auto start = micros(interval_.value("start").toString()),
               end = micros(interval_.value("end").toString());
    if (!site_ || !site_->ready() || !site_->sessionActions() || site_->point(point).isEmpty() || !surface_ ||
        !window() || !start || !end || *end <= *start || *end - *start > 3600000000LL) {
        stop(Unavailable, site_ ? site_->describeError("invalid_request") : QString{});
        return;
    }
    watchPoint();
    recordingWait_.start();
    setState(Loading);
    if (fresh)
        QTimer::singleShot(500, this, [this, binding, generation = generation_] {
            if (generation_ == generation)
                requestSession(binding, true);
        });
    else
        requestSession(binding, false);
}

void ArchivePlayer::watchPoint()
{
    revision_ = site_->point(point_).value("access_revision");
    const auto verify = [this] {
        const auto row = site_->point(point_);
        if (!site_->ready() || row.isEmpty() || row.value("access_revision") != revision_)
            stop(Unavailable);
    };
    siteDestroyed_ = connect(site_, &QObject::destroyed, this, &ArchivePlayer::close);
    rights_ = connect(site_, &SiteAccess::pointsChanged, this, verify);
    access_ = connect(site_, &SiteAccess::accessChanged, this, verify);
}

void ArchivePlayer::requestSession(const QString& binding, bool fresh)
{
    if (fresh)
        interval_["end"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QJsonObject body{{"mode", "archive"}, {"interval", interval_}, {"hevc", true}, {"accept_masked", true}};
    if (!binding.isEmpty())
        body["binding_revision"] = binding;
    const bool started = site_->openMediaSession(
        point_, body,
        [guard = QPointer<ArchivePlayer>(this), site = site_.data(), generation = generation_, binding,
         fresh](QNetworkReply* reply) {
            const auto data = QJsonDocument::fromJson(reply->readAll()).object();
            const auto id = data.value("id").toString();
            if (!guard || guard->generation_ != generation) {
                if (validMediaId(id))
                    site->releaseMedia(id);
                return;
            }
            if (fresh && id.isEmpty() &&
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 409 &&
                guard->recordingWait_.elapsed() < 35000) {
                QTimer::singleShot(500, guard, [guard, binding, generation] {
                    if (guard && guard->generation_ == generation)
                        guard->requestSession(binding, true);
                });
                return;
            }
            const auto selection = data.value("selection").toObject();
            const auto returned = selection.value("interval").toObject();
            if (validMediaId(id))
                guard->session_ = id;
            guard->codec_ = data.value("video").toObject().value("codec").toString("h264");
            const auto expiry = QDateTime::fromString(data.value("expires_at").toString(), Qt::ISODateWithMs);
            const auto remaining = QDateTime::currentDateTimeUtc().msecsTo(expiry);
            if (!success(*reply, 201, "application/json") || guard->session_.isEmpty() ||
                data.value("point_id").toString() != guard->point_ || selection.value("mode") != "archive" ||
                (!binding.isEmpty() && selection.value("binding_revision") != binding) ||
                micros(returned.value("start").toString()) != micros(guard->interval_.value("start").toString()) ||
                micros(returned.value("end").toString()) != micros(guard->interval_.value("end").toString()) ||
                !expiry.isValid() || remaining <= 0) {
                const auto code = data.value("code").toString();
                guard->stop(Unavailable, code.isEmpty() ? QString{} : site->describeError(code));
                return;
            }
            guard->expiry_.start(int(std::min<qint64>(remaining, INT_MAX)));
            guard->manifest(false);
        });
    if (!started)
        stop(Unavailable);
}

void ArchivePlayer::manifest(bool recheck)
{
    if (check_)
        return;
    auto* reply = site_->readMedia(session_);
    if (!reply) {
        stop(Unavailable);
        return;
    }
    check_ = reply;
    if (recheck) {
        // A stalled connection must also remove a paused frame when authorization cannot be confirmed.
        QTimer::singleShot(3000, reply, [reply] {
            if (reply->isRunning())
                reply->abort();
        });
    }
    boundReply(reply, 1024 * 1024);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, recheck] {
        if (check_ != reply)
            return;
        check_.clear();
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        if (!success(*reply, 200, "application/json") || !usableManifest(data, interval_) ||
            (recheck && data.value("parts").toArray() != parts_)) {
            const auto code = data.value("code").toString();
            stop(Unavailable, code.isEmpty() ? QString{} : site_->describeError(code));
            return;
        }
        if (!recheck) {
            parts_ = data.value("parts").toArray();
            index_ = 0;
            watch_.start();
            if (pendingSeekUs_)
                seekPart();
            else
                loadPart(true);
        }
    });
}

void ArchivePlayer::loadPart(bool initialization)
{
    if (synchronized_ && initialization) {
        const auto cached = std::ranges::find(cachedBlocks_, index_, &std::pair<qsizetype, QByteArray>::first);
        if (cached != cachedBlocks_.end()) {
            block_ = cached->second;
            cachedBlocks_.erase(cached);
            cachedBytes_ -= block_.size();
            cacheBlock(index_, block_);
            playBlock(DecoderChoice::automatic);
            return;
        }
    }
    const auto part = parts_.at(index_).toObject();
    auto* reply = site_->readMedia(session_, part.value(initialization ? "init_id" : "media_id").toString());
    if (!reply) {
        stop(Unavailable);
        return;
    }
    read_ = reply;
    // The recorder caps a block at 32 MiB of access units. Allow space for the MP4 container.
    boundReply(reply, initialization ? 1024 * 1024 : 40 * 1024 * 1024);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, initialization] {
        if (read_ != reply)
            return;
        read_.clear();
        if (!success(*reply, 200, "video/mp4") || reply->bytesAvailable() == 0) {
            stop(Unavailable, site_->actionFailure(reply));
            return;
        }
        if (initialization) {
            block_ = reply->readAll();
            loadPart(false);
        } else {
            block_.append(reply->readAll());
            if (synchronized_)
                cacheBlock(index_, block_);
            playBlock(DecoderChoice::automatic);
        }
    });
}

void ArchivePlayer::cacheBlock(qsizetype index, QByteArray bytes)
{
    constexpr qsizetype budget = 8 * 1024 * 1024;
    if (bytes.size() > budget ||
        std::ranges::find(cachedBlocks_, index, &std::pair<qsizetype, QByteArray>::first) != cachedBlocks_.end())
        return;
    while (cachedBytes_ + bytes.size() > budget || cachedBlocks_.size() >= 6) {
        cachedBytes_ -= cachedBlocks_.first().second.size();
        cachedBlocks_.removeFirst();
    }
    cachedBytes_ += bytes.size();
    cachedBlocks_.append({index, std::move(bytes)});
}

void ArchivePlayer::prefetchNext()
{
    const auto next = index_ + direction_;
    if (!synchronized_ || prefetch_ || next < 0 || next >= parts_.size() ||
        std::ranges::find(cachedBlocks_, next, &std::pair<qsizetype, QByteArray>::first) != cachedBlocks_.end())
        return;
    const auto part = parts_.at(next).toObject();
    auto* init = site_->readMedia(session_, part.value("init_id").toString());
    if (!init)
        return;
    prefetch_ = init;
    boundReply(init, 1024 * 1024);
    connect(init, &QNetworkReply::finished, init, &QObject::deleteLater);
    connect(init, &QNetworkReply::finished, this, [this, init, next, part] {
        if (prefetch_ != init)
            return;
        prefetch_.clear();
        if (!success(*init, 200, "video/mp4") || std::abs(next - index_) > 1)
            return;
        auto* media = site_->readMedia(session_, part.value("media_id").toString());
        if (!media)
            return;
        prefetch_ = media;
        boundReply(media, 7 * 1024 * 1024);
        connect(media, &QNetworkReply::finished, media, &QObject::deleteLater);
        connect(media, &QNetworkReply::finished, this, [this, media, next, bytes = init->readAll()]() mutable {
            if (prefetch_ != media)
                return;
            prefetch_.clear();
            if (success(*media, 200, "video/mp4")) {
                bytes.append(media->readAll());
                cacheBlock(next, std::move(bytes));
            }
        });
    });
}

void ArchivePlayer::playBlock(DecoderChoice decoder)
{
    const auto codec = parts_.at(index_).toObject().value("codec").toString(codec_);
    if (codec != "h264" && codec != "h265") {
        stop(Unavailable);
        return;
    }
    const auto span = parts_.at(index_).toObject().value("interval").toObject();
    partStartUs_ = *micros(span.value("start").toString());
    partEndUs_ = *micros(span.value("end").toString());
    auto target = pendingSeekUs_.value_or(partStartUs_);
    if (synchronized_ && !pauseAfterSeek_ && synchronizedAt_.isValid())
        target = synchronizedUs_ + qint64(double(synchronizedAt_.nsecsElapsed() / 1000) * rate_);
    QElapsedTimer transportDelay;
    transportDelay.start();
    const auto offset = preview_ ? 0 : std::clamp(target - partStartUs_, qint64(0), partEndUs_ - partStartUs_ - 1);
    static const bool software = probe_graphics().software;
    stream_ =
        std::make_unique<VideoStream>(0, StreamOptions{.source = {},
                                                       .codec = codec,
                                                       .decoder = software ? DecoderChoice::software : decoder,
                                                       .max_size = software ? QSize(640, 360) : QSize{},
                                                       .max_rate = software && !synchronized_ ? 15 : 0,
                                                       .transport = StreamSource::archive_block,
                                                       .archiveOffsetUs = offset,
                                                       .archiveRate = rate_});
    stream_->create();
    receiving_ = standbySurface_ && presented_ == surface_ ? standbySurface_ : surface_;
    stream_->attach(receiving_, window());
    if (!stream_->loadArchiveBlock(block_)) {
        stop(Unavailable);
        return;
    }
    if (synchronized_ && !pauseAfterSeek_) {
        playSynchronized(*stream_, transportDelay.nsecsElapsed());
    } else if (!stream_->setPaused(pauseAfterSeek_)) {
        stop(Unavailable);
        return;
    }
    startup_.start();
    playback_.start();
}

std::optional<qint64> ArchivePlayer::presentedTimeUs() const
{
    if (stream_) {
        if (const auto elapsed = stream_->elapsedFrameUs())
            return partStartUs_ + std::clamp<qint64>(*elapsed, 0, partEndUs_ - partStartUs_ - 1);
    }
    return {};
}

void ArchivePlayer::tick()
{
    if (!stream_->error().isEmpty() || (state_ == Loading && startup_.elapsed() > 12000)) {
        if (stream_->hardwareActive() && state_ == Loading) {
            stream_.reset();
            playBlock(DecoderChoice::software);
        } else
            stop(Unavailable);
        return;
    }
    const auto frame = presentedTimeUs();
    if (state_ != Paused && frame) {
        const auto stamp = QDateTime::fromMSecsSinceEpoch(*frame / 1000, QTimeZone::UTC);
        if (pendingSeekUs_ || !position_.isValid() || position_ != stamp) {
            position_ = stamp;
            emit positionChanged();
        }
    }
    if (state_ == Loading && frame) {
        block_.clear();
        presented_ = receiving_;
        retained_.reset();
        stream_->attachFrameOwner(this);
        pendingSeekUs_.reset();
        setState(pauseAfterSeek_ ? Paused : Playing);
        pauseAfterSeek_ = false;
        prefetchNext();
    }
    if (state_ == Paused || !stream_->ended())
        return;
    ++index_;
    if (index_ == parts_.size()) {
        stop(Finished);
        return;
    }
    const auto before = parts_.at(index_ - 1).toObject().value("interval").toObject();
    const auto after = parts_.at(index_).toObject().value("interval").toObject();
    if (micros(before.value("end").toString()) < micros(after.value("start").toString())) {
        stop(Finished);
        return;
    }
    playback_.stop();
    retainFrame();
    setState(Loading);
    loadPart(true);
}

qint64 ArchivePlayer::rangeStart() const
{
    const auto span = parts_.isEmpty() ? interval_ : parts_.first().toObject().value("interval").toObject();
    return micros(span.value("start").toString()).value_or(0) / 1000;
}

qint64 ArchivePlayer::rangeEnd() const
{
    const auto span = parts_.isEmpty() ? interval_ : parts_.last().toObject().value("interval").toObject();
    const auto end = micros(span.value("end").toString());
    return end ? (*end + 999) / 1000 : 0;
}

QVariantList ArchivePlayer::spans() const
{
    QVariantList result;
    for (const auto& part : parts_) {
        const auto range = part.toObject().value("interval").toObject();
        result.append(QVariantMap{{"start", *micros(range.value("start").toString()) / 1000},
                                  {"end", (*micros(range.value("end").toString()) + 999) / 1000}});
    }
    return result;
}

void ArchivePlayer::seek(qint64 utcMs)
{
    if (state_ == Closed || state_ == Unavailable || utcMs < rangeStart() || utcMs >= rangeEnd())
        return;
    if (state_ == Finished) {
        const auto point = point_;
        const auto binding = binding_;
        startArchive(site_, point, interval_.toVariantMap(), binding, false);
    }
    if (state_ == Unavailable)
        return;
    pendingSeekUs_ = utcMs * 1000;
    if (!parts_.isEmpty())
        seekPart();
}

void ArchivePlayer::seekPart()
{
    for (qsizetype i = 0; i < parts_.size(); ++i) {
        const auto range = parts_[i].toObject().value("interval").toObject();
        if (*pendingSeekUs_ >= *micros(range.value("end").toString()))
            continue;
        if (synchronized_ && *pendingSeekUs_ < *micros(range.value("start").toString())) {
            stop(Finished, tr("No recording at this time."));
            return;
        }
        if (!synchronized_)
            pauseAfterSeek_ = state_ == Paused || pauseAfterSeek_;
        playback_.stop();
        if (auto* reply = read_.data()) {
            read_.clear();
            reply->abort();
        }
        retainFrame();
        block_.clear();
        index_ = i;
        setState(Loading);
        loadPart(true);
        return;
    }
    stop(Finished, synchronized_ ? tr("No recording at this time.") : QString{});
}

void ArchivePlayer::togglePlayback()
{
    if (state_ == Finished) {
        const auto point = point_;
        const auto binding = binding_;
        startArchive(site_, point, interval_.toVariantMap(), binding, false);
        return;
    }
    if (state_ != Playing && state_ != Paused)
        return;
    const bool pause = state_ == Playing;
    if (stream_->setPaused(pause))
        setState(pause ? Paused : Playing);
    else
        stop(Unavailable);
}
} // namespace bacuri::vms::client
