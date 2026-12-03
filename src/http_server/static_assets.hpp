#ifndef STATIC_ASSETS_HPP
#define STATIC_ASSETS_HPP

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

#include <restinio/common_types.hpp>
#include <restinio/http_headers.hpp>
#include <restinio/request_handler.hpp>

namespace openpressod
{

class StaticAssets {
public:
  explicit StaticAssets(const std::filesystem::path& root);
  restinio::request_handling_status_t operator()(const restinio::request_handle_t& request) const;

private:
  struct ResolvedPath {
    std::filesystem::path file;
    std::filesystem::path requested;
  };

  std::expected<ResolvedPath, restinio::http_status_line_t> resolvePath(std::string_view path) const;
  static std::string contentType(const std::filesystem::path& path);

private:
  std::filesystem::path m_root;
};

} // namespace openpressod

#endif // STATIC_ASSETS_HPP
