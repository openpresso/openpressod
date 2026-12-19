#ifndef SYSTEMD_CONTROL_HPP
#define SYSTEMD_CONTROL_HPP

#include <memory>
#include <string>
#include <system_error>

#include <spdlog/spdlog.h>
#include <systemd/sd-bus-protocol.h>
#include <systemd/sd-bus.h>

namespace openpressod
{

inline bool setSystemdServiceState(const std::string& serviceName, bool active)
{
  sd_bus* bus = nullptr;

  if (const auto result = sd_bus_open_system(&bus); result < 0) {
    spdlog::warn("Cannot connect to systemd to {} '{}': {}",
                 active ? "start" : "stop",
                 serviceName,
                 std::generic_category().message(-result));
    return false;
  }

  const std::unique_ptr<sd_bus, decltype(&sd_bus_unref)> connection{bus, sd_bus_unref};

  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
  const auto result = sd_bus_call_method(bus,
                                         "org.freedesktop.systemd1",
                                         "/org/freedesktop/systemd1",
                                         "org.freedesktop.systemd1.Manager",
                                         active ? "StartUnit" : "StopUnit",
                                         nullptr,
                                         nullptr,
                                         "ss",
                                         serviceName.c_str(),
                                         "replace");

  if (result < 0) {
    spdlog::warn("Systemd could not {} '{}': {}",
                 active ? "start" : "stop",
                 serviceName,
                 std::generic_category().message(-result));
    return false;
  }
  return true;
}

} // namespace openpressod

#endif // SYSTEMD_CONTROL_HPP
