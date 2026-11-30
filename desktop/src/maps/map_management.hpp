#pragma once

#include "site/site_access.hpp"
#include <QFile>
#include <QJsonDocument>
#include <QPointer>
#include <QPointF>
#include <QSizeF>
#include <QTimer>
#include <functional>

namespace bacuri::vms::client
{
class MapManagement : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY managementChanged FINAL)
    Q_PROPERTY(QString catalog READ catalog NOTIFY managementChanged FINAL)
    Q_PROPERTY(QVariantList regions READ regions NOTIFY sourceChanged FINAL)
    Q_PROPERTY(int progress READ progress NOTIFY sourceChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QString notice READ notice NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap preview READ preview NOTIFY previewChanged FINAL)
  public:
    explicit MapManagement(QObject* parent = nullptr);
    ~MapManagement() override;
    QVariantList jobs() const
    {
        return management_.value("jobs").toList();
    }
    QString catalog() const
    {
        return management_.value("catalog_url").toString();
    }
    QVariantList regions() const
    {
        return regions_;
    }
    int progress() const
    {
        return progress_;
    }
    bool busy() const
    {
        return busy_;
    }
    QString notice() const
    {
        return notice_;
    }
    QVariantMap preview() const
    {
        return preview_;
    }
    Q_INVOKABLE void attach(QObject* site, const QString& scope);
    Q_INVOKABLE void browse(const QString& url);
    Q_INVOKABLE void importFile(const QUrl& file);
    Q_INVOKABLE void queueRegions(const QString& mode, const QStringList& ids);
    Q_INVOKABLE void controlJob(const QString& id);
    Q_INVOKABLE void addPlan(const QString& name, const QUrl& file);
    Q_INVOKABLE void place(const QString& plan, const QString& point, double x, double y);
    Q_INVOKABLE double landmarkBearing(const QPointF& origin, const QPointF& target, const QSizeF& planSize) const;
    Q_INVOKABLE void calibrate(const QVariantMap& parameters);
    Q_INVOKABLE void setNeighbor(const QString& point, const QString& direction, const QString& target);
    Q_INVOKABLE void inspectPlan(const QString& plan, const QVariantMap& definition);
    Q_INVOKABLE void discardPreview();
    Q_INVOKABLE void savePlan(const QVariantMap& choices);
  signals:
    void changed();
    void managementChanged();
    void sourceChanged();
    void previewChanged();
    void saved(QString newPlan);

  private:
    using Completion = std::function<void(const QJsonObject&)>;
    void refresh();
    bool begin();
    void finish(const QString& message = {});
    void track(QNetworkReply* reply, Completion done, bool chunk = false);
    void send(const QString& path, const QByteArray& method, const QJsonObject& body, Completion done);
    void startSource(const QJsonObject& body);
    void inspectSource();
    void sendChunk(qint64 offset);
    void enqueue(const QString& source, const QString& mode, const QStringList& ids);
    void written(const QString& newPlan = {});
    QPointer<SiteAccess> site_;
    QString scope_, source_, notice_;
    QVariantList regions_;
    QVariantMap management_, preview_;
    QJsonObject inspected_;
    QFile file_;
    QPointer<QNetworkReply> action_, listing_;
    QTimer poll_, inspect_;
    qint64 uploadSize_{};
    int progress_{-1}, retries_{};
    bool busy_{};
};
} // namespace bacuri::vms::client
