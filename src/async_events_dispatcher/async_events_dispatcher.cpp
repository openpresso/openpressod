#include "async_events_dispatcher.hpp"

#include "brew_history/brew_history_manager.hpp"
#include "database/brew_history/async_repository.hpp"
#include "database/brew_profiles/async_repository.hpp"
#include "database/state_versioning.hpp"
#include "metrics/metrics_sampler.hpp"
#include "service/events_stream_reactor.hpp"
#include "state_manager/brew_profile_manager.hpp"
#include "state_manager/state_manager.hpp"
#include "state_manager/user_settings_manager.hpp"
#include "utils/lambda_overload.hpp"

#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <variant>

#include <boost/scope/scope_fail.hpp>
#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/machine_state.pb.h>
#include <spdlog/spdlog.h>
#include <sqlite_orm/sqlite_orm.h>

using namespace openpressod;

AsyncEventDispatcher::AsyncEventDispatcher(
  std::unique_ptr<StateManager> stateManager,
  std::unique_ptr<BrewProfileManager> brewProfileManager,
  std::unique_ptr<UserSettingsManager> userSettingsManager,
  std::shared_ptr<MetricsSampler> sampler,
  std::shared_ptr<BrewHistoryManager> brewHistoryManager,
  std::shared_ptr<db::brew_profiles::AsyncBrewProfilesRepository> profilesRepository,
  std::shared_ptr<db::brew_history::AsyncBrewHistoryRepository> historyRepository)
: m_stateManager{std::move(stateManager)}
, m_brewProfileManager{std::move(brewProfileManager)}
, m_userSettings{std::move(userSettingsManager)}
, m_brewHistoryManager{std::move(brewHistoryManager)}
, m_sampler{std::move(sampler)}
, m_profilesRepository{std::move(profilesRepository)}
, m_historyRepository{std::move(historyRepository)}
{
  m_stateManager->registerBrewProfilerCallback([this](auto cbData) { brewCallback(cbData); });
  m_stateManager->setHeatingStatusChangeCallback([this](auto status) {
    m_executor.executeDiscardResult(&AsyncEventDispatcher::notifyHeatingStatusChange, this, status);
  });
  registerGenerationCallbacks();
  spdlog::debug("Events dispatcher created");
}

AsyncEventDispatcher::~AsyncEventDispatcher()
{
  unregisterGenerationCallbacks();
  m_executor.executeWithFuture(&AsyncEventDispatcher::doSetPowerState, this, false).get();
}

void AsyncEventDispatcher::registerGenerationCallbacks()
{
  boost::scope::scope_fail cleanup{[this] { unregisterGenerationCallbacks(); }};
  auto profiles = m_profilesRepository->setGenerationChangeCallback([this](db::Generation gen) {
    m_executor.executeDiscardResult(&AsyncEventDispatcher::doNotifyProfilesDatabaseChange, this, gen);
  });
  auto history = m_historyRepository->setGenerationChangeCallback([this](db::Generation gen) {
    m_executor.executeDiscardResult(&AsyncEventDispatcher::doNotifyHistoryDatabaseChange, this, gen);
  });

  profiles.get();
  history.get();
}

void AsyncEventDispatcher::unregisterGenerationCallbacks()
{
  auto profiles = m_profilesRepository->setGenerationChangeCallback({});
  auto history = m_historyRepository->setGenerationChangeCallback({});
  profiles.get();
  history.get();
}

void AsyncEventDispatcher::togglePowerState()
{
  m_executor.executeDiscardResult([this] { doSetPowerState(!m_stateManager->getPowerState()); });
}

void AsyncEventDispatcher::setPowerState(bool state)
{
  m_executor.executeDiscardResult(&AsyncEventDispatcher::doSetPowerState, this, state);
}

void AsyncEventDispatcher::toggleBrew()
{
  m_executor.executeDiscardResult([this] {
    if (m_stateManager->getBrewStatus() != BrewStatus::BrewStatus_DISABLED) {
      doStop();
    }
    else {
      doStartBrew();
    }
  });
}

void AsyncEventDispatcher::startBrew()
{
  m_executor.executeDiscardResult(&AsyncEventDispatcher::doStartBrew, this);
}

void AsyncEventDispatcher::stopBrew()
{
  m_executor.executeDiscardResult(&AsyncEventDispatcher::doStop, this);
}

void AsyncEventDispatcher::toggleSteamModeState()
{
  m_executor.executeDiscardResult([this] {
    doSetSteamModeState(!m_stateManager->getSteamModeState());
  });
}

void AsyncEventDispatcher::setSteamModeState(bool state)
{
  m_executor.executeDiscardResult(&AsyncEventDispatcher::doSetSteamModeState, this, state);
}

void AsyncEventDispatcher::addEventsStreamReactor(std::unique_ptr<EventsStreamReactor> reactor)
{
  m_executor.executeDiscardResult([this, reactor = std::move(reactor)] mutable {
    sendInitialState(reactor);
    m_eventsSinks.push_back(std::move(reactor));
  });
}

void AsyncEventDispatcher::doSetPowerState(bool state)
{
  if (state == m_stateManager->getPowerState()) {
    return;
  }
  if (!state) {
    doStop();
  }
  m_stateManager->setPowerState(state);
  PowerState stateChange;
  stateChange.set_value(state);
  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(stateChange);
  }
}

void AsyncEventDispatcher::doStartBrew()
{
  m_stateManager->startBrew();
  m_brewId = m_brewHistoryManager->startBrew(m_brewProfileManager->getProfile());

  BrewState stateChange;
  stateChange.set_status(BrewStatus::BrewStatus_Brewing);
  stateChange.set_brewid(m_brewId.value());

  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(stateChange);
  }
}

void AsyncEventDispatcher::doStartFlush()
{
  m_stateManager->startFlush();
  m_brewId.reset();

  BrewState stateChange;
  stateChange.set_status(BrewStatus::BrewStatus_Flushing);

  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(stateChange);
  }
}

void AsyncEventDispatcher::doStop()
{
  auto status = m_stateManager->getBrewStatus();
  if (status == BrewStatus::BrewStatus_DISABLED) {
    return;
  }

  m_stateManager->stop();

  if (status == BrewStatus::BrewStatus_Flushing) {
    BrewState state;
    state.set_status(BrewStatus::BrewStatus_DISABLED);
    for (auto&& sink : m_eventsSinks) {
      sink->notifyChanged(state);
    }
  }
}

void AsyncEventDispatcher::profilerStopCallback()
{
  m_stateManager->profilerStopReceived();

  if (m_stateManager->getBrewStatus() == BrewStatus::BrewStatus_Brewing) {
    m_stateManager->stop();
  }

  BrewState state;
  state.set_status(BrewStatus::BrewStatus_DISABLED);
  state.set_brewid(m_brewId.value());
  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(state);
  }

  m_brewHistoryManager->stopBrew();
}

void AsyncEventDispatcher::notifyHeatingStatusChange(HeatingStatus status)
{
  HeaterState state;
  state.set_value(status);
  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(state);
  }
}

void AsyncEventDispatcher::doSetSteamModeState(bool state)
{
  m_stateManager->setSteamModeState(state);
  SteamModeState stateChange;
  stateChange.set_isactive(state);
  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(stateChange);
  }
}

ActiveBrewProfile AsyncEventDispatcher::activeBrewProfile() const
{
  const auto& profile = m_brewProfileManager->getProfile();
  ActiveBrewProfile active;
  try {
    *active.mutable_persistent() = m_profilesRepository->find(profile).get();
  }
  catch (const std::system_error& error) {
    if (error.code() != sqlite_orm::make_error_code(sqlite_orm::orm_error_code::not_found)) {
      spdlog::warn("Failed to match the active brew profile: {}", error.what());
    }
    active.mutable_profile()->CopyFrom(profile);
  }
  return active;
}

void AsyncEventDispatcher::publishActiveBrewProfile(bool force)
{
  const auto active = activeBrewProfile();
  const auto id = active.has_persistent() ? std::optional{active.persistent().id()} : std::nullopt;
  if (std::exchange(m_reportedProfileId, id) != id || force) {
    for (auto&& sink : m_eventsSinks) {
      sink->notifyChanged(active);
    }
  }
}

void AsyncEventDispatcher::sendInitialState(const std::unique_ptr<EventsStreamReactor>& sink)
{
  {
    PowerState state;
    state.set_value(m_stateManager->getPowerState());
    sink->notifyChanged(state);
  }

  {
    BrewState state;
    state.set_status(m_stateManager->getBrewStatus());
    if (m_brewId.has_value()) {
      state.set_brewid(m_brewId.value());
    }
    sink->notifyChanged(state);
  }

  {
    SteamModeState state;
    state.set_isactive(m_stateManager->getSteamModeState());
    sink->notifyChanged(state);
  }

  {
    HeaterState state;
    state.set_value(m_stateManager->heatingStatus());
    sink->notifyChanged(state);
  }

  sink->notifyChanged(activeBrewProfile());
  sink->notifyChanged(m_userSettings->getSettings());

  {
    BrewProfilesChange change;
    change.set_generation(m_profilesGeneration);
    sink->notifyChanged(std::move(change));
  }

  {
    BrewHistoryChange change;
    change.set_generation(m_historyGeneration);
    sink->notifyChanged(std::move(change));
  }
}

void AsyncEventDispatcher::doNotifyBrewStepChange(step_index_t step)
{
  spdlog::debug("Proceed to brew step {}", step);

  BrewProgress progress;
  progress.set_brewstepindex(step);
  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(progress);
  }
}

void AsyncEventDispatcher::releaseEventsStreamReactor(const EventsStreamReactor* reactor)
{
  m_executor.executeDiscardResult([this, reactor] {
    auto comparator = [reactor](const auto& sink) { return sink.get() == reactor; };
    if (m_eventsSinks.remove_if(comparator) != 0) {
      spdlog::debug("Events stream released");
    }
  });
}

void AsyncEventDispatcher::brewCallback(std::variant<step_index_t, stopped_flag_t> step)
{
  auto visitor = overload{
    [this](step_index_t step) {
      m_sampler->setCurrentStep(static_cast<int64_t>(step));
      m_executor.executeDiscardResult(&AsyncEventDispatcher::doNotifyBrewStepChange, this, step);
    },
    [this](stopped_flag_t) {
      m_sampler->setCurrentStep(MetricsSampler::NO_BREW_STEP);
      m_executor.executeDiscardResult(&AsyncEventDispatcher::profilerStopCallback, this);
    },
  };

  std::visit(visitor, step);
}

void AsyncEventDispatcher::doNotifyProfilesDatabaseChange(db::Generation gen)
{
  m_profilesGeneration = gen;
  BrewProfilesChange change;
  change.set_generation(m_profilesGeneration);

  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(change);
  }
  publishActiveBrewProfile(false);
}

void AsyncEventDispatcher::doNotifyHistoryDatabaseChange(db::Generation gen)
{
  m_historyGeneration = gen;
  BrewHistoryChange change;
  change.set_generation(m_historyGeneration);

  for (auto&& sink : m_eventsSinks) {
    sink->notifyChanged(change);
  }
}
