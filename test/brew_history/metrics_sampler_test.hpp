#pragma once

#include "config/libopenpresso_config_labels.hpp"
#include "config/openpressod_config.hpp"
#include "libopenpresso_core_mock.hpp"
#include "metrics/metrics_sampler.hpp"
#include "pressure_sensor_mock.hpp"
#include "temperature_controller_mock.hpp"
#include "temperature_sensor_mock.hpp"
#include "weight_sensor_mock.hpp"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace openpressod::test
{

using namespace std::chrono_literals;
using testing::Return;
using testing::StrictMock;

class MockPidController
: public MockTemperatureController
, public libopenpresso::interfaces::PidControllerState {
public:
  MOCK_METHOD(float, pTerm, (), (const, override));
  MOCK_METHOD(float, iTerm, (), (const, override));
  MOCK_METHOD(float, dTerm, (), (const, override));
  MOCK_METHOD(float, fTerm, (), (const, override));
  MOCK_METHOD(float, pidSum, (), (const, override));
};

class MetricsSamplerTest : public testing::Test {
protected:
  void SetUp() override
  {
    using namespace libopenpresso_config_labels;
    EXPECT_CALL(*m_core, getPressureSensor(PRESSURE_SENSOR_LABEL)).WillOnce(Return(m_pressure));
    EXPECT_CALL(*m_core, getTemperatureSensor(TEMPERATURE_SENSOR_LABEL)).WillOnce(Return(m_temperature));
    EXPECT_CALL(*m_core, getWeightSensor(WEIGHT_SENSOR_LABEL)).WillOnce(Return(m_weight));
    EXPECT_CALL(*m_pressure, getPressure()).WillRepeatedly(Return(8'500));
    EXPECT_CALL(*m_temperature, getTemperature()).WillRepeatedly(Return(93'000));
    EXPECT_CALL(*m_weight, getWeight()).WillRepeatedly(Return(-200));
    EXPECT_CALL(*m_weight, getFlowRate()).WillRepeatedly(Return(-300));
  }

  void create(const std::string& interval = "01:00:00", const std::string& source = "None")
  {
    m_sampler = std::make_unique<MetricsSampler>(
      m_core,
      OpenpressodConfig::fromString("[global]\nmetrics_sampling_interval = " + interval +
                                    "\npid_source = '" + source + "'"));
  }

  MetricsSampler::ConsumerId subscribe()
  {
    return m_sampler->addConsumer([this](const MetricsSample& sample) {
      std::scoped_lock lock(m_mutex);
      m_samples.push_back(sample);
      m_times.push_back(std::chrono::steady_clock::now());
      m_sampled.notify_one();
    });
  }

  bool waitFor(size_t count, std::chrono::milliseconds timeout = 2s)
  {
    std::unique_lock lock(m_mutex);
    return m_sampled.wait_for(lock, timeout, [&] { return m_samples.size() >= count; });
  }

  std::shared_ptr<StrictMock<MockLibopenpressoCore>> m_core =
    std::make_shared<StrictMock<MockLibopenpressoCore>>();
  std::shared_ptr<StrictMock<MockPressureSensor>> m_pressure =
    std::make_shared<StrictMock<MockPressureSensor>>();
  std::shared_ptr<StrictMock<MockTemperatureSensor>> m_temperature =
    std::make_shared<StrictMock<MockTemperatureSensor>>();
  std::shared_ptr<StrictMock<MockWeightSensor>> m_weight =
    std::make_shared<StrictMock<MockWeightSensor>>();
  std::mutex m_mutex;
  std::condition_variable m_sampled;
  std::vector<MetricsSample> m_samples;
  std::vector<std::chrono::steady_clock::time_point> m_times;
  std::unique_ptr<MetricsSampler> m_sampler;
};

} // namespace openpressod::test
