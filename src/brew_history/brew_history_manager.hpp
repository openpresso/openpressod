#ifndef BREW_HISTORY_MANAGER_HPP
#define BREW_HISTORY_MANAGER_HPP

#include "brew_history_data.hpp"
#include "database/database_id.hpp"
#include "metrics/metrics_sampler.hpp"
#include "utils/procedures_serial_executor.hpp"

#include <chrono>
#include <list>
#include <memory>
#include <optional>
#include <vector>

#include <openpresso_proto/brew_profile.pb.h>

namespace openpressod
{

class BrewHistoryStreamReactor;

namespace db::brew_history
{
class AsyncBrewHistoryRepository;
}

class BrewHistoryManager {
  using Repository = db::brew_history::AsyncBrewHistoryRepository;

public:
  BrewHistoryManager(std::shared_ptr<MetricsSampler> sampler, std::shared_ptr<Repository> repository);
  BrewHistoryManager(const BrewHistoryManager&) = delete;
  BrewHistoryManager(BrewHistoryManager&&) = delete;
  auto operator=(const BrewHistoryManager&) = delete;
  auto operator=(BrewHistoryManager&&) = delete;
  ~BrewHistoryManager();

  void addStreamReactor(std::shared_ptr<BrewHistoryStreamReactor> reactor);
  void removeStreamReactor(const BrewHistoryStreamReactor* reactor);

  DatabaseId startBrew(const BrewProfile& profile) noexcept;
  void stopBrew() noexcept;

private:
  void doAddStreamReactor(std::shared_ptr<BrewHistoryStreamReactor> reactor);
  void doRemoveStreamReactor(const BrewHistoryStreamReactor* reactor);

  void doStartBrew(DatabaseId brewId, BrewProfile profile);
  void doStopBrew() noexcept;

  void doPushSample(BrewHistoryEntrySampleData sample);
  void unsubscribe() noexcept;

private:
  std::shared_ptr<Repository> m_repository;

  std::chrono::system_clock::time_point m_brewStartTime;
  std::shared_ptr<MetricsSampler> m_sampler;
  std::optional<MetricsSampler::ConsumerId> m_consumerId;
  std::optional<DatabaseId> m_brewId;
  BrewProfile m_profile;
  std::vector<BrewHistoryEntrySampleData> m_samples;

  std::list<std::shared_ptr<BrewHistoryStreamReactor>> m_eventsSinks;
  std::list<std::shared_ptr<BrewHistoryStreamReactor>> m_activeEventSinks;
  ProceduresSerialExecutor m_executor;
};

} // namespace openpressod

#endif // BREW_HISTORY_MANAGER_HPP
