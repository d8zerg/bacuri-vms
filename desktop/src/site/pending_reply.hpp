#pragma once

#include <QNetworkReply>
#include <QPointer>
#include <concepts>
#include <utility>

namespace bacuri::vms::client
{
// Own one asynchronous request on the receiver's thread. Release the slot before
// delivery so that the handler may start the next request or destroy the owner.
class PendingReply final
{
  public:
    PendingReply() = default;
    Q_DISABLE_COPY_MOVE(PendingReply)
    ~PendingReply()
    {
        cancel();
    }

    bool active() const
    {
        return !reply_.isNull();
    }

    void cancel()
    {
        QObject::disconnect(delivery_);
        if (auto previous = std::exchange(reply_, {}))
            previous->abort();
    }

    template <std::invocable<QNetworkReply*> Handler>
    void track(QNetworkReply* reply, QObject* receiver, Handler handler)
    {
        Q_ASSERT(reply);
        cancel();
        reply_ = reply;
        QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        delivery_ = QObject::connect(reply, &QNetworkReply::finished, receiver,
                                     [this, reply, handler = std::move(handler)]() mutable {
                                         if (reply_ != reply)
                                             return;
                                         reply_.clear();
                                         handler(reply);
                                     });
    }

  private:
    QPointer<QNetworkReply> reply_;
    QMetaObject::Connection delivery_;
};
} // namespace bacuri::vms::client
