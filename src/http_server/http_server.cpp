#include "http_server.hpp"

#include "config/openpressod_config.hpp"
#include "static_assets.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>

#include <grpcpp/impl/channel_interface.h>
#include <openpresso_proto/openpresso.grpc.pb.h>
#include <restinio/http_headers.hpp>
#include <restinio/http_server.hpp>
#include <restinio/http_server_run.hpp>
#include <restinio/request_handler.hpp>
#include <restinio/settings.hpp>
#include <spdlog/spdlog.h>

using namespace openpressod;

HttpServer::HttpServer(const OpenpressodConfig& config, std::shared_ptr<grpc::ChannelInterface> channel)
{
  const auto bindAddress = config.httpBindAddress();
  auto [address, port] = parseBindAddress(bindAddress);
  auto router = std::make_unique<Traits::request_handler_t>();
  router->http_post(std::string{"/"} + OpenpressoDaemon::service_full_name() + "/:method",
                    m_proxy.makeHandler(std::move(channel)));
  if (config.uiEnable()) {
    router->non_matched_request_handler(StaticAssets{config.uiAssetsFolder()});
  }
  else {
    router->non_matched_request_handler([](const restinio::request_handle_t& request) {
      return request->create_response(restinio::status_not_found()).done();
    });
  }

  spdlog::info("Starting HTTP server on {}", bindAddress);
  try {
    m_server = restinio::run_async(restinio::own_io_context(),
                                   restinio::server_settings_t<Traits>()
                                     .address(std::move(address))
                                     .port(port)
                                     .handle_request_timeout(MaxEventsTimeout)
                                     .max_pipelined_requests(2)
                                     .connection_state_listener(m_proxy.makeConnectionStateListener())
                                     .request_handler(std::move(router)),
                                   1);
  }
  catch (const std::exception& error) {
    throw std::runtime_error{"Failed to start HTTP server on " + bindAddress + ": " + error.what()};
  }
}

HttpServer::~HttpServer()
{
  m_proxy.shutdown();
  m_server->stop();
  m_server->wait();
}

std::pair<std::string, std::uint16_t> HttpServer::parseBindAddress(const std::string& bindAddress)
{
  static const std::regex pattern{R"(([0-9.]+):0*([0-9]{1,5}))"};
  std::smatch match;
  const auto port = std::regex_match(bindAddress, match, pattern) ? std::stoul(match.str(2)) : 0UL;
  if (port == 0 || port > std::numeric_limits<std::uint16_t>::max()) {
    throw std::invalid_argument{"Invalid http binding port: " + bindAddress};
  }
  return {match.str(1), static_cast<std::uint16_t>(port)};
}
