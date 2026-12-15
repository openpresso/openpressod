#pragma once

#include "service/streaming_reactor.hpp"

#include <gmock/gmock.h>
#include <grpcpp/support/server_callback.h>
#include <gtest/gtest.h>

namespace openpressod::test
{

class TestStream final : public StreamingReactor<int> {
public:
  using StreamingReactor::abortStream;
  using StreamingReactor::pushMessage;
  using StreamingReactor::pushMessages;
  void OnDone() override
  {
  }
};

// The test drives completions explicitly so the in-flight message stays borrowed.
class TestWriter : public grpc::ServerCallbackWriter<int> {
public:
  using ServerCallbackWriter::BindReactor;
  MOCK_METHOD(void, Finish, (grpc::Status), (override));
  MOCK_METHOD(void, SendInitialMetadata, (), (override));
  MOCK_METHOD(void, WriteAndFinish, (const int*, grpc::WriteOptions, grpc::Status), (override));
  MOCK_METHOD(grpc::internal::ServerReactor*, reactor, (), (override));
  MOCK_METHOD(grpc_call*, call, (), (override));
  MOCK_METHOD(void, CallOnDone, (), (override));

  void Write(const int* message, grpc::WriteOptions) override
  {
    EXPECT_EQ(nullptr, m_pending);
    m_pending = message;
  }

  const int* m_pending = nullptr;
};

class StreamingReactorTest : public testing::Test {
protected:
  void SetUp() override
  {
    m_writer.BindReactor(&m_stream);
  }

  void complete(int expected, bool ok = true)
  {
    ASSERT_NE(nullptr, m_writer.m_pending);
    EXPECT_EQ(expected, *m_writer.m_pending);
    m_writer.m_pending = nullptr;
    m_stream.OnWriteDone(ok);
  }

  TestStream m_stream;
  testing::StrictMock<TestWriter> m_writer;
};

} // namespace openpressod::test
