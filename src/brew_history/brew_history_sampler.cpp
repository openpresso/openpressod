#include "brew_history_sampler.hpp"

#include "config/libopenpresso_config_labels.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>

#include <libopenpresso/interfaces/libopenpresso_core.hpp>

using namespace openpressod;

BrewHistorySampler::BrewHistorySampler(const libopenpresso::CorePtr& core,
                                       std::chrono::steady_clock::duration samplingInterval)
: m_pressureSensor{core->getPressureSensor(libopenpresso_config_labels::PRESSURE_SENSOR_LABEL)}
, m_weightSensor{core->getWeightSensor(libopenpresso_config_labels::WEIGHT_SENSOR_LABEL)}
, m_samplingInterval{samplingInterval}
{
}

void BrewHistorySampler::prepareSampling()
{
  m_preparation.store(Preparation::Waiting, std::memory_order_relaxed);
}

void BrewHistorySampler::stopSampling()
{
  if (!m_isRunning) {
    return;
  }

  auto expected = Preparation::Waiting;
  m_preparation.compare_exchange_strong(expected, Preparation::Cancelled, std::memory_order_release);
  m_samplingStopFlag.set_value();
  m_preparation.notify_one();
  m_sampligTask.get();

  m_isRunning = false;
  m_samplingStopFlag = {};
}

void BrewHistorySampler::setCurrentStep(size_t step)
{
  m_currentStep.store(step, std::memory_order_relaxed);
  if (step == 0) {
    auto expected = Preparation::Waiting;
    if (m_preparation.compare_exchange_strong(expected, Preparation::Ready, std::memory_order_release)) {
      m_preparation.notify_one();
    }
  }
}
