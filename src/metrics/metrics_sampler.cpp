#include "metrics_sampler.hpp"

#include "config/libopenpresso_config_labels.hpp"
#include "config/openpressod_config.hpp"

#include <atomic>
#include <cstdint>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <libopenpresso/interfaces/pid_controller_state.hpp>
#include <libopenpresso/types.hpp>

using namespace openpressod;
using namespace openpressod::libopenpresso_config_labels;

MetricsSampler::MetricsSampler(const libopenpresso::CorePtr& core, const OpenpressodConfig& config)
: m_pressure{core->getPressureSensor(PRESSURE_SENSOR_LABEL)}
, m_temperature{core->getTemperatureSensor(TEMPERATURE_SENSOR_LABEL)}
, m_weight{core->getWeightSensor(WEIGHT_SENSOR_LABEL)}
, m_pid{resolvePid(core, config.pidSource())}
, m_interval{config.metricsSamplingInterval()}
, m_worker{[this](const std::stop_token& stop) { worker(stop); }}
{
}

MetricsSampler::PidStatePtr MetricsSampler::resolvePid(const libopenpresso::CorePtr& core, PidSource source)
{
  libopenpresso::component_label_t label;
  switch (source) {
  case PidSource::None:
    return {};
  case PidSource::Brew:
    label = BREW_TEMPERATURE_CONTROLLER_LABEL;
    break;
  case PidSource::SteamPreheat:
    label = STEAM_PREHEAT_TEMPERATURE_CONTROLLER_LABEL;
    break;
  case PidSource::SteamActive:
    label = STEAM_ACTIVE_TEMPERATURE_CONTROLLER_LABEL;
    break;
  }
  auto state = std::dynamic_pointer_cast<libopenpresso::interfaces::PidControllerState>(
    core->getTemperatureController(label));
  if (!state) {
    throw std::runtime_error{std::format("Cannot obtain PID controller state for {}", label)};
  }
  return state;
}

MetricsSampler::ConsumerId MetricsSampler::addConsumer(Consumer consumer)
{
  std::scoped_lock lock(m_mutex);
  const auto id = m_nextId++;
  m_consumers.emplace(id, std::move(consumer));
  if (m_consumers.size() == 1) {
    m_nextSample = Clock::now();
    m_changed.notify_one();
  }
  return id;
}

void MetricsSampler::removeConsumer(ConsumerId id) noexcept
{
  std::scoped_lock lock(m_mutex);
  m_consumers.erase(id);
  if (m_consumers.empty()) {
    m_changed.notify_one();
  }
}

MetricsSampler::Clock::duration MetricsSampler::samplingInterval() const
{
  return m_interval;
}

void MetricsSampler::setCurrentStep(int64_t step)
{
  if (step == 0) {
    m_brewTimer.start();
  }
  else if (step == NO_BREW_STEP) {
    m_brewTimer.stop();
  }
  m_step.store(step, std::memory_order_release);
}

MetricsSample MetricsSampler::sample() const
{
  const auto step = m_step.load(std::memory_order_acquire);
  MetricsSample result{
    .pressure = m_pressure->getPressure(),
    .weight = m_weight->getWeight(),
    .flowRate = m_weight->getFlowRate(),
    .temperature = m_temperature->getTemperature(),
    .brewTimer = m_brewTimer.elapsedTime(),
    .step = step,
    .pid = std::nullopt,
  };
  if (m_pid) {
    result.pid = PidSample{
      .p = m_pid->pTerm(),
      .i = m_pid->iTerm(),
      .d = m_pid->dTerm(),
      .f = m_pid->fTerm(),
      .sum = m_pid->pidSum(),
    };
  }
  return result;
}

void MetricsSampler::worker(const std::stop_token& stop)
{
  std::unique_lock lock(m_mutex);
  while (m_changed.wait(lock, stop, [this] { return !m_consumers.empty(); })) {
    if (stop.stop_requested()) {
      return;
    }
    const auto metrics = sample();
    for (const auto& [id, consume] : m_consumers) {
      consume(metrics);
    }

    m_nextSample += m_interval;
    const auto deadline = m_nextSample;
    m_changed.wait_until(lock, stop, deadline, [this, deadline] {
      return m_consumers.empty() || m_nextSample != deadline;
    });
  }
}
