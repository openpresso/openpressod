#ifndef EVENTS_STREAM_REACTOR_HPP
#define EVENTS_STREAM_REACTOR_HPP

#include "streaming_reactor.hpp"

#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/events.pb.h>
#include <openpresso_proto/machine_state.pb.h>
#include <openpresso_proto/user_settings.pb.h>

namespace openpressod
{

class AsyncEventDispatcher;

class EventsStreamReactor final : public StreamingReactor<Event> {
public:
  explicit EventsStreamReactor(AsyncEventDispatcher* owner);

  void OnDone() override;

  void notifyChanged(PowerState powerState);
  void notifyChanged(BrewState brewState);
  void notifyChanged(SteamModeState steamModeState);
  void notifyChanged(ActiveBrewProfile brewProfile);
  void notifyChanged(UserSettings userSettings);
  void notifyChanged(BrewProgress brewProgress);
  void notifyChanged(HeaterState heaterState);
  void notifyChanged(BrewProfilesChange change);
  void notifyChanged(BrewHistoryChange change);

private:
  AsyncEventDispatcher* m_owner;
};

} // namespace openpressod

#endif // EVENTS_STREAM_REACTOR_HPP
