#ifndef STATE_MANAGER_HPP
#define STATE_MANAGER_HPP

#include "flush_brew_manager.hpp"
#include "status_manager.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>

#include <libopenpresso/interfaces/brew_profiler.hpp>
#include <libopenpresso/types.hpp>
#include <openpresso_proto/machine_state.pb.h>

namespace libopenpresso::interfaces
{
class LibopenpressoCore;
class BrewProfiler;
class TemperatureController;
class WeightSensor;
} // namespace libopenpresso::interfaces

namespace openpressod
{

class BrewStartRejected : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class StateManager {
  using core_ptr_t = std::shared_ptr<libopenpresso::interfaces::LibopenpressoCore>;
  using brew_profiler_ptr_t = std::shared_ptr<libopenpresso::interfaces::BrewProfiler>;
  using temperature_controller_ptr_t = std::shared_ptr<libopenpresso::interfaces::TemperatureController>;
  using weight_sensor_ptr_t = std::shared_ptr<libopenpresso::interfaces::WeightSensor>;

public:
  StateManager(const core_ptr_t& core,
               std::unique_ptr<StatusManager>&& statusManager,
               std::optional<std::string> screenTimeoutServiceName);
  StateManager(const StateManager&) = delete;
  StateManager(StateManager&&) = delete;
  auto operator=(const StateManager&) = delete;
  auto operator=(StateManager&&) = delete;
  ~StateManager();

  bool getPowerState() const noexcept;
  void setPowerState(bool state);

  BrewStatus getBrewStatus() const noexcept;
  void startBrew();
  void startFlush();
  void stop() noexcept;
  void profilerStopReceived() noexcept;

  bool getSteamModeState() const noexcept;
  void setSteamModeState(bool state);

  void resetScales();

  void setBrewTemperature(libopenpresso::millidegrees_t temperature);
  void setSteamTemperature(libopenpresso::millidegrees_t temperature);
  void setFlushPressure(libopenpresso::millibars_t pressure);

  HeatingStatus heatingStatus() const noexcept;

  template <std::ranges::range Steps>
  void setBrewSteps(const Steps& steps)
  {
    if (m_brewProfiler->isActive()) {
      throw std::runtime_error{"Cannot set brew steps sequence while brewing"};
    }
    m_brewProfiler->setSteps({steps.begin(), steps.end()});
  }

  template <typename T>
  void setAutoStopCondition(T&& cond)
  {
    if (m_brewProfiler->isActive()) {
      throw std::runtime_error{"Cannot change auto stop condition while brewing"};
    }
    m_brewProfiler->setAutoStopCondition(std::forward<T>(cond));
  }

  template <typename T>
  libopenpresso::callback_descriptor_t registerBrewProfilerCallback(T&& callback)
  {
    return m_brewProfiler->registerStepChangeCallback(std::forward<T>(callback));
  }

  void unregisterBrewProfileCallback(libopenpresso::callback_descriptor_t descr);

  void setHeatingStatusChangeCallback(std::function<void(HeatingStatus)> callback);

private:
  bool m_power = false;
  bool m_steam = false;
  bool m_profilerStopWaiting = false;
  brew_profiler_ptr_t m_brewProfiler;
  FlushBrewManager m_flushManager;
  temperature_controller_ptr_t m_brewTemperatureController;
  temperature_controller_ptr_t m_steamController;
  weight_sensor_ptr_t m_weightSensor;
  std::unique_ptr<StatusManager> m_statusManager;
  std::optional<std::string> m_screenTimeoutServiceName;
};

} // namespace openpressod

#endif // STATE_MANAGER_HPP
