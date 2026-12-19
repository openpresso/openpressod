#ifndef OPENPRESSO_CONFIG_HPP
#define OPENPRESSO_CONFIG_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <toml.hpp>

#include <libopenpresso/pid_settings.hpp>
#include <libopenpresso/pin_info.hpp>
#include <libopenpresso/types.hpp>
#include <spdlog/common.h>

using namespace std::chrono_literals;

namespace openpressod
{

enum class PidSource : uint8_t {
  None,
  Brew,
  SteamPreheat,
  SteamActive,
};

class OpenpressodConfig {
public:
  static OpenpressodConfig fromFile(const std::filesystem::path& configPath = OPENPRESSOD_CONFIG_PATH);
  static OpenpressodConfig fromString(const std::string& conf);

  // [global]
  std::filesystem::path brewProfilePath() const;
  std::filesystem::path userSettingsPath() const;
  std::filesystem::path historyDatabasePath() const;
  std::filesystem::path profilesDatabasePath() const;
  size_t mainsFrequency() const;
  libopenpresso::unix_dev_addr_t i2cBus() const;
  libopenpresso::unix_dev_addr_t gpioChip() const;
  libopenpresso::pin_number_t mainsZeroCrossPin() const;
  PidSource pidSource() const;
  std::chrono::steady_clock::duration metricsSamplingInterval() const;
  std::optional<std::string> screenTimeoutServiceName() const;

  // [service]
  bool socketEnable() const;
  std::filesystem::path socketPath() const;
  bool tcpEnable() const;
  std::string tcpBindAddress() const;
  bool httpEnable() const;
  std::string httpBindAddress() const;
  bool uiEnable() const;
  std::filesystem::path uiAssetsFolder() const;

  // [logs]
  std::string logMessagePattern() const;
  spdlog::level::level_enum logLevel() const;

  // [watchdog]
  bool watchdogEnabled() const;
  libopenpresso::unix_dev_addr_t watchdogDevice() const;
  libopenpresso::time_delta_t watchdogTimeout() const;
  libopenpresso::millidegrees_t watchdogTemperatureLimit() const;

  //[buttons]
  bool buttonsLogicInverted() const;
  bool powerButtonBistable() const;
  bool brewButtonBistable() const;
  bool steamButtonBistable() const;
  libopenpresso::PinPull buttonsPullMode() const;
  libopenpresso::time_delta_t buttonsDebouncePeriod() const;
  libopenpresso::pin_number_t powerButtonSignalPin() const;
  libopenpresso::pin_number_t brewButtonSignalPin() const;
  libopenpresso::pin_number_t steamButtonSignalPin() const;

  // [leds]
  bool ledsLogicInverted() const;
  libopenpresso::pin_number_t powerLedOutputPin() const;
  libopenpresso::pin_number_t brewLedOutputPin() const;
  libopenpresso::pin_number_t steamLedOutputPin() const;

  // [pressure_sensor]
  libopenpresso::pin_number_t pressureSensorSignalPin() const;
  libopenpresso::i2c_dev_addr_t pressureSensorI2cAddr() const;

  // [weight_sensor]
  uint32_t weightSensorScale() const;
  libopenpresso::time_delta_t weightSensorFilterTiming() const;
  libopenpresso::pin_number_t weightSensorSignalPin() const;
  libopenpresso::i2c_dev_addr_t weightSensorI2cAddr() const;

  // [temperature_sensor]
  libopenpresso::time_delta_t temperatureSensorFilterTiming() const;
  libopenpresso::unix_dev_addr_t temperatureSensorSpiAddr() const;
  libopenpresso::pin_number_t temperatureSensorSignalPin() const;

  // [pump]
  float flowControllerMultiplier() const;
  libopenpresso::pin_number_t pumpOutputPin() const;
  libopenpresso::micrograms_t pumpVolumePerPulse() const;
  libopenpresso::millibars_t pumpStallPressure() const;

  // [valve]
  libopenpresso::pin_number_t valveOutputPin() const;

  // [heater]
  libopenpresso::pin_number_t heaterOutputPin() const;
  libopenpresso::time_delta_t heaterReadyHysteresisPeriod() const;

  // [brew]
  libopenpresso::millidegrees_t brewTemperature() const;
  libopenpresso::millibars_t brewPressure() const;
  libopenpresso::millidegrees_t brewTemperatureWindow() const;
  libopenpresso::millibars_t flushPressure() const;
  // [brew.pid_settings]
  libopenpresso::PidSettings brewTemperatureControllerPidSettings() const;

  // [steam]
  libopenpresso::millibars_t steamPressureThreshold() const;
  libopenpresso::millidegrees_t steamTemperature() const;
  libopenpresso::milligrams_p_second_t steamRefillFlow() const;
  libopenpresso::millidegrees_t steamTemperatureWindow() const;
  // [steam.preheat_pid_settings]
  libopenpresso::PidSettings steamPreheatTemperatureControllerPidSettings() const;
  // [steam.active_pid_settings]
  libopenpresso::PidSettings steamActiveTemperatureControllerPidSettings() const;

private:
  explicit OpenpressodConfig(toml::value config);
  std::filesystem::path daemonDataDirectory() const;
  std::filesystem::path resolveDataPath(const std::filesystem::path& path) const;

private:
  toml::value m_config;
};

} // namespace openpressod

#endif // OPENPRESSO_CONFIG_HPP
