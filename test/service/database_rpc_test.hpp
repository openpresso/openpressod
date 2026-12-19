#pragma once

#include "async_events_dispatcher/async_events_dispatcher.hpp"
#include "brew_history/brew_history_data.hpp"
#include "brew_history/brew_history_manager.hpp"
#include "brew_profiler_mock.hpp"
#include "config/libopenpresso_config_labels.hpp"
#include "config/openpressod_config.hpp"
#include "database/brew_history/async_repository.hpp"
#include "database/brew_profile_fingerprint.hpp"
#include "database/brew_profiles/async_repository.hpp"
#include "database/brew_profiles/schema.hpp"
#include "database/database_id.hpp"
#include "leds/leds_handler.hpp"
#include "libopenpresso_core_mock.hpp"
#include "logical_input_mock.hpp"
#include "logical_output_mock.hpp"
#include "metrics/metrics_sampler.hpp"
#include "pressure_controller_mock.hpp"
#include "pressure_sensor_mock.hpp"
#include "service/openppressod_service_impl.hpp"
#include "state_manager/brew_profile_manager.hpp"
#include "state_manager/state_manager.hpp"
#include "state_manager/status_manager.hpp"
#include "state_manager/user_settings_manager.hpp"
#include "temperature_controller_mock.hpp"
#include "temperature_sensor_mock.hpp"
#include "weight_sensor_mock.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <google/protobuf/util/time_util.h>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <libopenpresso/brew_steps_data.hpp>

namespace openpressod::test
{

using namespace std::chrono_literals;
using google::protobuf::Empty;
using google::protobuf::util::TimeUtil;
using testing::_;
using testing::NiceMock;
using testing::Return;

class DatabaseRpcTest : public testing::Test {
protected:
  static BrewProfile makeProfile(std::string name = "Espresso")
  {
    BrewProfile profile;
    profile.set_name(std::move(name));
    profile.set_temperature(93'000);
    profile.mutable_stopcondition()->set_type(StopConditionType_TotalWeight);
    profile.mutable_stopcondition()->set_value(36.5F);
    auto* step = profile.add_steps();
    step->set_targettype(BrewStepTargetType_Pressure);
    step->set_targetvalue(2.5F);
    step->mutable_advancecondition()->set_type(BrewStepAdvanceConditionType_StepTime);
    step->mutable_advancecondition()->set_value(5.5F);
    step = profile.add_steps();
    step->set_targettype(BrewStepTargetType_FlowRate);
    step->set_targetvalue(2.25F);
    return profile;
  }

  static CompletedBrewHistoryEntry makeEntry(std::chrono::milliseconds start = 100s + 123ms,
                                             BrewProfile profile = makeProfile())
  {
    return {
      .brewStartTime = std::chrono::system_clock::time_point{start},
      .samplingInterval = 10ms,
      .profile = std::move(profile),
      .samples = {{8'500, -200, -300, 1}, {9'000, 36'000, 2'100, 0}},
    };
  }

  static std::vector<DatabaseId> ids(const BrewProfilesSearchResult& result)
  {
    std::vector<DatabaseId> resultIds;
    for (const auto& profile : result.profiles()) {
      resultIds.push_back(profile.id());
    }
    return resultIds;
  }

  static std::vector<DatabaseId> ids(const BrewHistorySearchResult& result)
  {
    std::vector<DatabaseId> resultIds;
    for (const auto& entry : result.entries()) {
      resultIds.push_back(entry.id());
    }
    return resultIds;
  }

  void SetUp() override
  {
    const auto base = std::filesystem::temp_directory_path() /
                      ("openpressod-service-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    directory = base;
    for (unsigned suffix = 0; !std::filesystem::create_directory(directory); ++suffix) {
      directory = base.string() + "-" + std::to_string(suffix);
    }
    profilesPath = (directory / "profiles.sqlite").string();
    historyPath = (directory / "history.sqlite").string();
    profiles = std::make_shared<db::brew_profiles::AsyncBrewProfilesRepository>(profilesPath);
    history = std::make_shared<db::brew_history::AsyncBrewHistoryRepository>(historyPath);
    auto steamInput = std::make_shared<NiceMock<MockLogicalInput>>();
    auto steamController = std::make_shared<NiceMock<MockTemperatureController>>();
    auto weight = std::make_shared<NiceMock<MockWeightSensor>>();
    auto pressure = std::make_shared<NiceMock<MockPressureSensor>>();
    auto temperature = std::make_shared<NiceMock<MockTemperatureSensor>>();
    auto led = std::make_shared<NiceMock<MockLogicalOutput>>();
    ON_CALL(*core, getLogicalInput(libopenpresso_config_labels::STEAM_BUTTON_LABEL)).WillByDefault(Return(steamInput));
    ON_CALL(*core, getBrewProfiler(libopenpresso_config_labels::BREW_PROFILER_LABEL)).WillByDefault(Return(profiler));
    ON_CALL(*core, getTemperatureController(libopenpresso_config_labels::BREW_TEMPERATURE_CONTROLLER_LABEL))
      .WillByDefault(Return(brewController));
    ON_CALL(*core, getTemperatureController(libopenpresso_config_labels::STEAM_CONTROLLER_LABEL))
      .WillByDefault(Return(steamController));
    ON_CALL(*core, getWeightSensor(libopenpresso_config_labels::WEIGHT_SENSOR_LABEL)).WillByDefault(Return(weight));
    ON_CALL(*core, getPressureSensor(libopenpresso_config_labels::PRESSURE_SENSOR_LABEL))
      .WillByDefault(Return(pressure));
    ON_CALL(*core, getTemperatureSensor(libopenpresso_config_labels::TEMPERATURE_SENSOR_LABEL))
      .WillByDefault(Return(temperature));
    ON_CALL(*core, getLogicalOutput(_)).WillByDefault(Return(led));
    ON_CALL(*core, getLogicalOutput(libopenpresso_config_labels::VALVE_DRIVER_LABEL)).WillByDefault(Return(valve));
    ON_CALL(*core, getPressureController(libopenpresso_config_labels::PRESSURE_CONTROLLER_LABEL))
      .WillByDefault(Return(pump));
    ON_CALL(*profiler, activate()).WillByDefault([this] { profilerActive = true; });
    ON_CALL(*profiler, deactivate()).WillByDefault([this] {
      if (!profilerActive) {
        return;
      }
      profilerCallback(MockBrewProfiler::stopped_flag_t{});
      profilerActive = false;
    });
    ON_CALL(*profiler, isActive()).WillByDefault([this] { return profilerActive; });
    ON_CALL(*profiler, registerStepChangeCallback(_)).WillByDefault([this](const auto& callback) {
      profilerCallback = callback;
      return libopenpresso::callback_descriptor_t{};
    });

    auto config =
      OpenpressodConfig::fromString("[global]\ndaemon_data_directory = '" + directory.string() + "'\n");
    auto leds = std::make_unique<LedsHandler>(core);
    auto status = std::make_unique<StatusManager>(core, config, std::move(leds));
    auto state = std::make_unique<StateManager>(core, std::move(status), std::nullopt);
    auto profileManager = std::make_unique<BrewProfileManager>(config);
    profileManager->loadDefaultProfile();
    auto settings = std::make_unique<UserSettingsManager>(config);
    settings->loadDefaultSettings();
    settings->applySettings(*state);
    sampler = std::make_shared<MetricsSampler>(core, config);
    historyManager = std::make_shared<BrewHistoryManager>(sampler, history);
    dispatcher = std::make_shared<AsyncEventDispatcher>(
      std::move(state), std::move(profileManager), std::move(settings), sampler, historyManager, profiles, history);
    service =
      std::make_unique<OpenpressodServiceImpl>(dispatcher, historyManager, sampler, profiles, history);
    grpc::ServerBuilder builder;
    builder.RegisterService(service.get());
    server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);
    stub = OpenpressoDaemon::NewStub(server->InProcessChannel(grpc::ChannelArguments{}));
  }

  void waitForStepZeroSample()
  {
    std::promise<void> sampled;
    const auto id = sampler->addConsumer([&sampled, sent = false](const MetricsSample& sample) mutable {
      if (!sent && sample.step == 0) {
        sent = true;
        sampled.set_value();
      }
    });
    EXPECT_EQ(std::future_status::ready, sampled.get_future().wait_for(2s));
    sampler->removeConsumer(id);
  }

  void TearDown() override
  {
    stub.reset();
    if (server) {
      server->Shutdown(std::chrono::system_clock::now() + 2s);
      server->Wait();
    }
    server.reset();
    service.reset();
    dispatcher.reset();
    historyManager.reset();
    sampler.reset();
    profiles.reset();
    history.reset();
    std::error_code error;
    std::filesystem::remove_all(directory, error);
  }

  template <typename Request, typename Response>
  grpc::Status rpc(
    grpc::Status (OpenpressoDaemon::Stub::*method)(grpc::ClientContext*, const Request&, Response*),
    const Request& request,
    Response& response)
  {
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + 2s);
    return (stub.get()->*method)(&context, request, &response);
  }

  void sql(const std::string& path, const std::string& statement)
  {
    sqlite3* connection = nullptr;
    ASSERT_EQ(SQLITE_OK, sqlite3_open(path.c_str(), &connection));
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> guard(connection, sqlite3_close);
    ASSERT_EQ(SQLITE_OK, sqlite3_exec(connection, statement.c_str(), nullptr, nullptr, nullptr))
      << sqlite3_errmsg(connection);
  }

  DatabaseId createProfile(const BrewProfile& profile)
  {
    PersistentId response;
    const auto status = rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, profile, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response.id();
  }

  PersistentBrewProfile getProfile(DatabaseId id)
  {
    PersistentId request;
    request.set_id(id);
    PersistentBrewProfile response;
    const auto status = rpc(&OpenpressoDaemon::Stub::getPersistentBrewProfile, request, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response;
  }

  grpc::Status updateProfile(DatabaseId id, const BrewProfile& profile)
  {
    UpdatePersistentProfile request;
    request.set_id(id);
    *request.mutable_profile() = profile;
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::updatePersistentBrewProfile, request, response);
  }

  grpc::Status deleteProfile(DatabaseId id)
  {
    return deleteProfiles({id});
  }

  grpc::Status deleteProfiles(std::initializer_list<DatabaseId> ids)
  {
    PersistentIdList request;
    request.mutable_id()->Add(ids.begin(), ids.end());
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::deletePersistentBrewProfiles, request, response);
  }

  BrewProfilesSearchResult findProfiles(const FindBrewProfiles& query = {})
  {
    BrewProfilesSearchResult response;
    const auto status = rpc(&OpenpressoDaemon::Stub::findPersistentBrewProfiles, query, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response;
  }

  DatabaseId createEntry(const CompletedBrewHistoryEntry& entry)
  {
    const auto id = history->createEmptyEntry().get();
    history->completeEntry(id, entry).get();
    return id;
  }

  BrewHistorySearchResult findHistory(const FindBrewHistory& query = {})
  {
    BrewHistorySearchResult response;
    const auto status = rpc(&OpenpressoDaemon::Stub::findBrewHistory, query, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response;
  }

  grpc::Status removeEntry(DatabaseId id)
  {
    return removeEntries({id});
  }

  grpc::Status removeEntries(std::initializer_list<DatabaseId> ids)
  {
    PersistentIdList request;
    request.mutable_id()->Add(ids.begin(), ids.end());
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::removeBrewHistoryEntries, request, response);
  }

  std::pair<grpc::Status, std::vector<BrewHistoryStream>> readEntry(DatabaseId id)
  {
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + 2s);
    PersistentId request;
    request.set_id(id);
    auto reader = stub->getBrewHistoryEntry(&context, request);
    std::vector<BrewHistoryStream> messages;
    BrewHistoryStream message;
    while (reader->Read(&message)) {
      messages.push_back(message);
    }
    return {reader->Finish(), std::move(messages)};
  }

  grpc::Status activateProfile(DatabaseId id)
  {
    ActivateBrewProfile request;
    request.set_persistentid(id);
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::setActiveBrewProfile, request, response);
  }

  ActiveBrewProfile getActiveProfile()
  {
    ActiveBrewProfile response;
    const auto status = rpc(&OpenpressoDaemon::Stub::getActiveBrewProfile, Empty{}, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response;
  }

  BrewState getBrewState()
  {
    BrewState response;
    const auto status = rpc(&OpenpressoDaemon::Stub::getBrewState, Empty{}, response);
    EXPECT_TRUE(status.ok()) << status.error_message();
    return response;
  }

  grpc::Status startBrew(bool flush = false)
  {
    Empty response;
    if (flush) {
      return rpc(&OpenpressoDaemon::Stub::startFlush, Empty{}, response);
    }
    return rpc(&OpenpressoDaemon::Stub::startBrew, Empty{}, response);
  }

  grpc::Status stopBrew()
  {
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::stop, Empty{}, response);
  }

  grpc::Status setSteam(bool enabled)
  {
    SteamModeState request;
    request.set_isactive(enabled);
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::setSteamModeState, request, response);
  }

  grpc::Status setFlushPressure(uint32_t pressure)
  {
    UserSettings settings;
    settings.set_flushpressure(pressure);
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::setUserSettings, settings, response);
  }

  grpc::Status setPower(bool enabled)
  {
    PowerState request;
    request.set_value(enabled);
    Empty response;
    return rpc(&OpenpressoDaemon::Stub::setPowerState, request, response);
  }

  std::shared_ptr<NiceMock<MockLibopenpressoCore>> core =
    std::make_shared<NiceMock<MockLibopenpressoCore>>();
  std::shared_ptr<NiceMock<MockBrewProfiler>> profiler = std::make_shared<NiceMock<MockBrewProfiler>>();
  std::shared_ptr<NiceMock<MockPressureController>> pump =
    std::make_shared<NiceMock<MockPressureController>>();
  std::shared_ptr<NiceMock<MockLogicalOutput>> valve = std::make_shared<NiceMock<MockLogicalOutput>>();
  bool profilerActive = false;
  MockBrewProfiler::callback_t profilerCallback;
  std::shared_ptr<NiceMock<MockTemperatureController>> brewController =
    std::make_shared<NiceMock<MockTemperatureController>>();
  std::shared_ptr<MetricsSampler> sampler;
  std::shared_ptr<BrewHistoryManager> historyManager;
  std::shared_ptr<AsyncEventDispatcher> dispatcher;
  std::filesystem::path directory;
  std::string profilesPath;
  std::string historyPath;
  std::shared_ptr<db::brew_profiles::AsyncBrewProfilesRepository> profiles;
  std::shared_ptr<db::brew_history::AsyncBrewHistoryRepository> history;
  std::unique_ptr<OpenpressodServiceImpl> service;
  std::unique_ptr<grpc::Server> server;
  std::unique_ptr<OpenpressoDaemon::Stub> stub;
};

} // namespace openpressod::test
