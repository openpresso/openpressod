#ifndef HTTP_SERVER_HPP
#define HTTP_SERVER_HPP

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include <grpcwebproxy/request_handler_factory.hpp>
#include <restinio/http_server_run.hpp>
#include <restinio/router/express.hpp>
#include <restinio/traits.hpp>

namespace grpc
{
class ChannelInterface;
} // namespace grpc

namespace openpressod
{

class OpenpressodConfig;

class HttpServer {
  static constexpr auto MaxEventsTimeout = std::chrono::hours{24 * 365};

public:
  HttpServer(const OpenpressodConfig& config, std::shared_ptr<grpc::ChannelInterface> channel);
  HttpServer(const HttpServer&) = delete;
  HttpServer(HttpServer&&) = delete;
  auto operator=(const HttpServer&) = delete;
  auto operator=(HttpServer&&) = delete;
  ~HttpServer();

private:
  struct Traits : restinio::default_traits_t {
    using request_handler_t = restinio::router::express_router_t<>;
    using connection_state_listener_t = grpcwebproxy::ConnectionStateListener;
  };

  static std::pair<std::string, std::uint16_t> parseBindAddress(const std::string& bindAddress);

private:
  grpcwebproxy::RequestHandlerFactory m_proxy;
  restinio::running_server_handle_t<Traits> m_server;
};

} // namespace openpressod

#endif // HTTP_SERVER_HPP
