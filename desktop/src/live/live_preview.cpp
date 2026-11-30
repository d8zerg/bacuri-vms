#include "live/live_preview.hpp"
#include "media/graphics_probe.hpp"
#include <algorithm>
#include <QJsonDocument>
#include <gst/gst.h>
#include <QQuickWindow>
#include <gst/sdp/sdp.h>
#define GST_USE_UNSTABLE_API
#include <gst/webrtc/webrtc.h>

namespace bacuri::vms::client
{
namespace
{
bool softwareOutput()
{
    static const bool software = probe_graphics().software;
    return software;
}
void offerReady(GstPromise* promise, gpointer data)
{
    auto* peer = GST_ELEMENT(data);
    const auto* reply = gst_promise_get_reply(promise);
    GstWebRTCSessionDescription* offer{};
    if (reply && gst_structure_get(reply, "offer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &offer, nullptr)) {
        g_signal_emit_by_name(peer, "set-local-description", offer, nullptr);
        gst_webrtc_session_description_free(offer);
    }
    gst_promise_unref(promise);
}
} // namespace
LivePreview::~LivePreview()
{
    close();
}
void LivePreview::close()
{
    disconnect(rights_);
    disconnect(state_);
    retry_.stop();
    retry_.disconnect(this);
    clearSession();
    retained_.reset();
    presented_ = nullptr;
    point_.clear();
    frameSize_ = {};
    video_.clear();
    reduced_.invalidate();
    lastFrame_.invalidate();
    ready_ = stale_ = false;
    secondsSinceFrame_ = 0;
    emit changed();
}
void LivePreview::clearSession()
{
    ++generation_;
    poll_.stop();
    expiry_.stop();
    poll_.disconnect(this);
    expiry_.disconnect(this);
    playback_.reset();
    stream_ = nullptr;
    if (peer_) {
        gst_object_unref(peer_);
        peer_ = nullptr;
    }
    if (workspace_ && !session_.isEmpty())
        workspace_->releaseMedia(session_);
    session_.clear();
    sent_ = false;
    lastPts_.reset();
}
bool LivePreview::permitted(const QVariantMap& point) const
{
    return point.value("can_live", point.value("can_preview")).toBool() &&
           (!thumbnail_ || point.value("can_preview").toBool());
}
void LivePreview::open(QObject* site, const QString& id, bool thumbnail)
{
    auto* workspace = qobject_cast<SiteAccess*>(site);
    const bool changedMode = thumbnail_ != thumbnail;
    thumbnail_ = thumbnail;
    if (id == point_ && workspace == workspace_) {
        if (workspace && !permitted(workspace->point(id)))
            close();
        else if (changedMode && !id.isEmpty() && requested_ != requestedQuality())
            start(workspace, id, DecoderChoice::automatic);
        return;
    }
    start(workspace, id, DecoderChoice::automatic);
}
QString LivePreview::requestedQuality() const
{
    if (thumbnail_ || reduced_.isValid())
        return "secondary";
    if (quality_ != "auto")
        return quality_;
    const auto pixels = width() * (window() ? window()->effectiveDevicePixelRatio() : 1.0);
    return preferMain_ && pixels >= 960 ? "main" : "secondary";
}
void LivePreview::setQuality(const QString& quality)
{
    if (quality_ == quality || (quality != "auto" && quality != "main" && quality != "secondary"))
        return;
    quality_ = quality;
    reduced_.invalidate();
    if (!point_.isEmpty() && requested_ != requestedQuality())
        start(workspace_, point_, DecoderChoice::automatic);
    emit changed();
}
void LivePreview::reconnect(bool degrade)
{
    if (point_.isEmpty())
        return;
    if (degrade)
        reduced_.start();
    if (ready_ && playback_ &&
        ((wallOutput_ && stream_->picture()) || (standbySurface_ && receiving_ == presented_))) {
        stream_->setPaused(true);
        retained_ = std::move(playback_);
    }
    clearSession();
    ready_ = bool(retained_);
    stale_ = ready_;
    if (stale_)
        secondsSinceFrame_ = int(lastFrame_.elapsed() / 1000);
    emit changed();
    if (!retry_.isActive())
        retry_.start();
}
void LivePreview::start(SiteAccess* workspace, const QString& id, DecoderChoice decoder)
{
    const auto pointId = id;
    const bool same = workspace == workspace_ && pointId == point_ && !pointId.isEmpty();
    if (same) {
        if (ready_ && playback_ &&
            ((wallOutput_ && stream_->picture()) || (standbySurface_ && receiving_ == presented_))) {
            stream_->setPaused(true);
            retained_ = std::move(playback_);
        }
        clearSession();
        if (!retained_) {
            ready_ = false;
            presented_ = nullptr;
        }
    } else
        close();
    if (!workspace || !workspace->sessionActions() || !workspace->ready() || pointId.isEmpty() ||
        (!wallOutput_ && (!surface_ || !window())))
        return;
    decoder_ = decoder;
    const auto point = workspace->point(pointId);
    if (!permitted(point) || (same && point.value("access_revision") != revision_)) {
        close();
        return;
    }
    if (!same) {
        workspace_ = workspace;
        point_ = pointId;
        revision_ = point.value("access_revision");
        auto verify = [this] {
            const auto row = workspace_->point(point_);
            if (!workspace_->ready() || !permitted(row) || row.value("access_revision") != revision_)
                close();
            else if (row.value("connection") != "online")
                reconnect(false);
        };
        rights_ = connect(workspace, &SiteAccess::pointsChanged, this, verify);
        state_ = connect(workspace, &SiteAccess::accessChanged, this, verify);
        retry_.setInterval(1000);
        retry_.setSingleShot(true);
        connect(&retry_, &QTimer::timeout, this, [this] {
            if (workspace_)
                start(workspace_, point_, decoder_);
        });
    }
    if (point.value("connection") != "online") {
        reconnect(false);
        return;
    }
    retry_.stop();
    requested_ = requestedQuality();
    const auto pixels = wallOutput_
                            ? (requested_ == "main" ? 1920 : 640)
                            : qRound(std::clamp(width() * window()->effectiveDevicePixelRatio(), 1.0, 16384.0));
    QJsonObject request{{"mode", "live"},
                        {"quality", requested_},
                        {"hevc", true},
                        {"accept_masked", true},
                        {"cell_width", pixels}};
    auto* reply = workspace->pointRequest(pointId, "media-sessions", {}, request);
    if (!reply) {
        reconnect(false);
        return;
    }
    QTimer::singleShot(10000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, workspace,
            [guard = QPointer<LivePreview>(this), workspace, reply, generation = generation_] {
                reply->deleteLater();
                const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
                const auto session = obj.value("id").toString();
                if (!guard || guard->generation_ != generation) {
                    if (validMediaId(session))
                        workspace->releaseMedia(session);
                    return;
                }
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status != 201 || reply->error() != QNetworkReply::NoError || !validMediaId(session) ||
                    obj.value("point_id").toString() != guard->point_ ||
                    obj.value("selection").toObject().value("mode") != "live") {
                    if (validMediaId(session))
                        workspace->releaseMedia(session);
                    if (status == 401 || status == 403 || status == 404)
                        guard->close();
                    else
                        guard->reconnect(guard->requested_ == "main");
                    return;
                }
                guard->session_ = session;
                const auto remaining = QDateTime::currentDateTimeUtc().msecsTo(
                    QDateTime::fromString(obj.value("expires_at").toString(), Qt::ISODateWithMs));
                if (remaining <= 0) {
                    guard->close();
                    return;
                }
                guard->expiry_.setSingleShot(true);
                connect(&guard->expiry_, &QTimer::timeout, guard, [guard] { guard->reconnect(false); });
                guard->expiry_.start(int(std::min<qint64>(remaining, INT_MAX)));
                const auto video = obj.value("video").toObject();
                guard->incomingVideo_ = video.toVariantMap();
                guard->negotiate(video.value("codec").toString());
            });
    emit changed();
}
void LivePreview::negotiate(const QString& codec)
{
    if (codec != "h264" && codec != "h265") {
        close();
        return;
    }
    const auto software = softwareOutput();
    auto stream = std::make_unique<VideoStream>(
        0, StreamOptions{.source = {},
                         .codec = codec,
                         .decoder = software || wallSoftware_ ? DecoderChoice::software : decoder_,
                         .max_size = software ? QSize(640, 360) : QSize{},
                         .max_rate = software || thumbnail_ || reduced_.isValid() ? 15 : 0,
                         .transport = StreamSource::webrtc,
                         .wallOutput = wallOutput_,
                         .wallSoftware = wallSoftware_});
    stream->create();
    peer_ = stream->webRtcPeer();
    if (!peer_) {
        close();
        return;
    }
    receiving_ = standbySurface_ && presented_ == surface_ ? standbySurface_ : surface_;
    if (!wallOutput_)
        stream->attach(receiving_, window());
    stream->onFirstFrame([this, generation = generation_] {
        QMetaObject::invokeMethod(
            this,
            [this, generation] {
                if (generation == generation_) {
                    presented_ = receiving_;
                    retained_.reset();
                    stream_->attachFrameOwner(this);
                    video_ = incomingVideo_;
                    if (requested_ == "main" && video_.value("reason") == "bandwidth") {
                        reduced_.start();
                        requested_ = "secondary";
                    }
                    frameSize_ = {video_.value("width").toInt(), video_.value("height").toInt()};
                    lastFrame_.start();
                    stale_ = false;
                    secondsSinceFrame_ = 0;
                    ready_ = true;
                    emit changed();
                }
            },
            Qt::QueuedConnection);
    });
    playback_ = std::make_unique<StreamGroup>(window(), 0);
    stream_ = &playback_->add(std::move(stream));
    auto caps = QString("application/x-rtp,media=video,clock-rate=(int)90000,encoding-name=%1,payload=(int)96")
                    .arg(codec.toUpper());
    if (codec == "h264")
        caps += ",packetization-mode=(string)1";
    auto* offerCaps = gst_caps_from_string(caps.toUtf8().constData());
    GstWebRTCRTPTransceiver* receiver{};
    g_signal_emit_by_name(peer_, "add-transceiver", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, offerCaps,
                          &receiver);
    gst_caps_unref(offerCaps);
    if (!receiver) {
        close();
        return;
    }
    gst_object_unref(receiver);
    const auto offer = [this] {
        auto* promise = gst_promise_new_with_change_func(offerReady, gst_object_ref(peer_), gst_object_unref);
        g_signal_emit_by_name(peer_, "create-offer", nullptr, promise);
    };
    if (wallOutput_) {
        auto* clock = gst_system_clock_obtain();
        stream_->play_at(clock, 0);
        gst_object_unref(clock);
        offer();
    } else
        playback_->start(offer);
    startup_.start();
    connect(&poll_, &QTimer::timeout, this, &LivePreview::tick);
    poll_.start(25);
}
void LivePreview::tick()
{
    const auto pts = stream_->last_pts();
    if (pts && pts != lastPts_) {
        lastPts_ = pts;
        lastFrame_.start();
        if (wallOutput_)
            emit pictureChanged();
    }
    if (!stream_->error().isEmpty() || (!pts && startup_.elapsed() > 12000)) {
        if (decoder_ != DecoderChoice::software && stream_->hardwareActive()) {
            const auto id = point_;
            start(workspace_, id, DecoderChoice::software);
        } else if (wallOutput_ && !wallSoftware_) {
            wallSoftware_ = true;
            start(workspace_, point_, DecoderChoice::software);
        } else
            reconnect(requested_ == "main");
        return;
    }
    if (pts && lastFrame_.elapsed() >= 1500) {
        reconnect(requested_ == "main");
        return;
    }
    if (pts && reduced_.isValid() && reduced_.elapsed() >= 15000)
        reduced_.invalidate();
    if (pts && startup_.elapsed() >= 1500 && requested_ != requestedQuality()) {
        start(workspace_, point_, DecoderChoice::automatic);
        return;
    }
    if (!sent_) {
        GstWebRTCICEGatheringState state{};
        g_object_get(peer_, "ice-gathering-state", &state, nullptr);
        if (state != GST_WEBRTC_ICE_GATHERING_STATE_COMPLETE)
            return;
        GstWebRTCSessionDescription* local{};
        g_object_get(peer_, "local-description", &local, nullptr);
        if (!local)
            return;
        auto* text = gst_sdp_message_as_text(local->sdp);
        auto* reply = workspace_->offerMedia(session_, QByteArray(text));
        g_free(text);
        gst_webrtc_session_description_free(local);
        if (!reply) {
            reconnect(false);
            return;
        }
        sent_ = true;
        QTimer::singleShot(10000, reply, [reply] {
            if (reply->isRunning())
                reply->abort();
        });
        poll_.setInterval(wallOutput_ ? 16 : 250);
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        connect(reply, &QNetworkReply::finished, this, [this, reply, generation = generation_] {
            if (generation_ != generation)
                return;
            GstSDPMessage* answer{};
            const auto sdp = reply->readAll();
            if (reply->error() != QNetworkReply::NoError || sdp.size() > 65536 ||
                gst_sdp_message_new_from_text(sdp.constData(), &answer) != GST_SDP_OK) {
                if (answer)
                    gst_sdp_message_free(answer);
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (status == 401 || status == 403 || status == 404)
                    close();
                else
                    reconnect(requested_ == "main");
                return;
            }
            auto* remote = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_ANSWER, answer);
            g_signal_emit_by_name(peer_, "set-remote-description", remote, nullptr);
            gst_webrtc_session_description_free(remote);
        });
    }
}
NativeFrame::Sample LivePreview::wallPicture() const
{
    if (!ready_)
        return {};
    if (retained_)
        return retained_->streams().front()->picture();
    return stream_ ? stream_->picture() : NativeFrame::Sample{};
}

QJsonObject LivePreview::report() const
{
    auto result = stream_ ? stream_->report() : QJsonObject{};
    result.insert("video", QJsonObject::fromVariantMap(video_));
    result.insert("requested_profile", requested_);
    result.insert("stale", stale_);
    return result;
}
} // namespace bacuri::vms::client
