#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSet>
#include <QVariant>

namespace bacuri::vms::client
{
class Workspace;
class ViewingHistory final : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged FINAL)
  public:
    explicit ViewingHistory(Workspace* site);
    Q_INVOKABLE void sample(QQuickWindow* window, const QVariantList& surfaces,
                            const QVariantList& obstructions = {});
    void reset();
    bool paused() const
    {
        return paused_;
    }
    void setPaused(bool value);
    qint64 begin(const QString& profile, const QString& layout, qint64 now);
    void reviewed(const QString& profile, const QString& layout, qint64 until);
    bool seen(const QString& profile, const QString& point, qint64 at) const;
  signals:
    void pausedChanged();

  private:
    struct Sample {
        qint64 time{};
        QSet<QString> points;
    };
    struct History {
        QVariantMap spans, reviews;
        bool dirty{};
    };
    History& load(const QString& profile);
    void flush();
    Workspace* site_;
    QHash<QString, History> profiles_;
    QHash<QQuickWindow*, Sample> samples_;
    QSet<QQuickWindow*> windows_;
    qint64 lastWrite_{};
    bool paused_{};
};
} // namespace bacuri::vms::client
