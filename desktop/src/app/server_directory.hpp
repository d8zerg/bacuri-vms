#pragma once

#include <QDBusConnection>
#include <QQmlEngine>
#include <QTimer>
#include <QVariantList>
#include <QUrl>

namespace bacuri::vms::client
{
class ServerDirectory final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantList servers READ servers NOTIFY changed FINAL)
  public:
    explicit ServerDirectory(QObject* parent = nullptr);
    ~ServerDirectory() override;
    QVariantList servers() const;
    void remember(const QString& origin);
    Q_INVOKABLE bool validAddress(const QString& address) const
    {
        return !origin(address).isEmpty();
    }
    static QUrl origin(const QString& text);
  signals:
    void changed();
  private slots:
    void browse();
    void restart();
    void found(int interface, int protocol, QString name, QString type, QString domain, uint flags);
    void removed(int interface, int protocol, QString name, QString type, QString domain, uint flags);

  private:
    struct Entry {
        quint64 generation;
        QString address, name;
    };
    QDBusConnection bus_ = QDBusConnection::systemBus();
    QTimer retry_;
    quint64 generation_{};
    quint64 nextRecord_{};
    QString path_;
    QHash<QString, Entry> records_;
    QVariantMap known_;
    QString preferred_;
};
} // namespace bacuri::vms::client
