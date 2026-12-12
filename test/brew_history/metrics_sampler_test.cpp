#include "metrics_sampler_test.hpp"

#include <future>
#include <thread>

namespace openpressod::test
{

TEST_F(MetricsSamplerTest, SleepsWithoutConsumersAndStopsPromptly)
{
  EXPECT_CALL(*m_pressure, getPressure()).Times(0);
  create("00:00:00.005");
  std::this_thread::sleep_for(40ms);
  const auto before = std::chrono::steady_clock::now();
  m_sampler.reset();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 1s);
}

TEST_F(MetricsSamplerTest, OnlyFirstSubscriptionStartsImmediateSampling)
{
  create();
  const auto first = subscribe();
  ASSERT_TRUE(waitFor(1));
  m_sampler->setCurrentStep(0);
  const auto second = subscribe();
  EXPECT_GT(second, first);
  EXPECT_FALSE(waitFor(2, 50ms));
  m_sampler->removeConsumer(first);
  m_sampler->removeConsumer(second);
  const auto third = subscribe();
  EXPECT_GT(third, second);
  ASSERT_TRUE(waitFor(2));
  const auto before = std::chrono::steady_clock::now();
  m_sampler.reset();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 1s);
  ASSERT_EQ(2U, m_samples.size());
  EXPECT_EQ(MetricsSampler::NO_BREW_STEP, m_samples.front().step);
  EXPECT_EQ(0, m_samples.back().step);
  EXPECT_EQ(8'500U, m_samples.back().pressure);
  EXPECT_EQ(-200, m_samples.back().weight);
  EXPECT_EQ(-300, m_samples.back().flowRate);
  EXPECT_EQ(93'000, m_samples.back().temperature);
  EXPECT_FALSE(m_samples.back().pid.has_value());
}

TEST_F(MetricsSamplerTest, SharesEachReadingAndKeepsSamplingAfterIndependentRemoval)
{
  auto reads = std::make_shared<unsigned>();
  EXPECT_CALL(*m_pressure, getPressure()).WillRepeatedly([reads] { return ++*reads; });
  create("00:00:00.030");
  const auto before = std::chrono::steady_clock::now();
  const auto first = subscribe();
  ASSERT_TRUE(waitFor(1));
  m_sampler->setCurrentStep(7);
  auto secondReadings = std::make_shared<std::vector<unsigned>>();
  const auto second = m_sampler->addConsumer([secondReadings](const MetricsSample& sample) {
    secondReadings->push_back(sample.pressure);
  });
  size_t count = 0;
  {
    std::scoped_lock lock(m_mutex);
    count = m_samples.size();
  }
  ASSERT_TRUE(waitFor(count + 3));
  m_sampler->removeConsumer(second);
  ASSERT_GE(secondReadings->size(), 3U);
  const auto lastShared = secondReadings->back();
  ASSERT_TRUE(waitFor(lastShared + 2));
  m_sampler->removeConsumer(first);
  EXPECT_GE(m_times.back() - before, 90ms);
  ASSERT_EQ(*reads, m_samples.size());
  for (const auto reading : *secondReadings) {
    EXPECT_EQ(reading, m_samples.at(reading - 1).pressure);
    EXPECT_EQ(7, m_samples.at(reading - 1).step);
  }
  EXPECT_GE(m_samples.back().pressure, lastShared + 2);
  EXPECT_FALSE(waitFor(m_samples.size() + 1, 60ms));
}

TEST_F(MetricsSamplerTest, ReadsSelectedController)
{
  auto pid = std::make_shared<StrictMock<MockPidController>>();
  EXPECT_CALL(*m_core, getTemperatureController(libopenpresso_config_labels::STEAM_ACTIVE_TEMPERATURE_CONTROLLER_LABEL))
    .WillOnce(Return(pid));
  EXPECT_CALL(*pid, pTerm()).WillOnce(Return(1.F));
  EXPECT_CALL(*pid, iTerm()).WillOnce(Return(2.F));
  EXPECT_CALL(*pid, dTerm()).WillOnce(Return(3.F));
  EXPECT_CALL(*pid, fTerm()).WillOnce(Return(4.F));
  EXPECT_CALL(*pid, pidSum()).WillOnce(Return(10.F));
  create("01:00:00", "SteamActive");
  const auto id = subscribe();
  ASSERT_TRUE(waitFor(1));
  m_sampler->removeConsumer(id);
  const auto& sample = m_samples.front();
  ASSERT_TRUE(sample.pid.has_value());
  const auto& terms = sample.pid.value();
  EXPECT_EQ(1.F, terms.p);
  EXPECT_EQ(2.F, terms.i);
  EXPECT_EQ(3.F, terms.d);
  EXPECT_EQ(4.F, terms.f);
  EXPECT_EQ(10.F, terms.sum);
}

TEST_F(MetricsSamplerTest, UnavailablePidStateFailsAtStartup)
{
  EXPECT_CALL(*m_core, getTemperatureController(libopenpresso_config_labels::BREW_TEMPERATURE_CONTROLLER_LABEL))
    .WillOnce(Return(std::make_shared<MockTemperatureController>()));
  EXPECT_THROW(create("01:00:00", "Brew"), std::runtime_error);
}

TEST_F(MetricsSamplerTest, RemovalWaitsForInFlightCallback)
{
  std::promise<void> entered;
  std::promise<void> release;
  auto released = release.get_future();
  create();
  const auto id = m_sampler->addConsumer([&](const MetricsSample&) {
    entered.set_value();
    released.wait();
  });
  const auto status = entered.get_future().wait_for(2s);
  if (status != std::future_status::ready) {
    release.set_value();
    m_sampler.reset();
    FAIL() << "Sampling callback did not start";
  }
  auto removed = std::async(std::launch::async, [&] { m_sampler->removeConsumer(id); });
  EXPECT_EQ(std::future_status::timeout, removed.wait_for(50ms));
  release.set_value();
  ASSERT_EQ(std::future_status::ready, removed.wait_for(2s));
  removed.get();
}

} // namespace openpressod::test
