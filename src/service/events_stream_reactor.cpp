#include "events_stream_reactor.hpp"

#include "async_events_dispatcher/async_events_dispatcher.hpp"

#include <utility>

#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/events.pb.h>
#include <openpresso_proto/machine_state.pb.h>
#include <openpresso_proto/user_settings.pb.h>

using namespace openpressod;

EventsStreamReactor::EventsStreamReactor(AsyncEventDispatcher* owner)
: m_owner{owner}
{
}

void EventsStreamReactor::OnDone()
{
  m_owner->releaseEventsStreamReactor(this);
}

void EventsStreamReactor::notifyChanged(PowerState powerState)
{
  Event event;
  *event.mutable_powerstate() = std::move(powerState);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewState brewState)
{
  Event event;
  *event.mutable_brewstate() = std::move(brewState);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(SteamModeState steamModeState)
{
  Event event;
  *event.mutable_steammodestate() = std::move(steamModeState);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(ActiveBrewProfile brewProfile)
{
  Event event;
  *event.mutable_brewprofile() = std::move(brewProfile);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(UserSettings userSettings)
{
  Event event;
  *event.mutable_usersettings() = std::move(userSettings);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewProgress brewProgress)
{
  Event event;
  *event.mutable_brewprogress() = std::move(brewProgress);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(HeaterState heaterState)
{
  Event event;
  *event.mutable_heaterstate() = std::move(heaterState);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewProfilesChange change)
{
  Event event;
  *event.mutable_persistentprofileschanged() = std::move(change);
  pushMessage(std::move(event));
}

void EventsStreamReactor::notifyChanged(BrewHistoryChange change)
{
  Event event;
  *event.mutable_brewhistorychanged() = std::move(change);
  pushMessage(std::move(event));
}
