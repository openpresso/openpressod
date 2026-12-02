#include "service_manager.hpp"

#include "config/openpressod_config.hpp"
#include "database/brew_history/async_repository.hpp"
#include "database/brew_profiles/async_repository.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>

#include <grpcpp/channel.h>
#include <grpcpp/security/server_credentials.h>
#include <grpcpp/server_builder.h>
#include <grpcpp/support/channel_arguments.h>
#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <spdlog/spdlog.h>

using namespace openpressod;

ServiceManager::ServiceManager(std::shared_ptr<AsyncEventDispatcher> dispatcher,
                               std::shared_ptr<BrewHistoryManager> brewHistoryManager,
                               libopenpresso::CorePtr core,
                               std::shared_ptr<const BrewTimer> brewTimer,
                               std::shared_ptr<db::brew_profiles::AsyncBrewProfilesRepository> profilesRepository,
                               std::shared_ptr<db::brew_history::AsyncBrewHistoryRepository> historyRepository,
                               const OpenpressodConfig& config)
: m_impl{std::move(dispatcher),
         std::move(brewHistoryManager),
         std::move(core),
         std::move(brewTimer),
         std::move(profilesRepository),
         std::move(historyRepository)}
, m_server{buildServer(config)}
{
  spdlog::debug("Openpresso service created");
}

ServiceManager::~ServiceManager()
{
  if (m_server) {
    spdlog::debug("Shutting down grpc server");
    m_server->Shutdown(std::chrono::system_clock::now());
    spdlog::debug("Waiting for server close");
    m_server->Wait();
  }
}

std::shared_ptr<grpc::Channel> ServiceManager::inProcessChannel() const
{
  grpc::ChannelArguments arguments;
  // The legacy transport can stall when a generic streaming stub calls a unary RPC.
  arguments.SetInt("grpc.experimental.promise_based_inproc_transport", 1);
  return m_server->InProcessChannel(arguments);
}

std::unique_ptr<grpc::Server> ServiceManager::buildServer(const OpenpressodConfig& config)
{
  grpc::ServerBuilder builder;

  if (config.socketEnable()) {
    builder.AddListeningPort("unix:" + config.socketPath().string(), grpc::InsecureServerCredentials());
  }
  if (config.tcpEnable()) {
    builder.AddListeningPort(config.tcpBindAddress(), grpc::InsecureServerCredentials());
  }
  builder.RegisterService(&m_impl);
  auto server = builder.BuildAndStart();
  if (!server) {
    throw std::runtime_error{"Failed to start the OpenPresso gRPC server"};
  }
  return server;
}
