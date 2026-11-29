#ifndef BREW_HISTORY_SAMPLER_HPP
#define BREW_HISTORY_SAMPLER_HPP

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <utility>

#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <libopenpresso/interfaces/pressure_sensor.hpp>
#include <libopenpresso/interfaces/weight_sensor.hpp>

namespace openpressod
{

class OpenpressodConfig;

class BrewHistorySampler {
  enum class Preparation : uint8_t {
    Waiting,
    Ready,
    Cancelled,
  };

public:
  BrewHistorySampler(const libopenpresso::CorePtr& core,
                     std::chrono::steady_clock::duration samplingInterval);

  void prepareSampling();

  template <typename T>
  void startSampling(T&& callback)
  {
    auto task = [stop = m_samplingStopFlag.get_future(), callback = std::forward<T>(callback), this] {
      m_preparation.wait(Preparation::Waiting, std::memory_order_acquire);
      if (m_preparation.load(std::memory_order_acquire) != Preparation::Ready) {
        return;
      }

      auto nextSample = std::chrono::steady_clock::now();
      // NOLINTBEGIN(cppcoreguidelines-avoid-do-while)
      do {
        std::invoke(callback,
                    m_pressureSensor->getPressure(),
                    m_weightSensor->getWeight(),
                    m_weightSensor->getFlowRate(),
                    m_currentStep.load(std::memory_order_relaxed));
        nextSample += m_samplingInterval;
      } while (stop.wait_until(nextSample) == std::future_status::timeout);
      // NOLINTEND(cppcoreguidelines-avoid-do-while)
    };

    m_sampligTask = std::async(std::launch::async, std::move(task));
    m_isRunning = true;
  }
  void stopSampling();
  void setCurrentStep(size_t step);

private:
  bool m_isRunning = false;
  libopenpresso::PressureSensorPtr m_pressureSensor;
  libopenpresso::WeightSensorPtr m_weightSensor;
  std::chrono::steady_clock::duration m_samplingInterval;
  std::atomic<Preparation> m_preparation = Preparation::Waiting;
  std::atomic<size_t> m_currentStep = 0;
  std::future<void> m_sampligTask;
  std::promise<void> m_samplingStopFlag;
};

} // namespace openpressod

#endif // BREW_HISTORY_SAMPLER_HPP
