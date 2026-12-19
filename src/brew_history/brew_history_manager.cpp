#include "brew_history_manager.hpp"

#include "brew_history_data.hpp"
#include "database/brew_history/async_repository.hpp" // IWYU pragma: keep
#include "database/database_id.hpp"
#include "metrics/metrics_sampler.hpp"
#include "service/brew_history_stream_reactor.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <system_error>
#include <utility>

#include <openpresso_proto/brew_profile.pb.h>

using namespace openpressod;

BrewHistoryManager::BrewHistoryManager(std::shared_ptr<MetricsSampler> sampler,
                                       std::shared_ptr<Repository> repository)
: m_repository{std::move(repository)}
, m_sampler{std::move(sampler)}
{
}

BrewHistoryManager::~BrewHistoryManager()
{
  unsubscribe();
}

// NOLINTNEXTLINE(bugprone-exception-escape)
void BrewHistoryManager::unsubscribe() noexcept
{
  if (!m_consumerId.has_value()) {
    return;
  }

  m_sampler->removeConsumer(m_consumerId.value());
  m_consumerId.reset();
}

void BrewHistoryManager::addStreamReactor(std::shared_ptr<BrewHistoryStreamReactor> reactor)
{
  m_executor.executeDiscardResult(&BrewHistoryManager::doAddStreamReactor, this, std::move(reactor));
}

void BrewHistoryManager::removeStreamReactor(const BrewHistoryStreamReactor* reactor)
{
  m_executor.executeDiscardResult(&BrewHistoryManager::doRemoveStreamReactor, this, reactor);
}

DatabaseId BrewHistoryManager::startBrew(const BrewProfile& profile) noexcept
{
  auto brewId = m_repository->createEmptyEntry().get();
  m_executor.executeDiscardResult(&BrewHistoryManager::doStartBrew, this, brewId, profile);
  m_consumerId = m_sampler->addConsumer([this](const MetricsSample& sample) {
    if (sample.step == MetricsSampler::NO_BREW_STEP) {
      return;
    }
    m_executor.executeDiscardResult(&BrewHistoryManager::doPushSample,
                                    this,
                                    BrewHistoryEntrySampleData{
                                      .pressure = sample.pressure,
                                      .weight = sample.weight,
                                      .flowRate = sample.flowRate,
                                      .step = static_cast<size_t>(sample.step),
                                    });
  });
  return brewId;
}

void BrewHistoryManager::stopBrew() noexcept
{
  unsubscribe();
  m_executor.executeDiscardResult(&BrewHistoryManager::doStopBrew, this);
}

void BrewHistoryManager::doAddStreamReactor(std::shared_ptr<BrewHistoryStreamReactor> reactor)
{
  if (m_brewId.has_value() && reactor->brewId() == m_brewId.value()) {
    reactor->sendBrewStart(m_sampler->samplingInterval(), m_brewStartTime, m_profile, m_samples);
    m_activeEventSinks.push_back(std::move(reactor));
    return;
  }

  m_repository->get(reactor->brewId(), [reactor](auto&& entryFuture) {
    try {
      auto entry = entryFuture.get();
      reactor->sendCompletedBrew(
        entry.samplingInterval, entry.brewStartTime, std::move(entry.profile), entry.samples, entry.generation);
    }
    catch (const std::system_error&) {
      reactor->sendEntryNotFound();
    }
  });

  m_eventsSinks.push_back(std::move(reactor));
}

void BrewHistoryManager::doRemoveStreamReactor(const BrewHistoryStreamReactor* reactor)
{
  if (m_brewId.has_value() && reactor->brewId() == m_brewId.value()) {
    m_activeEventSinks.remove_if([reactor](auto&& val) { return val.get() == reactor; });
  }
  else {
    m_eventsSinks.remove_if([reactor](auto&& val) { return val.get() == reactor; });
  }
}

void BrewHistoryManager::doStartBrew(DatabaseId brewId, BrewProfile profile)
{
  m_samples.clear();
  m_brewStartTime = std::chrono::system_clock::now();
  m_brewId = brewId;
  m_profile = std::move(profile);
}

// NOLINTNEXTLINE(bugprone-exception-escape)
void BrewHistoryManager::doStopBrew() noexcept
{
  if (!m_brewId.has_value()) {
    return;
  }

  CompletedBrewHistoryEntry entry{
    .brewStartTime = m_brewStartTime,
    .samplingInterval = m_sampler->samplingInterval(),
    .profile = std::move(m_profile),
    .samples = std::move(m_samples),
  };

  const auto generation = m_repository->completeEntry(m_brewId.value(), std::move(entry)).get();
  for (const auto& sink : m_activeEventSinks) {
    sink->sendBrewStop(generation);
  }
  m_eventsSinks.splice(m_eventsSinks.end(), m_activeEventSinks);
  m_brewId.reset();
}

void BrewHistoryManager::doPushSample(BrewHistoryEntrySampleData sample)
{
  for (auto&& sink : m_activeEventSinks) {
    sink->sendSample(sample);
  }

  m_samples.push_back(sample);
}
