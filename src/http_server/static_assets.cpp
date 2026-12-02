#include "static_assets.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <locale>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <boost/algorithm/string/classification.hpp>
#include <boost/url/decode.hpp> // IWYU pragma: keep
#include <restinio/common_types.hpp>
#include <restinio/exception.hpp>
#include <restinio/http_headers.hpp>
#include <restinio/message_builders.hpp>
#include <restinio/request_handler.hpp>
#include <restinio/sendfile.hpp>

using namespace openpressod;
using namespace std::string_view_literals;
namespace fs = std::filesystem;

std::string StaticAssets::contentType(const fs::path& path)
{
  static constexpr std::array types{
    std::pair{".html"sv, "text/html; charset=utf-8"sv},
    std::pair{".css"sv, "text/css; charset=utf-8"sv},
    std::pair{".js"sv, "text/javascript; charset=utf-8"sv},
    std::pair{".mjs"sv, "text/javascript; charset=utf-8"sv},
    std::pair{".json"sv, "application/json"sv},
    std::pair{".map"sv, "application/json"sv},
    std::pair{".wasm"sv, "application/wasm"sv},
    std::pair{".svg"sv, "image/svg+xml"sv},
    std::pair{".ico"sv, "image/x-icon"sv},
    std::pair{".png"sv, "image/png"sv},
    std::pair{".jpg"sv, "image/jpeg"sv},
    std::pair{".jpeg"sv, "image/jpeg"sv},
    std::pair{".webp"sv, "image/webp"sv},
    std::pair{".woff"sv, "font/woff"sv},
    std::pair{".woff2"sv, "font/woff2"sv},
  };
  const auto* const type =
    std::ranges::find(types, path.extension().string(), &decltype(types)::value_type::first);
  return type == types.end() ? "application/octet-stream" : std::string{type->second};
}

StaticAssets::StaticAssets(const fs::path& root)
{
  std::error_code error;
  if (!root.empty() && !root.native().contains('\0')) {
    m_root = fs::canonical(root, error);
  }
  if (error || m_root.empty() || !fs::is_directory(m_root, error)) {
    throw std::invalid_argument{"Invalid service.ui_assets_folder '" + root.string() +
                                "'. Expected an existing directory"};
  }
}

std::expected<StaticAssets::ResolvedPath, restinio::http_status_line_t> StaticAssets::resolvePath(
  std::string_view path) const
{
  const auto decoded = boost::urls::decode(path); // NOLINT(misc-include-cleaner)
  static const auto controlCharacter = boost::algorithm::is_cntrl(std::locale::classic());
  if (!decoded || !decoded->starts_with('/') || decoded->starts_with("//") ||
      std::ranges::any_of(*decoded, controlCharacter)) {
    return std::unexpected{restinio::status_bad_request()};
  }

  fs::path asset = *decoded == "/" ? "index.html" : decoded->substr(1);
  if (std::ranges::find(asset, fs::path{".."}) != asset.end()) {
    return std::unexpected{restinio::status_not_found()};
  }

  std::error_code error;
  auto filePath = fs::canonical(m_root / asset, error);
  if (error) {
    return std::unexpected{restinio::status_not_found()};
  }
  const auto relative = filePath.lexically_relative(m_root);
  if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(filePath, error)) {
    return std::unexpected{restinio::status_not_found()};
  }
  return ResolvedPath{.file = std::move(filePath), .requested = std::move(asset)};
}

restinio::request_handling_status_t StaticAssets::operator()(const restinio::request_handle_t& request) const
{
  const auto method = request->header().method();
  if (method != restinio::http_method_get() && method != restinio::http_method_head()) {
    return request->create_response(restinio::status_not_found()).done();
  }

  const auto asset = resolvePath(request->header().path());
  if (!asset) {
    return request->create_response(asset.error()).done();
  }

  try {
    auto file = restinio::sendfile(asset->file);
    auto response = request->create_response<restinio::user_controlled_output_t>();
    response.header().content_length(file.size());
    response.append_header(restinio::http_field::content_type, contentType(asset->requested));
    response.append_header_date_field();
    if (method == restinio::http_method_get()) {
      response.set_body(std::move(file));
    }
    return response.done();
  }
  catch (const restinio::exception_t&) {
    return request->create_response(restinio::status_not_found()).done();
  }
}
