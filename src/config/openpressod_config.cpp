#include "openpressod_config.hpp"

#include "config_defaults.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <toml.hpp>
#include <utility>

#include <libopenpresso/pid_settings.hpp>
#include <libopenpresso/pin_info.hpp>
#include <libopenpresso/types.hpp>
#include <magic_enum/magic_enum.hpp>
#include <spdlog/common.h>
#include <spdlog/spdlog.h>

using namespace openpressod;
using namespace openpressod::config_defaults;

OpenpressodConfig::OpenpressodConfig(toml::value config)
: m_config{std::move(config)}
{
  spdlog::debug("Config loaded");
}

OpenpressodConfig OpenpressodConfig::fromFile(const std::filesystem::path& configPath)
{
  return OpenpressodConfig{toml::parse(configPath)};
}

OpenpressodConfig OpenpressodConfig::fromString(const std::string& conf)
{
  return OpenpressodConfig{toml::parse_str(conf)};
}

std::filesystem::path OpenpressodConfig::userSettingsPath() const
{
  return resolveDataPath(
    toml::find_or(m_config, "global", "user_settings_path", DEFAULT_USER_SETTINGS_FILE_NAME));
}

std::filesystem::path OpenpressodConfig::historyDatabasePath() const
{
  return resolveDataPath(
    toml::find_or(m_config, "global", "history_database_path", DEFAULT_HISTORY_DATABASE_FILE_NAME));
}

std::filesystem::path OpenpressodConfig::profilesDatabasePath() const
{
  return resolveDataPath(
    toml::find_or(m_config, "global", "profiles_database_path", DEFAULT_PROFILES_DATABASE_FILE_NAME));
}

std::chrono::steady_clock::duration OpenpressodConfig::metricsSamplingInterval() const
{
  const auto interval =
    toml::find_or(m_config, "global", "metrics_sampling_interval", DEFAULT_METRICS_SAMPLING_INTERVAL);
  if (interval <= std::chrono::milliseconds::zero()) {
    throw std::invalid_argument{"metrics_sampling_interval must be positive"};
  }
  return interval;
}

std::optional<std::string> OpenpressodConfig::screenTimeoutServiceName() const
{
  const auto serviceName = toml::find_or(m_config, "global", "screen_timeout_service", toml::value{});
  if (serviceName.is_empty()) {
    return std::nullopt;
  }
  return toml::get<std::string>(serviceName);
}

PidSource OpenpressodConfig::pidSource() const
{
  return magic_enum::enum_cast<PidSource>(
           toml::find_or(m_config, "global", "pid_source", magic_enum::enum_name(PidSource::None)))
    .value();
}

std::filesystem::path OpenpressodConfig::brewProfilePath() const
{
  return resolveDataPath(toml::find_or(m_config, "global", "brew_profile_path", DEFAULT_BREW_PROFILE_FILE_NAME));
}

size_t OpenpressodConfig::mainsFrequency() const
{
  return toml::find<size_t>(m_config, "global", "mains_frequency");
}

libopenpresso::unix_dev_addr_t OpenpressodConfig::i2cBus() const
{
  return toml::find_or(m_config, "global", "i2c_bus", DEFAULT_I2C_BUS);
}

libopenpresso::unix_dev_addr_t OpenpressodConfig::gpioChip() const
{
  return toml::find_or(m_config, "global", "gpio_chip", DEFAULT_GPIO_CHIP);
}

libopenpresso::pin_number_t OpenpressodConfig::mainsZeroCrossPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "global", "mains_zc_pin");
}

bool OpenpressodConfig::socketEnable() const
{
  return toml::find_or(m_config, "service", "socket_enable", DEFAULT_SERVICE_SOCKET_ENABLE);
}

std::filesystem::path OpenpressodConfig::socketPath() const
{
  return toml::find_or(m_config, "service", "socket_path", OPENPRESSOD_SOCKET_PATH);
}

bool OpenpressodConfig::tcpEnable() const
{
  return toml::find_or(m_config, "service", "tcp_enable", DEFAULT_SERVICE_TCP_ENABLE);
}

std::string OpenpressodConfig::tcpBindAddress() const
{
  return toml::find_or(m_config, "service", "tcp_bind_address", DEFAULT_SERVICE_TCP_BIND_ADDRESS);
}

bool OpenpressodConfig::httpEnable() const
{
  return toml::find_or(m_config, "service", "http_enable", DEFAULT_SERVICE_HTTP_ENABLE);
}

std::string OpenpressodConfig::httpBindAddress() const
{
  return toml::find_or(m_config, "service", "http_bind_address", DEFAULT_SERVICE_HTTP_BIND_ADDRESS);
}

bool OpenpressodConfig::uiEnable() const
{
  return toml::find_or(m_config, "service", "ui_enable", DEFAULT_SERVICE_UI_ENABLE);
}

std::filesystem::path OpenpressodConfig::uiAssetsFolder() const
{
  return toml::find_or(m_config, "service", "ui_assets_folder", DEFAULT_SERVICE_UI_ASSETS_FOLDER);
}

libopenpresso::pin_number_t OpenpressodConfig::valveOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "valve", "control_pin");
}

std::string OpenpressodConfig::logMessagePattern() const
{
  return toml::find_or(m_config, "log", "console_log_pattern", DEFAULT_CONSOLE_LOG_OUTPUT_PATTERN);
}

spdlog::level::level_enum OpenpressodConfig::logLevel() const
{
  return magic_enum::enum_cast<spdlog::level::level_enum>(
           toml::find_or(m_config, "log", "console_log_level", magic_enum::enum_name(DEFAULT_CONSOLE_LOG_LEVEL)))
    .value();
}

bool OpenpressodConfig::watchdogEnabled() const
{
  return toml::find_or(m_config, "watchdog", "enabled", DEFAULT_WATCHDOG_ENABLE);
}

libopenpresso::unix_dev_addr_t OpenpressodConfig::watchdogDevice() const
{
  return toml::find_or(m_config, "watchdog", "device_path", DEFAULT_WATCHDOG);
}

libopenpresso::time_delta_t OpenpressodConfig::watchdogTimeout() const
{
  return toml::find_or(m_config, "watchdog", "timeout", DEFAULT_WATCHDOG_TIMEOUT);
}

libopenpresso::millidegrees_t OpenpressodConfig::watchdogTemperatureLimit() const
{
  return toml::find_or(m_config, "watchdog", "temperature_limit", DEFAULT_WATCHDOG_RESET_TEMPERATURE);
}

bool OpenpressodConfig::buttonsLogicInverted() const
{
  return toml::find_or(m_config, "buttons", "inverted", DEFAULT_BUTTONS_LOGIC_INVERTED);
}

bool OpenpressodConfig::powerButtonBistable() const
{
  return toml::find_or(m_config, "buttons", "power_bistable", DEFAULT_POWER_BUTTON_BISTABLE);
}

bool OpenpressodConfig::brewButtonBistable() const
{
  return toml::find_or(m_config, "buttons", "brew_bistable", DEFAULT_BREW_BUTTON_BISTABLE);
}

bool OpenpressodConfig::steamButtonBistable() const
{
  return toml::find_or(m_config, "buttons", "steam_bistable", DEFAULT_STEAM_BUTTON_BISTABLE);
}

libopenpresso::PinPull OpenpressodConfig::buttonsPullMode() const
{
  return magic_enum::enum_cast<libopenpresso::PinPull>(
           toml::find_or(m_config, "buttons", "pull_mode", magic_enum::enum_name(DEFAULT_BUTTONS_PULL_MODE)))
    .value();
}

libopenpresso::time_delta_t OpenpressodConfig::buttonsDebouncePeriod() const
{
  return toml::find_or(m_config, "buttons", "debounce_period", DEFAULT_BUTTON_DEBOUNCE_PERIOD);
}

libopenpresso::pin_number_t OpenpressodConfig::powerButtonSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "buttons", "power_pin");
}

libopenpresso::pin_number_t OpenpressodConfig::brewButtonSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "buttons", "brew_pin");
}

libopenpresso::pin_number_t OpenpressodConfig::steamButtonSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "buttons", "steam_pin");
}

bool OpenpressodConfig::ledsLogicInverted() const
{
  return toml::find_or(m_config, "leds", "inverted", DEFAULT_LEDS_LOGIC_INVERTED);
}

libopenpresso::pin_number_t OpenpressodConfig::powerLedOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "leds", "power_pin");
}

libopenpresso::pin_number_t OpenpressodConfig::brewLedOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "leds", "brew_pin");
}

libopenpresso::pin_number_t OpenpressodConfig::steamLedOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "leds", "steam_pin");
}

libopenpresso::pin_number_t OpenpressodConfig::pressureSensorSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "pressure_sensor", "signal_pin");
}

libopenpresso::i2c_dev_addr_t OpenpressodConfig::pressureSensorI2cAddr() const
{
  return toml::find_or(m_config, "pressure_sensor", "i2c_addr", DEFAULT_ADS1115_ADDR);
}

uint32_t OpenpressodConfig::weightSensorScale() const
{
  return toml::find<uint32_t>(m_config, "weight_sensor", "scale");
}

libopenpresso::time_delta_t OpenpressodConfig::weightSensorFilterTiming() const
{
  return toml::find_or(m_config, "weight_sensor", "filter_timing", DEFAULT_WEIGHT_D_FILTER_SMOOTHING_PERIOD);
}

libopenpresso::pin_number_t OpenpressodConfig::weightSensorSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "weight_sensor", "signal_pin");
}

libopenpresso::i2c_dev_addr_t OpenpressodConfig::weightSensorI2cAddr() const
{
  return toml::find_or(m_config, "weight_sensor", "i2c_addr", DEFAULT_NAU7802_ADDR);
}

libopenpresso::time_delta_t OpenpressodConfig::temperatureSensorFilterTiming() const
{
  return toml::find_or(
    m_config, "temperature_sensor", "filter_timing", DEFAULT_TEMPERATURE_D_FILTER_SMOOTHING_PERIOD);
}

libopenpresso::unix_dev_addr_t OpenpressodConfig::temperatureSensorSpiAddr() const
{
  return toml::find_or(m_config, "temperature_sensor", "spi_addr", DEFAULT_TEMPERATURE_SENSOR_SPI);
}

libopenpresso::pin_number_t OpenpressodConfig::temperatureSensorSignalPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "temperature_sensor", "signal_pin");
}

float OpenpressodConfig::flowControllerMultiplier() const
{
  return toml::find<float>(m_config, "pump", "flow_controller_multiplier");
}

libopenpresso::pin_number_t OpenpressodConfig::pumpOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "pump", "control_pin");
}

libopenpresso::micrograms_t OpenpressodConfig::pumpVolumePerPulse() const
{
  return toml::find<libopenpresso::micrograms_t>(m_config, "pump", "volume_per_pulse");
}

libopenpresso::millibars_t OpenpressodConfig::pumpStallPressure() const
{
  return toml::find<libopenpresso::millibars_t>(m_config, "pump", "stall_pressure");
}

libopenpresso::pin_number_t OpenpressodConfig::heaterOutputPin() const
{
  return toml::find<libopenpresso::pin_number_t>(m_config, "heater", "control_pin");
}

libopenpresso::time_delta_t OpenpressodConfig::heaterReadyHysteresisPeriod() const
{
  const auto period = toml::find_or(m_config,
                                    "heater",
                                    "ready_hysteresis_period",
                                    libopenpresso::time_delta_t{DEFAULT_HEATER_READY_HYSTERESIS_PERIOD});
  if (period < libopenpresso::time_delta_t::zero()) {
    throw std::invalid_argument{"Heater ready hysteresis period cannot be negative"};
  }
  return period;
}

libopenpresso::millidegrees_t OpenpressodConfig::brewTemperature() const
{
  return toml::find_or(m_config, "brew", "temperature", DEFAULT_BREW_TEMPERATURE);
}

libopenpresso::millibars_t OpenpressodConfig::brewPressure() const
{
  return toml::find_or(m_config, "brew", "pressure", DEFAULT_BREW_PRESSURE);
}

libopenpresso::millibars_t OpenpressodConfig::flushPressure() const
{
  return toml::find_or(m_config, "brew", "flush_pressure", DEFAULT_FLUSH_PRESSURE);
}

libopenpresso::millidegrees_t OpenpressodConfig::brewTemperatureWindow() const
{
  return toml::find_or(m_config, "brew", "brew_temperature_window", DEFAULT_BREW_TEMPERATURE_WINDOW);
}

libopenpresso::PidSettings OpenpressodConfig::brewTemperatureControllerPidSettings() const
{
  return libopenpresso::PidSettings{
    .p = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "p"),
    .d = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "d"),
    .dTermRelax = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "d_relax"),
    .dFilterTime = temperatureSensorFilterTiming(),
    .i = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "i"),
    .iTermRelax = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "i_relax"),
    .f = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "f"),
    .w = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "w"),
    .wDecay = toml::find<libopenpresso::pid_coeffs_t>(m_config, "brew", "pid_settings", "w_decay"),
  };
}

libopenpresso::millibars_t OpenpressodConfig::steamPressureThreshold() const
{
  return toml::find_or(m_config, "steam", "pressure_threshold", DEFAULT_STEAM_PRESSURE_THRESHOLD);
}

libopenpresso::millidegrees_t OpenpressodConfig::steamTemperature() const
{
  return toml::find_or(m_config, "steam", "temperature", DEFAULT_STEAM_TEMPERATURE);
}

libopenpresso::milligrams_p_second_t OpenpressodConfig::steamRefillFlow() const
{
  return toml::find_or(m_config, "steam", "refill_flow", DEFAULT_STEAM_REFILL_FLOW);
}

libopenpresso::millidegrees_t OpenpressodConfig::steamTemperatureWindow() const
{
  return toml::find_or(m_config, "steam", "steam_temperature_window", DEFAULT_STEAM_TEMPERATURE_WINDOW);
}

libopenpresso::PidSettings OpenpressodConfig::steamPreheatTemperatureControllerPidSettings() const
{
  return libopenpresso::PidSettings{
    .p = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "preheat_pid_settings", "p"),
    .d = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "preheat_pid_settings", "d"),
    .dTermRelax =
      toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "preheat_pid_settings", "d_relax"),
    .dFilterTime = temperatureSensorFilterTiming(),
    .i = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "preheat_pid_settings", "i"),
    .iTermRelax =
      toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "preheat_pid_settings", "i_relax"),
    .f = 0,
    .w = 0,
    .wDecay = 0,
  };
}

libopenpresso::PidSettings OpenpressodConfig::steamActiveTemperatureControllerPidSettings() const
{
  return libopenpresso::PidSettings{
    .p = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "active_pid_settings", "p"),
    .d = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "active_pid_settings", "d"),
    .dTermRelax =
      toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "active_pid_settings", "d_relax"),
    .dFilterTime = temperatureSensorFilterTiming(),
    .i = toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "active_pid_settings", "i"),
    .iTermRelax =
      toml::find<libopenpresso::pid_coeffs_t>(m_config, "steam", "active_pid_settings", "i_relax"),
    .f = 0,
    .w = 0,
    .wDecay = 0,
  };
}

std::filesystem::path OpenpressodConfig::daemonDataDirectory() const
{
  return toml::find_or(m_config, "global", "daemon_data_directory", OPENPRESSOD_DATA_DIR);
}

std::filesystem::path OpenpressodConfig::resolveDataPath(const std::filesystem::path& path) const
{
  return path.is_absolute() ? path : daemonDataDirectory() / path;
}
