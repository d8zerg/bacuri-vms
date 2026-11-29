#include "live/audio_channel.hpp"
#include <QJsonDocument>
#include <QUuid>
#include <QtEndian>
#include <cmath>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>

namespace bacuri::vms::client
{
AudioChannel::AudioChannel(QObject* parent) : QObject(parent)
{
    timer_.setSingleShot(true);
    limit_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &AudioChannel::exchange);
    connect(&limit_, &QTimer::timeout, this, &AudioChannel::stop);
}
AudioChannel::~AudioChannel()
{
    stop();
}
void AudioChannel::stop()
{
    if (!active())
        return;
    ++generation_;
    timer_.stop();
    limit_.stop();
    disconnect(rights_);
    disconnect(points_);
    const auto mode = std::exchange(mode_, {});
    auto* pending = std::exchange(reply_, {}).data();
    if (pipeline_) {
        gst_element_set_state(pipeline_, GST_STATE_NULL);
        gst_clear_object(&endpoint_);
        gst_clear_object(&pipeline_);
    }
    if (site_ && (mode == "talk" || mode == "record")) {
        QJsonObject body{{"device_id", device_}, {"mode", mode == "talk" ? "mute" : "record_stop"}};
        if (mode == "talk")
            body["session"] = session_;
        const auto release = [site = site_, point = point_, body] {
            if (site)
                if (auto* reply = site->pointRequest(point, "audio", {}, body))
                    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        };
        release();
        if (pending)
            connect(pending, &QNetworkReply::finished, site_,
                    [owner = QPointer<AudioChannel>(this), mode, device = device_, release] {
                        // A late packet can arrive after mute. A new talk session has its own token.
                        if (mode == "talk" || !owner || owner->device_ != device || owner->mode_ != "record")
                            release();
                    });
    } else if (pending)
        pending->abort();
    emit changed();
}
void AudioChannel::deviceFailure()
{
    stop();
    emit failed(tr("Audio device unavailable"));
}
void AudioChannel::start(QObject* source, const QString& point, const QString& mode, qint64 positionMs)
{
    stop();
    site_ = qobject_cast<SiteAccess*>(source);
    if (!site_ || !site_->ready() || !QStringList{"listen", "record", "talk", "archive"}.contains(mode))
        return;
    const auto row = site_->point(point);
    const auto audio = row.value("audio").toMap();
    device_ = audio.value("device_id").toString();
    if (device_.isEmpty() || !audio.value(mode).toBool() || (mode == "archive" && positionMs <= 0))
        return;
    point_ = point;
    mode_ = mode;
    cursor_ = mode == "archive" ? positionMs * 1000 : 0;
    sequence_ = 0;
    session_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto verify = [this, revision = row.value("access_revision")] {
        const auto current = site_->point(point_);
        const auto caps = current.value("audio").toMap();
        if (!site_->ready() || current.value("access_revision") != revision ||
            caps.value("device_id") != device_ || !caps.value(mode_).toBool())
            stop();
    };
    rights_ = connect(site_, &SiteAccess::accessChanged, this, verify);
    points_ = connect(site_, &SiteAccess::pointsChanged, this, verify);
    if (mode != "record") {
        const char* description =
            mode == "talk"
                ? "pulsesrc ! audioconvert ! audioresample ! audio/x-raw,format=S16LE,channels=1,rate=8000 ! "
                  "audiobuffersplit output-buffer-duration=1/10 ! appsink name=pcm max-buffers=2 drop=true "
                  "sync=false"
                : "appsrc name=pcm is-live=true format=time do-timestamp=true "
                  "caps=audio/x-raw,format=S16LE,channels=1,rate=8000,layout=interleaved ! "
                  "audioconvert ! audioresample ! pulsesink";
        GError* err{};
        pipeline_ = gst_parse_launch(description, &err);
        if (err || !pipeline_) {
            g_clear_error(&err);
            deviceFailure();
            return;
        }
        endpoint_ = gst_bin_get_by_name(GST_BIN(pipeline_), "pcm");
        if (!endpoint_ || gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
            deviceFailure();
            return;
        }
    }
    if (mode == "talk") {
        limit_.start(30000);
        captureWait_.start();
    }
    emit changed();
    exchange();
}
void AudioChannel::exchange()
{
    QJsonObject body{{"device_id", device_}, {"mode", mode_}};
    if (pipeline_) {
        auto* bus = gst_element_get_bus(pipeline_);
        auto* failure = gst_bus_pop_filtered(bus, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        gst_object_unref(bus);
        if (failure) {
            gst_message_unref(failure);
            deviceFailure();
            return;
        }
    }
    if (mode_ == "talk") {
        auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(endpoint_), 0);
        if (!sample) {
            if (captureWait_.elapsed() >= 3000)
                deviceFailure();
            else
                timer_.start(20);
            return;
        }
        auto* buffer = gst_sample_get_buffer(sample);
        QByteArray pcm(1600, Qt::Uninitialized);
        const auto bytes = gst_buffer_extract(buffer, 0, pcm.data(), static_cast<gsize>(pcm.size()));
        gst_sample_unref(sample);
        if (bytes != size_t(pcm.size())) {
            deviceFailure();
            return;
        }
        captureWait_.restart();
        body["session"] = session_;
        body["sequence"] = sequence_++;
        body["pcm"] = QString::fromLatin1(pcm.toBase64());
    } else if (cursor_)
        body["at_us"] = cursor_;
    auto* reply = site_->pointRequest(point_, "audio", {}, body);
    if (!reply) {
        stop();
        return;
    }
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation = generation_] {
        if (generation != generation_)
            return;
        reply_.clear();
        if (reply->error() != QNetworkReply::NoError) {
            const auto message = site_->actionFailure(reply);
            stop();
            emit failed(message);
            return;
        }
        int delay = mode_ == "record" ? 850 : 0;
        if (mode_ == "listen" || mode_ == "archive") {
            const auto data = QJsonDocument::fromJson(reply->readAll()).object();
            const auto bytes = QByteArray::fromBase64(data.value("pcm").toString().toLatin1(),
                                                      QByteArray::AbortOnBase64DecodingErrors);
            const auto start = data.value("start_us").toInteger();
            if (start <= 0 || bytes.isEmpty() || bytes.size() > 16000 || bytes.size() % 2 || start < cursor_) {
                deviceFailure();
                return;
            }
            auto* buffer = gst_buffer_new_allocate(nullptr, static_cast<gsize>(bytes.size()), nullptr);
            gst_buffer_fill(buffer, 0, bytes.constData(), static_cast<gsize>(bytes.size()));
            GST_BUFFER_DURATION(buffer) = static_cast<GstClockTime>(bytes.size()) * GST_SECOND / 16000;
            if (gst_app_src_push_buffer(GST_APP_SRC(endpoint_), buffer) != GST_FLOW_OK) {
                deviceFailure();
                return;
            }
            cursor_ = start + bytes.size() / 2 * 125;
            if (mode_ == "archive") {
                double sum = 0;
                for (qsizetype i = 0; i < bytes.size(); i += 2) {
                    const double sample = qFromLittleEndian<qint16>(bytes.constData() + i) / 32768.0;
                    sum += sample * sample;
                }
                emit level(start / 1000, (cursor_ + 999) / 1000,
                           std::sqrt(sum / static_cast<double>(bytes.size() / 2)));
            }
            delay = static_cast<int>(bytes.size() / 16);
        }
        timer_.start(delay);
    });
}
} // namespace bacuri::vms::client
