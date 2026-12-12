#include "streaming_reactor_test.hpp"

#include <array>
#include <thread>

namespace openpressod::test
{

TEST_F(StreamingReactorTest, RestartsFromIdleAndDrainsBatchesBeforeFinishing)
{
  m_stream.pushMessage(1);
  complete(1);
  EXPECT_EQ(nullptr, m_writer.m_pending);
  m_stream.pushMessages({2, 3});
  m_stream.pushMessage(4);
  complete(2);
  m_stream.pushMessages({5, 6}, true);
  m_stream.pushMessage(7);
  complete(3);
  complete(4);
  complete(5);
  EXPECT_CALL(m_writer, Finish(testing::_)).WillOnce([](grpc::Status status) {
    EXPECT_TRUE(status.ok());
  });
  complete(6);
  EXPECT_EQ(nullptr, m_writer.m_pending);
  m_stream.OnCancel();
}

TEST_F(StreamingReactorTest, ConcurrentProducersPreservePerProducerOrder)
{
  m_stream.pushMessage(-1);
  const auto send = [this](int offset) {
    for (int i = 0; i < 100; ++i) {
      m_stream.pushMessage(offset + i);
    }
  };
  std::jthread first(send, 0);
  std::jthread second(send, 100);
  first.join();
  second.join();
  m_stream.pushMessages({200}, true);
  complete(-1);
  std::array<int, 2> next{0, 100};
  for (int i = 0; i < 200; ++i) {
    ASSERT_NE(nullptr, m_writer.m_pending);
    const auto producer = *m_writer.m_pending < 100 ? 0U : 1U;
    complete(next[producer]++);
  }
  EXPECT_EQ(100, next[0]);
  EXPECT_EQ(200, next[1]);
  EXPECT_CALL(m_writer, Finish(testing::_));
  complete(200);
}

TEST_F(StreamingReactorTest, CancellationDefersFinishAndDiscardsBothQueues)
{
  m_stream.pushMessages({1, 2});
  m_stream.pushMessage(3);
  m_stream.OnCancel();
  m_stream.pushMessage(4);
  EXPECT_CALL(m_writer, Finish(testing::_));
  complete(1);
  EXPECT_EQ(nullptr, m_writer.m_pending);
}

TEST_F(StreamingReactorTest, FailedWriteFinishesOnceAndRejectsLateMessages)
{
  m_stream.pushMessages({1, 2});
  EXPECT_CALL(m_writer, Finish(testing::_));
  complete(1, false);
  m_stream.OnCancel();
  m_stream.pushMessage(3);
  EXPECT_EQ(nullptr, m_writer.m_pending);
}

TEST_F(StreamingReactorTest, IdleErrorFinishesImmediately)
{
  EXPECT_CALL(m_writer, Finish(testing::_)).WillOnce([](grpc::Status status) {
    EXPECT_EQ(grpc::StatusCode::NOT_FOUND, status.error_code());
  });
  m_stream.abortStream({grpc::StatusCode::NOT_FOUND, "missing"});
  m_stream.pushMessage(1);
  EXPECT_EQ(nullptr, m_writer.m_pending);
}

} // namespace openpressod::test
