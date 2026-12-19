#include "state_manager.hpp"

#include "config/libopenpresso_config_labels.hpp"
#include "state_manager/status_manager.hpp"
#include "utils/systemd_control.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <libopenpresso/interfaces/brew_profiler.hpp>      // IWYU pragma: keep
#include <libopenpresso/interfaces/controller_base.hpp>    // IWYU pragma: keep
#include <libopenpresso/interfaces/libopenpresso_core.hpp> // IWYU pragma: keep
#include <libopenpresso/interfaces/logical_input.hpp>      // IWYU pragma: keep
#include <libopenpresso/types.hpp>
#include <openpresso_proto/machine_state.pb.h>
#include <spdlog/spdlog.h>

using namespace openpressod;

StateManager::StateManager(const core_ptr_t& core,
                           std::unique_ptr<StatusManager>&& statusManager,
                           std::optional<std::string> screenTimeoutServiceName)
: m_steam{core->getLogicalInput(libopenpresso_config_labels::STEAM_BUTTON_LABEL)->getState()}
, m_brewProfiler{core->getBrewProfiler(libopenpresso_config_labels::BREW_PROFILER_LABEL)}
, m_flushManager{core}
, m_brewTemperatureController{
    core->getTemperatureController(libopenpresso_config_labels::BREW_TEMPERATURE_CONTROLLER_LABEL),
  }
, m_steamController{core->getTemperatureController(libopenpresso_config_labels::STEAM_CONTROLLER_LABEL)}
, m_weightSensor{core->getWeightSensor(libopenpresso_config_labels::WEIGHT_SENSOR_LABEL)}
, m_statusManager{std::move(statusManager)}
{
  spdlog::debug("State manager created");
  if (screenTimeoutServiceName && setSystemdServiceState(*screenTimeoutServiceName, true)) {
    m_screenTimeoutServiceName = std::move(screenTimeoutServiceName);
  }
}

StateManager::~StateManager()
{
  if (m_screenTimeoutServiceName) {
    setSystemdServiceState(*m_screenTimeoutServiceName, false);
  }
}

bool StateManager::getPowerState() const noexcept
{
  return m_power;
}

void StateManager::setPowerState(bool state)
{
  if (m_power == state) {
    spdlog::warn("Power is already {}", m_steam ? "ON" : "OFF");
    return;
  }

  spdlog::debug("Power state change from {} to: {}", m_power ? "ON" : "OFF", state ? "ON" : "OFF");

  if (m_power) {
    m_brewProfiler->deactivate();
    m_flushManager.deactivate();
    m_steamController->deactivate();
    m_brewTemperatureController->deactivate();
    m_statusManager->disable();
  }
  else if (m_steam) {
    m_steamController->activate();
    m_statusManager->indicateSteamState(m_steamController->getTargetTemperature());
  }
  else {
    m_brewTemperatureController->activate();
    m_statusManager->indicateBrewState(m_brewTemperatureController->getTargetTemperature());
  }

  m_power = state;
  if (m_screenTimeoutServiceName) {
    setSystemdServiceState(*m_screenTimeoutServiceName, !state);
  }
}

BrewStatus StateManager::getBrewStatus() const noexcept
{
  if (m_flushManager.isActive()) {
    return BrewStatus::BrewStatus_Flushing;
  }
  return m_brewProfiler->isActive() || m_profilerStopWaiting ? BrewStatus::BrewStatus_Brewing
                                                             : BrewStatus::BrewStatus_DISABLED;
}

void StateManager::startBrew()
{
  if (getBrewStatus() != BrewStatus::BrewStatus_DISABLED) {
    throw BrewStartRejected{"Brew process is already running"};
  }

  spdlog::debug("Starting brew process");

  if (!m_power) {
    throw BrewStartRejected{"Cannot start brew while power is off"};
  }

  if (m_steam) {
    throw BrewStartRejected{"Cannot start brew in steam mode"};
  }

  m_brewProfiler->activate();
  m_profilerStopWaiting = true;

  spdlog::debug("Brew process started");
}

void StateManager::startFlush()
{
  if (getBrewStatus() != BrewStatus::BrewStatus_DISABLED) {
    throw BrewStartRejected{"Brew process is already running"};
  }

  spdlog::debug("Starting brew process");

  if (!m_power) {
    throw BrewStartRejected{"Cannot start flush while power is off"};
  }

  if (m_steam) {
    throw BrewStartRejected{"Cannot start flush in steam mode"};
  }

  m_flushManager.activate();

  spdlog::debug("Brew process started");
}

void StateManager::stop() noexcept
{
  if (!m_brewProfiler->isActive() && !m_flushManager.isActive()) {
    spdlog::warn("Brew process is already stopped");
    return;
  }

  spdlog::debug("Stopping brew process");

  m_brewProfiler->deactivate();
  m_flushManager.deactivate();

  spdlog::debug("Brew process stopped");
}

void StateManager::setBrewTemperature(libopenpresso::millidegrees_t temperature)
{
  m_brewTemperatureController->setTargetTemperature(temperature);
  if (!m_steam && m_power) {
    m_statusManager->indicateBrewState(temperature);
  }
  spdlog::debug("Brew temperature changed, new value: {}", temperature);
}

void StateManager::setSteamTemperature(libopenpresso::millidegrees_t temperature)
{
  m_steamController->setTargetTemperature(temperature);
  if (m_steam && m_power) {
    m_statusManager->indicateSteamState(temperature);
  }
  spdlog::debug("Steam temperature changed, new value: {}", temperature);
}

bool StateManager::getSteamModeState() const noexcept
{
  spdlog::debug("Steam mode state requsted, state: {}", m_steam ? "ON" : "OFF");
  return m_steam;
}

void StateManager::setSteamModeState(bool state)
{
  if (m_steam == state) {
    spdlog::warn("Steam mode is already {}", m_steam ? "ON" : "OFF");
    return;
  }

  spdlog::debug("Steam mode state change from {} to: {}", m_steam ? "ON" : "OFF", state ? "ON" : "OFF");

  if (getBrewStatus() != BrewStatus::BrewStatus_DISABLED) {
    throw std::runtime_error{"Cannot switch to steam mode while brewing"};
  }

  if (m_power) {
    if (m_steam) {
      m_steamController->deactivate();
      m_brewTemperatureController->activate();
      m_statusManager->indicateBrewState(m_brewTemperatureController->getTargetTemperature());
    }
    else {
      m_brewTemperatureController->deactivate();
      m_steamController->activate();
      m_statusManager->indicateSteamState(m_steamController->getTargetTemperature());
    }
  }

  m_steam = state;
}

void StateManager::resetScales()
{
  if (getBrewStatus() == BrewStatus::BrewStatus_Brewing) {
    throw std::runtime_error{"Cannot reset scale while brewing"};
  }
  m_weightSensor->tare();
}

void StateManager::unregisterBrewProfileCallback(libopenpresso::callback_descriptor_t descr)
{
  m_brewProfiler->unregisterStepChangeCallback(descr);
}

HeatingStatus StateManager::heatingStatus() const noexcept
{
  return m_statusManager->getCurrentStatus();
}

void StateManager::setHeatingStatusChangeCallback(std::function<void(HeatingStatus)> callback)
{
  m_statusManager->setCallback(std::move(callback));
}

void StateManager::setFlushPressure(libopenpresso::millibars_t pressure)
{
  m_flushManager.setPressure(pressure);
}

void StateManager::profilerStopReceived() noexcept
{
  m_profilerStopWaiting = false;
}
