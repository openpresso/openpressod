#pragma once

#include "brew_timer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <unordered_map>

#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <libopenpresso/interfaces/pid_controller_state.hpp>
#include <libopenpresso/interfaces/pressure_sensor.hpp>
#include <libopenpresso/interfaces/temperature_sensor.hpp>
#include <libopenpresso/interfaces/weight_sensor.hpp>
#include <libopenpresso/types.hpp>

namespace openpressod
{

class OpenpressodConfig;
enum class PidSource : uint8_t;

struct PidSample {
  float p;
  float i;
  float d;
  float f;
  float sum;
};

struct MetricsSample {
  libopenpresso::millibars_t pressure;
  libopenpresso::milligrams_t weight;
  libopenpresso::milligrams_p_second_t flowRate;
  libopenpresso::millidegrees_t temperature;
  std::chrono::steady_clock::duration brewTimer;
  int64_t step;
  std::optional<PidSample> pid;
};

class MetricsSampler {
  using Clock = std::chrono::steady_clock;
  using PidStatePtr = std::shared_ptr<libopenpresso::interfaces::PidControllerState>;

public:
  using ConsumerId = uint64_t;
  using Consumer = std::function<void(const MetricsSample&)>;
  static constexpr int64_t NO_BREW_STEP = -1;

  MetricsSampler(const libopenpresso::CorePtr& core, const OpenpressodConfig& config);

  // Consumers run serially under the subscription lock. They must be brief, must not
  // change subscriptions and may only borrow the sample for the duration of the call.
  ConsumerId addConsumer(Consumer consumer);
  // No invocation of this consumer is in progress when removal returns.
  void removeConsumer(ConsumerId id) noexcept;
  Clock::duration samplingInterval() const;
  void setCurrentStep(int64_t step);

private:
  static PidStatePtr resolvePid(const libopenpresso::CorePtr& core, PidSource source);
  MetricsSample sample() const;
  void worker(const std::stop_token& stop);

private:
  libopenpresso::PressureSensorPtr m_pressure;
  libopenpresso::TemperatureSensorPtr m_temperature;
  libopenpresso::WeightSensorPtr m_weight;
  PidStatePtr m_pid;
  Clock::duration m_interval;
  BrewTimer m_brewTimer;
  std::atomic<int64_t> m_step{NO_BREW_STEP};

  std::mutex m_mutex;
  std::condition_variable_any m_changed;
  std::unordered_map<ConsumerId, Consumer> m_consumers;
  ConsumerId m_nextId = 0;
  Clock::time_point m_nextSample;
  std::jthread m_worker;
};

} // namespace openpressod
