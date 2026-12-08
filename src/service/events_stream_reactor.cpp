#include "events_stream_reactor.hpp"

#include "async_events_dispatcher/async_events_dispatcher.hpp"

#include <atomic>
#include <list>
#include <mutex>
#include <utility>

#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/events.pb.h>
#include <openpresso_proto/machine_state.pb.h>
#include <openpresso_proto/user_settings.pb.h>

using namespace openpressod;

EventsStreamReactor::EventsStreamReactor(AsyncEventDispatcher* owner)
: m_owner{owner}
, m_worker{&EventsStreamReactor::worker, this}
{
}

void EventsStreamReactor::OnWriteDone(bool ok)
{
  m_writeStatus.store(ok ? WriteStatus::Idle : WriteStatus::Failed, std::memory_order_release);
  m_writeStatus.notify_one();
}

void EventsStreamReactor::OnCancel()
{
  {
    std::scoped_lock lock(m_queueLock);
    m_cancelled = true;
  }
  m_queueCv.notify_one();
}

void EventsStreamReactor::OnDone()
{
  m_worker.join();
  m_owner->releaseEventsStreamReactor(this);
}

void EventsStreamReactor::notifyChanged(PowerState powerState)
{
  Event event;
  *event.mutable_powerstate() = std::move(powerState);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewState brewState)
{
  Event event;
  *event.mutable_brewstate() = std::move(brewState);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(SteamModeState steamModeState)
{
  Event event;
  *event.mutable_steammodestate() = std::move(steamModeState);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(ActiveBrewProfile brewProfile)
{
  Event event;
  *event.mutable_brewprofile() = std::move(brewProfile);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(UserSettings userSettings)
{
  Event event;
  *event.mutable_usersettings() = std::move(userSettings);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewProgress brewProgress)
{
  Event event;
  *event.mutable_brewprogress() = std::move(brewProgress);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(HeaterState heaterState)
{
  Event event;
  *event.mutable_heaterstate() = std::move(heaterState);
  pushEvent(std::move(event));
}

void EventsStreamReactor::notifyChanged(Event event)
{
  pushEvent(std::move(event));
}

void EventsStreamReactor::pushEvent(Event&& event)
{
  {
    std::scoped_lock lock(m_queueLock);
    m_eventsQueue.push_back(std::move(event));
  }

  m_queueCv.notify_one();
}

void EventsStreamReactor::worker()
{
  std::list<Event> queue;
  while (true) {
    if (queue.empty()) {
      std::unique_lock lock(m_queueLock);
      m_queueCv.wait(lock, [this] { return m_cancelled || !m_eventsQueue.empty(); });
      if (m_cancelled) {
        break;
      }
      queue.splice(queue.begin(), m_eventsQueue);
    }

    m_writeStatus.store(WriteStatus::InProgress, std::memory_order_relaxed);
    StartWrite(&queue.front());

    m_writeStatus.wait(WriteStatus::InProgress, std::memory_order_acquire);
    if (m_writeStatus.load(std::memory_order_relaxed) == WriteStatus::Failed) {
      break;
    }
    queue.pop_front();
  }

  Finish(grpc::Status::OK);
}
