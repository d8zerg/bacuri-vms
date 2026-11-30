#pragma once

#include <QList>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QRectF>
#include <QStringList>
#include <QVariantList>
#include <memory>
class QScreen;

namespace bacuri::vms::client
{
QString wallScreenId(const QScreen* screen);
QScreen* wallScreen(const QString& id);

class WallLayout : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int count READ count NOTIFY changed FINAL)
    Q_PROPERTY(bool adaptive READ adaptive WRITE setAdaptive NOTIFY changed FINAL)
    Q_PROPERTY(bool alarmSlot READ alarmSlot WRITE setAlarmSlot NOTIFY changed FINAL)
    Q_PROPERTY(int expanded READ expanded WRITE setExpanded NOTIFY changed FINAL)
  public:
    explicit WallLayout(QObject* parent = nullptr);
    int count() const
    {
        return int(cameras_.size()) + int(alarmSlot_);
    }
    bool adaptive() const
    {
        return adaptive_;
    }
    bool alarmSlot() const
    {
        return alarmSlot_;
    }
    int expanded() const
    {
        return expanded_;
    }
    void setAdaptive(bool enabled);
    void setAlarmSlot(bool enabled);
    void setExpanded(int index);
    Q_INVOKABLE void configure(const QString& profile, const QString& layout, const QVariantList& points,
                               int minimum = 0);
    Q_INVOKABLE void observeSize(const QString& point, const QSize& size);
    Q_INVOKABLE QVariantList geometry(const QSizeF& area, qreal spacing) const;
    Q_INVOKABLE void measure(QQuickWindow* window);
    Q_INVOKABLE QVariantMap renderReport() const;
  signals:
    void changed();

  private:
    QList<double> proportions() const;
    QString settingsKey_;
    QStringList cameras_;
    QHash<QString, double> ratios_;
    bool adaptive_{}, alarmSlot_{};
    int expanded_{-1};
    struct Metrics;
    std::shared_ptr<Metrics> metrics_;
    QMetaObject::Connection renderStart_, renderEnd_;
};
} // namespace bacuri::vms::client
