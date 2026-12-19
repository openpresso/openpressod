#include "async_events_dispatcher/async_events_dispatcher.hpp"
#include "brew_history/brew_history_data.hpp"
#include "brew_history/brew_history_manager.hpp"
#include "brew_profiler_mock.hpp"
#include "config/libopenpresso_config_labels.hpp"
#include "config/openpressod_config.hpp"
#include "database/brew_history/async_repository.hpp"
#include "database/brew_profiles/async_repository.hpp"
#include "http_server/http_server.hpp"
#include "libopenpresso_core_mock.hpp"
#include "logical_input_mock.hpp"
#include "metrics/metrics_sampler.hpp"
#include "pressure_sensor_mock.hpp"
#include "service/service_manager.hpp"
#include "state_manager/brew_profile_manager.hpp"
#include "state_manager/state_manager.hpp"
#include "state_manager/status_manager.hpp"
#include "state_manager/user_settings_manager.hpp"
#include "temperature_sensor_mock.hpp"
#include "weight_sensor_mock.hpp"

#include <exception>
#include <iostream>
#include <memory>
#include <utility>

#include <gmock/gmock.h>
#include <spdlog/common.h>
#include <spdlog/sinks/stdout_sinks.h>
#include <spdlog/spdlog.h>

int main(int argc, char** argv)
{
  using namespace openpressod;
  using testing::NiceMock;
  using testing::Return;

  if (argc != 2) {
    return 1;
  }
  spdlog::set_default_logger(spdlog::stderr_logger_mt("http-test"));
  spdlog::set_level(spdlog::level::debug);
  try {
    const auto config = OpenpressodConfig::fromFile(argv[1]);
    auto core = std::make_shared<NiceMock<MockLibopenpressoCore>>();
    ON_CALL(*core, getPressureSensor(libopenpresso_config_labels::PRESSURE_SENSOR_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockPressureSensor>>()));
    ON_CALL(*core, getTemperatureSensor(libopenpresso_config_labels::TEMPERATURE_SENSOR_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockTemperatureSensor>>()));
    ON_CALL(*core, getWeightSensor(libopenpresso_config_labels::WEIGHT_SENSOR_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockWeightSensor>>()));
    ON_CALL(*core, getLogicalInput(libopenpresso_config_labels::STEAM_BUTTON_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockLogicalInput>>()));
    ON_CALL(*core, getBrewProfiler(libopenpresso_config_labels::BREW_PROFILER_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockBrewProfiler>>()));

    auto stateManager = std::make_unique<StateManager>(
      core, std::make_unique<StatusManager>(core, config, nullptr), std::nullopt);
    auto sampler = std::make_shared<MetricsSampler>(core, config);
    auto profiles = std::make_shared<db::brew_profiles::AsyncBrewProfilesRepository>(":memory:");
    auto history = std::make_shared<db::brew_history::AsyncBrewHistoryRepository>(":memory:");
    const auto brewId = history->createEmptyEntry().get();
    history
      ->completeEntry(brewId,
                      {.brewStartTime = {},
                       .samplingInterval = config.metricsSamplingInterval(),
                       .profile = {},
                       .samples = {}})
      .get();
    auto historyManager = std::make_shared<BrewHistoryManager>(sampler, history);
    const auto dispatcher =
      std::make_shared<AsyncEventDispatcher>(std::move(stateManager),
                                             std::make_unique<BrewProfileManager>(config),
                                             std::make_unique<UserSettingsManager>(config),
                                             sampler,
                                             historyManager,
                                             profiles,
                                             history);
    const ServiceManager service{dispatcher, historyManager, sampler, profiles, history, config};
    std::unique_ptr<HttpServer> httpServer;
    if (config.httpEnable()) {
      httpServer = std::make_unique<HttpServer>(config, service.inProcessChannel());
    }
    std::cout << "ready\n" << std::flush;
    std::cin.get();
  }
  catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
