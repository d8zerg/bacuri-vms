#include "site/pending_reply.hpp"

#include <gtest/gtest.h>

namespace bacuri::vms::client
{
namespace
{
class TestReply final : public QNetworkReply
{
  public:
    void complete()
    {
        emit finished();
    }

    void abort() override
    {
        aborted = true;
        complete();
    }

    bool aborted{};

  private:
    qint64 readData(char*, qint64) override
    {
        return -1;
    }
};

TEST(PendingReply, ReplacementDiscardsBothSynchronousAbortAndLateCompletion)
{
    QObject receiver;
    TestReply first, second;
    PendingReply request;
    int delivered{};
    request.track(&first, &receiver, [&](QNetworkReply*) { ADD_FAILURE(); });
    request.track(&second, &receiver, [&](QNetworkReply* reply) {
        EXPECT_EQ(reply, &second);
        ++delivered;
    });
    EXPECT_TRUE(first.aborted);
    first.complete();
    EXPECT_TRUE(request.active());
    second.complete();
    EXPECT_FALSE(request.active());
    EXPECT_EQ(delivered, 1);
}

TEST(PendingReply, CompletionCanStartTheNextRequest)
{
    QObject receiver;
    TestReply first, next;
    PendingReply request;
    request.track(&first, &receiver, [&](QNetworkReply*) {
        EXPECT_FALSE(request.active());
        request.track(&next, &receiver, [](QNetworkReply*) {});
    });
    first.complete();
    EXPECT_TRUE(request.active());
    EXPECT_FALSE(first.aborted);
    request.cancel();
    EXPECT_TRUE(next.aborted);
}

TEST(PendingReply, DestructionAbortsWithoutCallingTheHandler)
{
    QObject receiver;
    TestReply reply;
    {
        PendingReply request;
        request.track(&reply, &receiver, [](QNetworkReply*) { ADD_FAILURE(); });
    }
    EXPECT_TRUE(reply.aborted);
    reply.complete();
}
} // namespace
} // namespace bacuri::vms::client
