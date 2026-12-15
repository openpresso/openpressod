#pragma once

#include "brew_history/brew_history_data.hpp"
#include "brew_history/brew_history_manager.hpp"
#include "config/libopenpresso_config_labels.hpp"
#include "config/openpressod_config.hpp"
#include "database/brew_history/async_repository.hpp"
#include "database/database_id.hpp"
#include "libopenpresso_core_mock.hpp"
#include "metrics/metrics_sampler.hpp"
#include "pressure_sensor_mock.hpp"
#include "service/openppressod_service_impl.hpp"
#include "temperature_sensor_mock.hpp"
#include "weight_sensor_mock.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>
#include <sqlite3.h>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <google/protobuf/util/time_util.h>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <openpresso_proto/openpresso.grpc.pb.h>

namespace openpressod::test
{

using namespace std::chrono_literals;
using google::protobuf::util::TimeUtil;
using testing::NiceMock;
using testing::Return;

class BrewHistoryManagerTest : public testing::Test {
protected:
  struct Stream {
    grpc::ClientContext context;
    std::unique_ptr<grpc::ClientReader<BrewHistoryStream>> reader;
    bool finished = false;

    Stream(OpenpressoDaemon::Stub& stub, DatabaseId brewId)
    {
      context.set_deadline(std::chrono::system_clock::now() + 5s);
      PersistentId request;
      request.set_id(brewId);
      reader = stub.getBrewHistoryEntry(&context, request);
    }

    ~Stream()
    {
      if (!finished) {
        context.TryCancel();
        reader->Finish();
      }
    }

    bool next(BrewHistoryStream& message)
    {
      return reader->Read(&message);
    }

    grpc::Status finish()
    {
      finished = true;
      return reader->Finish();
    }
  };

  static BrewProfile makeProfile(std::string name = "Espresso")
  {
    BrewProfile profile;
    profile.set_name(std::move(name));
    profile.set_temperature(93'000);
    profile.mutable_stopcondition()->set_type(StopConditionType_TotalWeight);
    profile.mutable_stopcondition()->set_value(36.5F);
    auto* step = profile.add_steps();
    step->set_targettype(BrewStepTargetType_Pressure);
    step->set_targetvalue(9.0F);
    return profile;
  }

  void SetUp() override
  {
    const auto base = std::filesystem::temp_directory_path() /
                      ("openpressod-brew-history-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    directory = base;
    for (unsigned suffix = 0; !std::filesystem::create_directory(directory); ++suffix) {
      directory = base.string() + "-" + std::to_string(suffix);
    }
    path = (directory / "history.sqlite").string();
    history = std::make_shared<db::brew_history::AsyncBrewHistoryRepository>(path);
    ON_CALL(*core, getTemperatureSensor(libopenpresso_config_labels::TEMPERATURE_SENSOR_LABEL))
      .WillByDefault(Return(std::make_shared<NiceMock<MockTemperatureSensor>>()));
    ON_CALL(*core, getPressureSensor(libopenpresso_config_labels::PRESSURE_SENSOR_LABEL))
      .WillByDefault(Return(pressure));
    ON_CALL(*core, getWeightSensor(libopenpresso_config_labels::WEIGHT_SENSOR_LABEL)).WillByDefault(Return(weight));
    ON_CALL(*pressure, getPressure()).WillByDefault(Return(8'500));
    ON_CALL(*weight, getWeight()).WillByDefault(Return(-200));
    ON_CALL(*weight, getFlowRate()).WillByDefault(Return(-300));
  }

  void startServer(const std::string& interval = "00:00:00.020")
  {
    const auto config = OpenpressodConfig::fromString("[global]\nmetrics_sampling_interval = " + interval);
    sampler = std::make_shared<MetricsSampler>(core, config);
    manager = std::make_shared<BrewHistoryManager>(sampler, history);
    service = std::make_unique<OpenpressodServiceImpl>(nullptr, manager, sampler, nullptr, history);
    grpc::ServerBuilder builder;
    builder.RegisterService(service.get());
    server = builder.BuildAndStart();
    ASSERT_NE(server, nullptr);
    stub = OpenpressoDaemon::NewStub(server->InProcessChannel(grpc::ChannelArguments{}));
  }

  DatabaseId startBrew(const BrewProfile& profile)
  {
    // Arrange for the first tick to see step zero even with an hour-long interval.
    auto sampled = std::make_shared<std::promise<void>>();
    EXPECT_CALL(*pressure, getPressure())
      .WillOnce([sampled] {
        sampled->set_value();
        return 8'500U;
      })
      .WillRepeatedly(Return(8'500U));
    sampler->setCurrentStep(0);
    const auto id = manager->startBrew(profile);
    EXPECT_EQ(std::future_status::ready, sampled->get_future().wait_for(2s));
    return id;
  }

  void shutdown()
  {
    streams.clear();
    stub.reset();
    if (server) {
      server->Shutdown(std::chrono::system_clock::now() + 2s);
      server->Wait();
    }
    server.reset();
    service.reset();
    manager.reset();
    sampler.reset();
  }

  void TearDown() override
  {
    shutdown();
    history.reset();
    std::error_code error;
    std::filesystem::remove_all(directory, error);
  }

  Stream& subscribe(DatabaseId brewId)
  {
    streams.push_back(std::make_unique<Stream>(*stub, brewId));
    return *streams.back();
  }

  std::vector<BrewHistoryStream> readToEnd(Stream& stream)
  {
    std::vector<BrewHistoryStream> messages;
    BrewHistoryStream message;
    while (stream.next(message)) {
      messages.push_back(message);
    }
    const auto status = stream.finish();
    EXPECT_TRUE(status.ok()) << status.error_message();
    return messages;
  }

  static void expectSample(const BrewHistoryStream& message, size_t step = 0)
  {
    ASSERT_TRUE(message.has_sample());
    EXPECT_EQ(8'500U, message.sample().pressure());
    EXPECT_EQ(-200, message.sample().weight());
    EXPECT_EQ(-300, message.sample().flowrate());
    EXPECT_EQ(step, message.sample().stepindex());
  }

  static void expectCompleted(const std::vector<BrewHistoryStream>& messages)
  {
    ASSERT_GE(messages.size(), 3U);
    EXPECT_TRUE(messages.front().has_brewhistorystart());
    EXPECT_TRUE(messages.back().has_brewhistorystop());
    for (size_t index = 1; index + 1 < messages.size(); ++index) {
      EXPECT_TRUE(messages[index].has_sample());
    }
  }

  std::filesystem::path directory;
  std::string path;
  std::shared_ptr<NiceMock<MockLibopenpressoCore>> core =
    std::make_shared<NiceMock<MockLibopenpressoCore>>();
  std::shared_ptr<NiceMock<MockPressureSensor>> pressure =
    std::make_shared<NiceMock<MockPressureSensor>>();
  std::shared_ptr<NiceMock<MockWeightSensor>> weight = std::make_shared<NiceMock<MockWeightSensor>>();
  std::shared_ptr<db::brew_history::AsyncBrewHistoryRepository> history;
  std::shared_ptr<MetricsSampler> sampler;
  std::shared_ptr<BrewHistoryManager> manager;
  std::unique_ptr<OpenpressodServiceImpl> service;
  std::unique_ptr<grpc::Server> server;
  std::unique_ptr<OpenpressoDaemon::Stub> stub;
  std::vector<std::unique_ptr<Stream>> streams;
};

} // namespace openpressod::test
