#ifndef SERVICE_MANAGER_HPP
#define SERVICE_MANAGER_HPP

#include "async_events_dispatcher/async_events_dispatcher.hpp"
#include "openppressod_service_impl.hpp"

#include <memory>

#include <grpcpp/grpcpp.h>

namespace openpressod
{

class OpenpressodConfig;
class AsyncEventDispatcher;
class MetricsSampler;
class BrewHistoryManager;

class ServiceManager {
public:
  ServiceManager(std::shared_ptr<AsyncEventDispatcher> dispatcher,
                 std::shared_ptr<BrewHistoryManager> brewHistoryManager,
                 std::shared_ptr<MetricsSampler> sampler,
                 std::shared_ptr<db::brew_profiles::AsyncBrewProfilesRepository> profilesRepository,
                 std::shared_ptr<db::brew_history::AsyncBrewHistoryRepository> historyRepository,
                 const OpenpressodConfig& config);
  ServiceManager(const ServiceManager&) = delete;
  ServiceManager(ServiceManager&&) = delete;
  auto operator=(const ServiceManager&) = delete;
  auto operator=(ServiceManager&&) = delete;
  ~ServiceManager();

  std::shared_ptr<grpc::Channel> inProcessChannel() const;

private:
  std::unique_ptr<grpc::Server> buildServer(const OpenpressodConfig& config);

private:
  OpenpressodServiceImpl m_impl;
  std::unique_ptr<grpc::Server> m_server;
};

} // namespace openpressod

#endif // SERVICE_MANAGER_HPP
