#pragma once

#include "commands/window_context.hpp"

#include <QPointer>
#include <QSet>
#include <QTimer>

namespace bacuri::vms::client
{
class LiveCommands final : public QObject
{
    Q_OBJECT
  public:
    explicit LiveCommands(WindowContext& context);
    ~LiveCommands() override;
    static void install(CommandRegistry&, ContextAccess, FeatureAccess<LiveCommands>);
    void readCameraControls(bool refresh = false);
    void readManual(bool toggle = false);
    QVariantMap controls() const
    {
        return controls_;
    }
    QVariantMap manual() const
    {
        return manual_;
    }

    void confirmPreset(int number);
    QVariantList ptzOptions() const;
    QVariantList presets() const
    {
        return presets_;
    }
    void startMotion(const QString& id, const QString& direction);
    void steerMotion(const QString& id, const QString& direction);
    void stopCamera(const QString& id);
    void stopMotion();
    bool moving() const
    {
        return !motionPoint_.isEmpty();
    }
    void cancelCommands();
    static QString ptzName(const QString& command);

  signals:
    void changed();
    void motionStopped();

  private:
    bool canMove(const QString& direction) const;
    bool canCapture(const QVariantMap& point) const;
    void snapshot(const QString& point);
    void sendPtz(const CommandInput& input);
    void sendMotion();
    void reportPtzFailure(QNetworkReply* reply);
    WindowContext& context_;
    QString controlsKey_, manualKey_;
    QVariantMap controls_, manual_;
    QPointer<QNetworkReply> manualRead_;
    QPointer<QNetworkReply> controlsRead_;
    QVariantList cameraActions_, presets_;
    QTimer motionTimer_;
    quint64 motionGeneration_{};
    QString motionDirection_, motionPoint_, motionDevice_;
    QList<QPointer<QNetworkReply>> jobs_;
};
} // namespace bacuri::vms::client
