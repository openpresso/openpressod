#pragma once

#include <atomic>
#include <cstdint>
#include <list>
#include <mutex>
#include <utility>

#include <grpcpp/support/server_callback.h>
#include <grpcpp/support/status.h>

namespace openpressod
{

template <typename Message>
class StreamingReactor : public grpc::ServerWriteReactor<Message> {
  enum class State : uint8_t {
    Idle,
    Writing,
    Draining,
    Aborting,
    Finished,
  };

public:
  void OnDone() override = 0;

  void OnCancel() final
  {
    abortStream(grpc::Status::OK);
  }

  void OnWriteDone(bool ok) final
  {
    m_writes.pop_front();
    // Only the writer touches this batch. Cancellation requests a stop but
    // leaves Finish to the writer until it relinquishes ownership.
    if (ok && !m_writes.empty() && m_state.load(std::memory_order_relaxed) != State::Aborting) {
      this->StartWrite(&m_writes.front());
      return;
    }

    std::unique_lock lock(m_mutex);
    if (!ok || m_state.load(std::memory_order_relaxed) == State::Aborting) {
      finish(std::move(lock));
      return;
    }
    writeNextBatch(std::move(lock));
  }

protected:
  void pushMessage(Message message)
  {
    std::list<Message> batch;
    batch.push_back(std::move(message));
    pushMessages(std::move(batch));
  }

  // A final batch closes admission atomically with enqueueing the last messages.
  void pushMessages(std::list<Message>&& messages, bool finalBatch = false)
  {
    std::unique_lock lock(m_mutex);
    const auto state = m_state.load(std::memory_order_relaxed);
    if (state != State::Idle && state != State::Writing) {
      return;
    }
    m_incoming.splice(m_incoming.end(), std::move(messages));
    if (finalBatch) {
      m_state.store(State::Draining, std::memory_order_relaxed);
    }
    if (state == State::Idle) {
      writeNextBatch(std::move(lock));
    }
  }

  void abortStream(grpc::Status status)
  {
    std::unique_lock lock(m_mutex);
    const auto state = m_state.load(std::memory_order_relaxed);
    if (state == State::Finished || state == State::Aborting) {
      return;
    }
    m_status = std::move(status);
    if (state == State::Idle) {
      finish(std::move(lock));
      return;
    }
    m_state.store(State::Aborting, std::memory_order_relaxed);
  }

private:
  void writeNextBatch(std::unique_lock<std::mutex> lock)
  {
    if (m_incoming.empty()) {
      if (m_state.load(std::memory_order_relaxed) == State::Draining) {
        finish(std::move(lock));
      }
      else {
        m_state.store(State::Idle, std::memory_order_relaxed);
      }
      return;
    }
    m_writes.splice(m_writes.end(), m_incoming);
    if (m_state.load(std::memory_order_relaxed) == State::Idle) {
      m_state.store(State::Writing, std::memory_order_relaxed);
    }
    lock.unlock();
    this->StartWrite(&m_writes.front());
  }

  void finish(std::unique_lock<std::mutex> lock)
  {
    m_state.store(State::Finished, std::memory_order_relaxed);
    lock.unlock();
    m_writes.clear();
    m_incoming.clear();
    this->Finish(m_status);
  }

private:
  std::mutex m_mutex;
  std::list<Message> m_incoming;
  std::list<Message> m_writes;
  // The mutex publishes queue and status changes. The lock-free check only tests for cancellation.
  std::atomic<State> m_state{State::Idle};
  grpc::Status m_status;
};

} // namespace openpressod
