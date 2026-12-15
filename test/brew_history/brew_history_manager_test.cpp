#include "brew_history_manager_test.hpp"

#include <future>

namespace openpressod::test
{

TEST_F(BrewHistoryManagerTest, StreamsStartMetadataProfileAndLiveSamplesWithStepChanges)
{
  startServer();
  auto profile = makeProfile();
  const auto expectedProfile = profile.SerializeAsString();
  const auto before = std::chrono::system_clock::now();
  const auto id = startBrew(profile);
  profile.set_name("Edited after starting");
  auto& stream = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(stream.next(message));
  ASSERT_TRUE(message.has_brewhistorystart());
  const auto& start = message.brewhistorystart();
  EXPECT_EQ(20'000'000, TimeUtil::DurationToNanoseconds(start.samplinginterval()));
  const auto started = std::chrono::nanoseconds{TimeUtil::TimestampToNanoseconds(start.startpoint())};
  EXPECT_GE(started, before.time_since_epoch());
  EXPECT_LE(started, std::chrono::system_clock::now().time_since_epoch());
  EXPECT_EQ(expectedProfile, start.profile().SerializeAsString());
  ASSERT_TRUE(stream.next(message));
  expectSample(message);

  sampler->setCurrentStep(3);
  do {
    ASSERT_TRUE(stream.next(message));
    ASSERT_TRUE(message.has_sample());
  } while (message.sample().stepindex() != 3);
  expectSample(message, 3);
  manager->stopBrew();
  const auto tail = readToEnd(stream);
  ASSERT_FALSE(tail.empty());
  EXPECT_TRUE(tail.back().has_brewhistorystop());
  for (size_t index = 0; index + 1 < tail.size(); ++index) {
    expectSample(tail[index], 3);
  }
}

TEST_F(BrewHistoryManagerTest, LateSubscriberReceivesTheSameBufferedPrefixThenLiveSamples)
{
  startServer();
  const auto id = startBrew(makeProfile());
  auto& first = subscribe(id);
  std::vector<BrewHistoryStream> prefix(4);
  for (auto& message : prefix) {
    ASSERT_TRUE(first.next(message));
  }
  auto& late = subscribe(id);
  BrewHistoryStream message;
  for (const auto& expected : prefix) {
    ASSERT_TRUE(late.next(message));
    EXPECT_EQ(expected.SerializeAsString(), message.SerializeAsString());
  }
  sampler->setCurrentStep(2);
  do {
    ASSERT_TRUE(late.next(message));
    ASSERT_TRUE(message.has_sample());
  } while (message.sample().stepindex() != 2);
  manager->stopBrew();
  const auto firstTail = readToEnd(first);
  const auto lateTail = readToEnd(late);
  ASSERT_FALSE(firstTail.empty());
  ASSERT_FALSE(lateTail.empty());
  EXPECT_TRUE(firstTail.back().has_brewhistorystop());
  EXPECT_TRUE(lateTail.back().has_brewhistorystop());
}

TEST_F(BrewHistoryManagerTest, StopPersistsExactlyTheSamplesDeliveredToLiveSubscribers)
{
  startServer();
  const auto profile = makeProfile();
  const auto id = startBrew(profile);
  auto& live = subscribe(id);
  std::vector<BrewHistoryStream> messages(3);
  for (auto& message : messages) {
    ASSERT_TRUE(live.next(message));
  }
  sampler->setCurrentStep(4);
  BrewHistoryStream message;
  do {
    ASSERT_TRUE(live.next(message));
    ASSERT_TRUE(message.has_sample());
    messages.push_back(message);
  } while (message.sample().stepindex() != 4);
  manager->stopBrew();
  auto tail = readToEnd(live);
  messages.insert(messages.end(), tail.begin(), tail.end());
  expectCompleted(messages);
  EXPECT_EQ(1U, messages.back().brewhistorystop().generation());

  // Subscribing is queued after stop, so the history lookup must observe the completed write.
  const auto replay = readToEnd(subscribe(id));
  ASSERT_EQ(messages.size(), replay.size());
  expectCompleted(replay);
  EXPECT_EQ(profile.SerializeAsString(), replay.front().brewhistorystart().profile().SerializeAsString());
  EXPECT_EQ(TimeUtil::TimestampToMilliseconds(messages.front().brewhistorystart().startpoint()),
            TimeUtil::TimestampToMilliseconds(replay.front().brewhistorystart().startpoint()));
  EXPECT_EQ(messages.front().brewhistorystart().samplinginterval().SerializeAsString(),
            replay.front().brewhistorystart().samplinginterval().SerializeAsString());
  for (size_t index = 1; index < messages.size(); ++index) {
    EXPECT_EQ(messages[index].SerializeAsString(), replay[index].SerializeAsString());
  }
}

TEST_F(BrewHistoryManagerTest, StopBeforeStepZeroStreamsAndPersistsNoSamples)
{
  startServer();
  const auto id = manager->startBrew(makeProfile());
  auto& live = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(live.next(message));
  ASSERT_TRUE(message.has_brewhistorystart());

  manager->stopBrew();
  const auto tail = readToEnd(live);
  ASSERT_EQ(1U, tail.size());
  EXPECT_TRUE(tail.front().has_brewhistorystop());

  const auto replay = readToEnd(subscribe(id));
  ASSERT_EQ(2U, replay.size());
  EXPECT_TRUE(replay.front().has_brewhistorystart());
  EXPECT_TRUE(replay.back().has_brewhistorystop());
}

TEST_F(BrewHistoryManagerTest, CancellingOneActiveSubscriberLeavesOtherSubscribersAndSamplingRunning)
{
  startServer();
  const auto id = startBrew(makeProfile());
  auto& cancelled = subscribe(id);
  auto& live = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(cancelled.next(message));
  ASSERT_TRUE(cancelled.next(message));
  ASSERT_TRUE(live.next(message));
  ASSERT_TRUE(live.next(message));
  cancelled.context.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, cancelled.finish().error_code());
  sampler->setCurrentStep(5);
  do {
    ASSERT_TRUE(live.next(message));
    ASSERT_TRUE(message.has_sample());
  } while (message.sample().stepindex() != 5);
  manager->stopBrew();
  const auto tail = readToEnd(live);
  ASSERT_FALSE(tail.empty());
  EXPECT_TRUE(tail.back().has_brewhistorystop());
}

TEST_F(BrewHistoryManagerTest, ConsecutiveBrewsResetStepSamplesAndProfileWithoutOverwritingEarlierEntries)
{
  startServer("01:00:00");
  std::vector<DatabaseId> ids;
  for (const auto* name : {"First", "Second"}) {
    sampler->setCurrentStep(MetricsSampler::NO_BREW_STEP);
    const auto id = startBrew(makeProfile(name));
    ids.push_back(id);
    manager->stopBrew();
    const auto replay = readToEnd(subscribe(id));
    ASSERT_EQ(3U, replay.size());
    expectCompleted(replay);
    expectSample(replay[1]);
    EXPECT_EQ(name, replay.front().brewhistorystart().profile().name());
  }
  const auto first = readToEnd(subscribe(ids.front()));
  ASSERT_EQ(3U, first.size());
  EXPECT_EQ("First", first.front().brewhistorystart().profile().name());
  EXPECT_EQ(2U, first.back().brewhistorystop().generation());
}

TEST_F(BrewHistoryManagerTest, MissingEntryAndCancellingTheLastSubscriberDoNotInterruptTheActiveBrew)
{
  startServer();
  const auto id = startBrew(makeProfile());
  BrewHistoryStream message;
  auto& missing = subscribe(id + 1);
  EXPECT_FALSE(missing.next(message));
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, missing.finish().error_code());

  auto& first = subscribe(id);
  ASSERT_TRUE(first.next(message));
  const auto start = message.SerializeAsString();
  ASSERT_TRUE(first.next(message));
  const auto firstSample = message.SerializeAsString();
  first.context.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, first.finish().error_code());

  sampler->setCurrentStep(7);
  auto& reconnected = subscribe(id);
  ASSERT_TRUE(reconnected.next(message));
  EXPECT_EQ(start, message.SerializeAsString());
  ASSERT_TRUE(reconnected.next(message));
  EXPECT_EQ(firstSample, message.SerializeAsString());
  do {
    ASSERT_TRUE(reconnected.next(message));
    ASSERT_TRUE(message.has_sample());
  } while (message.sample().stepindex() != 7);
  manager->stopBrew();
  const auto tail = readToEnd(reconnected);
  ASSERT_FALSE(tail.empty());
  EXPECT_TRUE(tail.back().has_brewhistorystop());
}

TEST_F(BrewHistoryManagerTest, DestructionStopsAnActiveSamplerWithoutWaitingForTheNextTick)
{
  startServer("01:00:00");
  const auto id = startBrew(makeProfile());
  auto& stream = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(stream.next(message));
  ASSERT_TRUE(stream.next(message));
  expectSample(message);
  // Exercise destruction while sampling, with no explicit stopBrew call.
  const auto before = std::chrono::steady_clock::now();
  shutdown();
  EXPECT_LT(std::chrono::steady_clock::now() - before, 2s);
}

TEST_F(BrewHistoryManagerTest, StopReturnsWhileHistoryCommitIsBlocked)
{
  startServer();
  const auto id = startBrew(makeProfile());
  auto& live = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(live.next(message));
  std::promise<void> release;
  history->get(id, [ready = release.get_future()](auto&&) { ready.wait(); });
  auto stopped = std::async(std::launch::async, [this] { manager->stopBrew(); });
  EXPECT_EQ(std::future_status::ready, stopped.wait_for(2s));
  release.set_value();
  stopped.get();
  const auto tail = readToEnd(live);
  ASSERT_FALSE(tail.empty());
  EXPECT_EQ(1U, tail.back().brewhistorystop().generation());
  EXPECT_EQ(1U, history->get(id).get().generation);
}

TEST_F(BrewHistoryManagerTest, CancelledHistoryReadCanFinishAfterManagerShutdown)
{
  startServer();
  const auto id = startBrew(makeProfile());
  manager->stopBrew();
  expectCompleted(readToEnd(subscribe(id)));

  // Hold the repository queue until the cancelled stream has been removed.
  std::promise<void> release;
  history->get(id, [ready = release.get_future()](auto&&) { ready.wait(); });
  auto& stream = subscribe(id);
  stream.context.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, stream.finish().error_code());
  shutdown();
  release.set_value();
  EXPECT_EQ("Espresso", history->get(id).get().profile.name());
}

TEST_F(BrewHistoryManagerTest, CompletedHistoryCanBeReadWhileAnotherBrewIsActive)
{
  startServer("01:00:00");
  const auto completedId = startBrew(makeProfile("Completed"));
  manager->stopBrew();
  const auto activeId = startBrew(makeProfile("Active"));
  const auto completed = readToEnd(subscribe(completedId));
  ASSERT_EQ(3U, completed.size());
  EXPECT_EQ("Completed", completed.front().brewhistorystart().profile().name());
  auto& active = subscribe(activeId);
  BrewHistoryStream message;
  ASSERT_TRUE(active.next(message));
  ASSERT_TRUE(message.has_brewhistorystart());
  EXPECT_EQ("Active", message.brewhistorystart().profile().name());
  ASSERT_TRUE(active.next(message));
  expectSample(message);
  manager->stopBrew();
  ASSERT_TRUE(active.next(message));
  EXPECT_TRUE(message.has_brewhistorystop());
  EXPECT_TRUE(readToEnd(active).empty());
}

TEST_F(BrewHistoryManagerTest, BrewWithoutSubscribersIsPersistedAndSurvivesRepositoryReopening)
{
  startServer("01:00:00");
  const auto profile = makeProfile();
  const auto id = startBrew(profile);
  manager->stopBrew();
  // Destruction drains the manager queue; reopening must wait for the repository queue as well.
  shutdown();
  history.reset();
  history = std::make_shared<db::brew_history::AsyncBrewHistoryRepository>(path);
  const auto entry = history->get(id).get();
  EXPECT_EQ(profile.SerializeAsString(), entry.profile.SerializeAsString());
  EXPECT_EQ(1h, entry.samplingInterval);
  ASSERT_EQ(1U, entry.samples.size());
  EXPECT_EQ(8'500U, entry.samples.front().pressure);
  EXPECT_EQ(-200, entry.samples.front().weight);
  EXPECT_EQ(-300, entry.samples.front().flowRate);
  EXPECT_EQ(0U, entry.samples.front().step);
  startServer();
  const auto replay = readToEnd(subscribe(id));
  ASSERT_EQ(3U, replay.size());
  expectCompleted(replay);
  EXPECT_EQ(TimeUtil::NanosecondsToDuration(3'600'000'000'000).SerializeAsString(),
            replay.front().brewhistorystart().samplinginterval().SerializeAsString());
}

TEST_F(BrewHistoryManagerTest, ActiveAndCompletedEntriesKeepRepositoryIdsAboveUint32Range)
{
  sqlite3* connection = nullptr;
  ASSERT_EQ(SQLITE_OK, sqlite3_open(path.c_str(), &connection));
  const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(connection, sqlite3_close);
  ASSERT_EQ(SQLITE_OK,
            sqlite3_exec(
              database.get(),
              "INSERT INTO sqlite_sequence(name, seq) VALUES ('brew_history_entries', 4294967295)",
              nullptr,
              nullptr,
              nullptr));
  startServer("01:00:00");
  const auto id = startBrew(makeProfile());
  ASSERT_GT(id, std::numeric_limits<uint32_t>::max());
  auto& live = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(live.next(message));
  EXPECT_TRUE(message.has_brewhistorystart());
  ASSERT_TRUE(live.next(message));
  expectSample(message);
  manager->stopBrew();
  ASSERT_TRUE(live.next(message));
  EXPECT_TRUE(message.has_brewhistorystop());
  EXPECT_TRUE(readToEnd(live).empty());
  const auto replay = readToEnd(subscribe(id));
  ASSERT_EQ(3U, replay.size());
  expectCompleted(replay);
}

TEST_F(BrewHistoryManagerTest, MetricsSubscribersShareReadingsWithHistoryAcrossCancellation)
{
  ON_CALL(*pressure, getPressure()).WillByDefault([value = std::make_shared<unsigned>()] {
    return ++*value;
  });
  startServer();

  grpc::ClientContext firstContext;
  grpc::ClientContext secondContext;
  const auto deadline = std::chrono::system_clock::now() + 5s;
  firstContext.set_deadline(deadline);
  secondContext.set_deadline(deadline);
  auto first = stub->metrics(&firstContext, {});
  auto second = stub->metrics(&secondContext, {});
  Metrics a;
  Metrics b;
  ASSERT_TRUE(first->Read(&a));
  ASSERT_TRUE(second->Read(&b));
  EXPECT_FALSE(a.has_pidmetrics());
  EXPECT_TRUE(a.has_brewtimer());

  const auto id = manager->startBrew(makeProfile());
  auto& live = subscribe(id);
  BrewHistoryStream message;
  ASSERT_TRUE(live.next(message));
  ASSERT_TRUE(message.has_brewhistorystart());
  // Leave the sampler in preparation for a full tick, then skip straight to step 1.
  ASSERT_TRUE(first->Read(&a));
  sampler->setCurrentStep(1);
  ASSERT_TRUE(live.next(message));
  ASSERT_TRUE(message.has_sample());
  EXPECT_EQ(1U, message.sample().stepindex());
  while (a.pressure() < message.sample().pressure()) {
    ASSERT_TRUE(first->Read(&a));
  }
  while (b.pressure() < message.sample().pressure()) {
    ASSERT_TRUE(second->Read(&b));
  }
  EXPECT_EQ(message.sample().pressure(), a.pressure());
  EXPECT_EQ(message.sample().weight(), a.weight());
  EXPECT_EQ(message.sample().flowrate(), a.flowrate());
  EXPECT_EQ(a.SerializeAsString(), b.SerializeAsString());
  firstContext.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, first->Finish().error_code());
  ASSERT_TRUE(second->Read(&b));
  ASSERT_TRUE(live.next(message));
  ASSERT_TRUE(message.has_sample());
  EXPECT_EQ(a.pressure() + 1, b.pressure());
  EXPECT_EQ(message.sample().pressure(), b.pressure());
  sampler->setCurrentStep(MetricsSampler::NO_BREW_STEP);
  manager->stopBrew();
  const auto tail = readToEnd(live);
  ASSERT_FALSE(tail.empty());
  EXPECT_TRUE(tail.back().has_brewhistorystop());
  secondContext.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, second->Finish().error_code());
}

TEST_F(BrewHistoryManagerTest, BrewEntirelyBetweenTicksHasNoSamples)
{
  startServer("01:00:00");
  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + 5s);
  auto reader = stub->metrics(&context, {});
  Metrics metrics;
  ASSERT_TRUE(reader->Read(&metrics));
  const auto id = manager->startBrew(makeProfile());
  sampler->setCurrentStep(0);
  sampler->setCurrentStep(MetricsSampler::NO_BREW_STEP);
  manager->stopBrew();
  const auto replay = readToEnd(subscribe(id));
  ASSERT_EQ(2U, replay.size());
  EXPECT_TRUE(replay.front().has_brewhistorystart());
  EXPECT_TRUE(replay.back().has_brewhistorystop());
  context.TryCancel();
  EXPECT_EQ(grpc::StatusCode::CANCELLED, reader->Finish().error_code());
}

} // namespace openpressod::test
