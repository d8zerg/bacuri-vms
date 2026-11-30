#include "live/live_commands.hpp"
#include <QJsonDocument>
#include <QCoreApplication>
#include <QJsonArray>

namespace bacuri::vms::client
{
namespace
{
QString message(const char* source)
{
    return QCoreApplication::translate("Shell", source);
}
} // namespace
void LiveCommands::readCameraControls(bool refresh)
{
    const auto id = context_.focusedCamera();
    const auto point = context_.site().point(id);
    const auto device = point.value("ptz").toMap().value("device_id").toString();
    const auto key = !id.isEmpty() && !device.isEmpty()
                         ? id + "/" + device + "/" + point.value("access_revision").toString()
                         : QString{};
    const auto recordingKey =
        point.value("can_record").toBool() ? id + "/" + point.value("access_revision").toString() : QString{};
    if (recordingKey != manualKey_) {
        manualKey_ = recordingKey;
        manual_.clear();
        if (auto* reply = std::exchange(manualRead_, {}).data())
            reply->abort();
        readManual();
    }
    const bool replaced = key != controlsKey_;
    if (moving() && (replaced || !canMove(motionDirection_)))
        stopMotion();
    if (!replaced && (!refresh || controlsRead_))
        return;
    controlsKey_ = key;
    if (auto* previous = controlsRead_.data()) {
        controlsRead_.clear();
        previous->abort();
    }
    if (replaced) {
        controls_.clear();
        cameraActions_.clear();
        presets_.clear();
    }
    if (key.isEmpty())
        return;
    auto* reply = context_.site().pointRequest(id, "ptz", {});
    if (!reply)
        return;
    controlsRead_ = reply;
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, device] {
        if (controlsRead_ != reply)
            return;
        controlsRead_.clear();
        controls_.clear();
        cameraActions_.clear();
        presets_.clear();
        if (reply->error() != QNetworkReply::NoError) {
            controls_["error"] = context_.site().actionFailure(reply);
            emit changed();
            return;
        }
        const auto catalog = QJsonDocument::fromJson(reply->readAll()).object();
        if (catalog.value("device_id").toString() != device) {
            emit changed();
            return;
        }
        controls_ = catalog.toVariantMap();
        const auto actions = catalog.value("actions").toArray();
        for (const auto entry : actions) {
            const auto action = entry.toObject().toVariantMap();
            const auto command = action.value("command").toString();
            if (command.isEmpty() ||
                QStringList{"left", "right", "up", "down", "zoom_in", "zoom_out", "stop"}.contains(command))
                continue;
            cameraActions_.append(action);
            if (command == "preset_goto" && !action.value("target").toString().isEmpty() && presets_.size() < 8)
                presets_.append(action);
        }
        emit changed();
    });
}
void LiveCommands::readManual(bool toggle)
{
    if (manualKey_.isEmpty() || manual_.value("busy").toBool() || (toggle && !manual_.value("enabled").toBool()) ||
        (!toggle && manualRead_))
        return;
    if (auto* previous = std::exchange(manualRead_, {}).data())
        previous->abort();
    QJsonObject body;
    if (toggle)
        body["active"] = !manual_.value("active").toBool();
    auto* reply = context_.site().pointRequest(context_.focusedCamera(), "recording", {}, body);
    if (!reply)
        return;
    manualRead_ = reply;
    if (toggle) {
        manual_["busy"] = true;
        emit changed();
    }
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply, toggle] {
        if (manualRead_ != reply)
            return;
        manualRead_.clear();
        if (reply->error() == QNetworkReply::NoError)
            manual_ = QJsonDocument::fromJson(reply->readAll()).object().toVariantMap();
        else {
            manual_ = {{"error", context_.site().actionFailure(reply)}};
            if (toggle)
                context_.feedback(manual_.value("error").toString());
        }
        emit changed();
    });
}
QVariantList LiveCommands::ptzOptions() const
{
    QVariantList choices;
    for (const auto& value : cameraActions_) {
        auto option = value.toMap();
        const auto name = ptzName(option.value("command").toString());
        option["text"] =
            option.value("target").toString().isEmpty() ? name : name + " · " + option.value("label").toString();
        option["value"] = choices.size();
        choices.append(option);
    }
    return choices;
}
void LiveCommands::confirmPreset(int number)
{
    if (context_.focusedCamera().isEmpty() || number < 1 || number > presets_.size())
        return;
    auto point = context_.site().point(context_.focusedCamera());
    point["preset"] = presets_.at(number - 1).toMap().value("target");
    context_.tool("ptz", point);
}
void LiveCommands::startMotion(const QString& id, const QString& command)
{
    static const QStringList directions{"left", "right", "up", "down", "zoom_in", "zoom_out"};
    if (!motionPoint_.isEmpty() || !directions.contains(command) || id.isEmpty() || context_.focusedCamera() != id)
        return;
    const auto ptz = context_.site().point(id).value("ptz").toMap();
    if (!canMove(command))
        return;
    motionDevice_ = ptz.value("device_id").toString();
    motionPoint_ = id;
    motionDirection_ = command;
    ++motionGeneration_;
    sendMotion();
}
void LiveCommands::steerMotion(const QString& id, const QString& direction)
{
    if (motionPoint_.isEmpty()) {
        startMotion(id, direction);
        return;
    }
    if (motionPoint_ != id || direction == motionDirection_ || !canMove(direction))
        return;
    motionDirection_ = direction;
    if (motionTimer_.isActive()) {
        motionTimer_.stop();
        sendMotion();
    }
}
void LiveCommands::sendMotion()
{
    if (motionPoint_.isEmpty())
        return;
    const auto id = motionPoint_, device = motionDevice_;
    auto* reply =
        context_.site().pointRequest(id, "ptz", {}, {{"device_id", device}, {"command", motionDirection_}});
    if (!reply) {
        stopMotion();
        return;
    }
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, &context_.site(),
            [owner = QPointer<LiveCommands>(this), workspace = &context_.site(), reply, id, device,
             generation = motionGeneration_, direction = motionDirection_] {
                if (owner && owner->motionGeneration_ == generation && owner->motionPoint_ == id) {
                    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 204) {
                        // The camera's continuous move expires after one second.
                        owner->motionTimer_.start(direction == owner->motionDirection_ ? 450 : 0);
                    } else {
                        owner->stopMotion();
                        owner->reportPtzFailure(reply);
                    }
                    return;
                }
                // A short press can end before the site reports that another operator owns the camera.
                if (owner && owner->motionGeneration_ == generation + 1 && owner->motionPoint_.isEmpty() &&
                    workspace->ready() && owner->context_.focusedCamera() == id &&
                    reply->error() != QNetworkReply::NoError)
                    owner->reportPtzFailure(reply);
                // Release may precede acknowledgement of a move that was already in flight.
                if (owner && owner->motionPoint_ == id && owner->motionDevice_ == device)
                    return;
                if (auto* stop =
                        workspace->pointRequest(id, "ptz", {}, {{"device_id", device}, {"command", "stop"}}))
                    QObject::connect(stop, &QNetworkReply::finished, stop, &QObject::deleteLater);
            });
}
void LiveCommands::reportPtzFailure(QNetworkReply* reply)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!status || (status < 400 && reply->error() != QNetworkReply::NoError)) {
        context_.actionError(context_.site().describeError("camera_ptz_unknown"), "ptz-control",
                             "camera_ptz_unknown");
        return;
    }
    context_.reportFailure(reply, "ptz-control");
}
void LiveCommands::stopCamera(const QString& id)
{
    if (moving()) {
        stopMotion();
        return;
    }
    const auto ptz = context_.camera().value("ptz").toMap();
    if (id != context_.focusedCamera() || !ptz.value("commands").toList().contains("stop"))
        return;
    if (auto* reply = context_.site().pointRequest(
            id, "ptz", {}, {{"device_id", ptz.value("device_id").toString()}, {"command", "stop"}})) {
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        connect(reply, &QNetworkReply::finished, this, [this, reply] {
            if (reply->error() != QNetworkReply::NoError)
                reportPtzFailure(reply);
        });
    }
}
void LiveCommands::stopMotion()
{
    motionTimer_.stop();
    if (motionPoint_.isEmpty())
        return;
    ++motionGeneration_;
    const auto id = std::exchange(motionPoint_, {}), device = std::exchange(motionDevice_, {});
    emit motionStopped();
    if (auto* stop = context_.site().pointRequest(id, "ptz", {}, {{"device_id", device}, {"command", "stop"}})) {
        connect(stop, &QNetworkReply::finished, stop, &QObject::deleteLater);
        connect(stop, &QNetworkReply::finished, this, [this, stop, id, generation = motionGeneration_] {
            if (generation == motionGeneration_ && context_.focusedCamera() == id &&
                stop->error() != QNetworkReply::NoError)
                reportPtzFailure(stop);
        });
    }
}
void LiveCommands::sendPtz(const CommandInput& input)
{
    const auto& [id, start, end, argument] = input;
    const auto point = context_.site().point(id);
    const auto ptz = point.value("ptz").toMap();
    if (!std::ranges::any_of(cameraActions_, [&](const QVariant& value) {
            const auto action = value.toMap();
            return action.value("command") == start && action.value("target") == argument;
        })) {
        context_.feedback(message("This action is unavailable."));
        return;
    }
    QJsonObject body{{"device_id", ptz.value("device_id").toString()}, {"command", start}};
    if (!argument.isEmpty())
        body["target"] = argument;
    auto* reply = context_.site().pointRequest(id, "ptz", {}, body);
    if (!reply) {
        context_.feedback(message("This action is unavailable."));
        return;
    }
    if (end != "stay")
        context_.submitted();
    jobs_.append(reply);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (!jobs_.removeOne(reply))
            return;
        if (reply->error() == QNetworkReply::OperationCanceledError)
            return;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute) == 204)
            context_.feedback(message("Camera command acknowledged."));
        else
            reportPtzFailure(reply);
    });
}
} // namespace bacuri::vms::client
