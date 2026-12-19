#include "database_rpc_test.hpp"

#include <fstream>

namespace openpressod::test
{

TEST_F(DatabaseRpcTest, StepZeroDuringPowerOffRecordsSamples)
{
  auto active = std::make_shared<bool>(false);
  ON_CALL(*profiler, isActive()).WillByDefault([active] { return *active; });
  EXPECT_CALL(*profiler, activate()).WillOnce([active] { *active = true; });

  PowerState power;
  power.set_value(true);
  Empty empty;
  ASSERT_TRUE(rpc(&OpenpressoDaemon::Stub::setPowerState, power, empty).ok());
  ASSERT_TRUE(rpc(&OpenpressoDaemon::Stub::startBrew, Empty{}, empty).ok());
  BrewState brew;
  ASSERT_TRUE(rpc(&OpenpressoDaemon::Stub::getBrewState, Empty{}, brew).ok());
  ASSERT_EQ(BrewStatus_Brewing, brew.status());
  ASSERT_TRUE(brew.has_brewid());

  EXPECT_CALL(*profiler, deactivate())
    .WillOnce([this, active] {
      // A profiler worker can reach step 0 while deactivation is joining it.
      profilerCallback(MockBrewProfiler::step_index_t{0});
      waitForStepZeroSample();
      profilerCallback(MockBrewProfiler::stopped_flag_t{});
      *active = false;
    })
    .WillRepeatedly(testing::DoDefault());
  power.set_value(false);
  ASSERT_TRUE(rpc(&OpenpressoDaemon::Stub::setPowerState, power, empty).ok());

  const auto [status, messages] = readEntry(brew.brewid());
  ASSERT_TRUE(status.ok()) << status.error_message();
  ASSERT_GE(messages.size(), 3U);
  EXPECT_TRUE(messages.front().has_brewhistorystart());
  EXPECT_TRUE(messages[1].has_sample());
  EXPECT_TRUE(messages.back().has_brewhistorystop());
}

TEST_F(DatabaseRpcTest, BrewAndFlushPublishTheSameStateToQueriesAndSubscribers)
{
  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + 5s);
  auto events = stub->events(&context, Empty{});
  Event event;
  const auto expectState = [&](BrewStatus status, std::optional<DatabaseId> id) {
    const auto snapshot = getBrewState();
    EXPECT_EQ(status, snapshot.status());
    EXPECT_EQ(id.has_value(), snapshot.has_brewid());
    if (id) {
      EXPECT_EQ(*id, snapshot.brewid());
    }
    do {
      ASSERT_TRUE(events->Read(&event));
      ASSERT_FALSE(event.has_brewhistorychanged());
      ASSERT_FALSE(event.has_brewprogress());
    } while (!event.has_brewstate());
    EXPECT_EQ(snapshot.SerializeAsString(), event.brewstate().SerializeAsString());
  };

  expectState(BrewStatus_DISABLED, std::nullopt);
  do {
    ASSERT_TRUE(events->Read(&event));
  } while (!event.has_brewhistorychanged());
  EXPECT_EQ(0U, event.brewhistorychanged().generation());
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_TRUE(startBrew().ok());
  const auto firstId = getBrewState().brewid();
  expectState(BrewStatus_Brewing, firstId);
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew().error_code());
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew(true).error_code());
  ASSERT_TRUE(stopBrew().ok());
  expectState(BrewStatus_DISABLED, firstId);
  ASSERT_TRUE(events->Read(&event));
  ASSERT_TRUE(event.has_brewhistorychanged());
  EXPECT_EQ((std::vector<DatabaseId>{firstId}), ids(findHistory()));

  ASSERT_TRUE(startBrew(true).ok());
  expectState(BrewStatus_Flushing, std::nullopt);
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew(true).error_code());
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew().error_code());
  ASSERT_TRUE(stopBrew().ok());
  ASSERT_TRUE(stopBrew().ok());
  expectState(BrewStatus_DISABLED, std::nullopt);

  grpc::ClientContext lateContext;
  lateContext.set_deadline(std::chrono::system_clock::now() + 3s);
  auto late = stub->events(&lateContext, Empty{});
  do {
    ASSERT_TRUE(late->Read(&event));
  } while (!event.has_brewstate());
  EXPECT_EQ(BrewStatus_DISABLED, event.brewstate().status());
  EXPECT_FALSE(event.brewstate().has_brewid());
  do {
    ASSERT_TRUE(late->Read(&event));
  } while (!event.has_brewhistorychanged());
  EXPECT_EQ(1U, event.brewhistorychanged().generation());
  lateContext.TryCancel();
  late->Finish();

  ASSERT_TRUE(startBrew().ok());
  const auto secondId = getBrewState().brewid();
  EXPECT_EQ(firstId + 1, secondId);
  expectState(BrewStatus_Brewing, secondId);
  EXPECT_CALL(*profiler, deactivate()).WillOnce([this] { profilerActive = false; }).WillRepeatedly(testing::DoDefault());
  profilerCallback(MockBrewProfiler::stopped_flag_t{});
  expectState(BrewStatus_DISABLED, secondId);
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_brewhistorychanged());
  EXPECT_EQ(2, findHistory().entries_size());
  context.TryCancel();
  events->Finish();
}

TEST_F(DatabaseRpcTest, FlushUsesConfiguredPressureAndReleasesValveAfterPumpOnShutdown)
{
  ASSERT_TRUE(setPower(true).ok());
  EXPECT_CALL(*pump, setTargetPressure(_)).Times(0);
  ASSERT_TRUE(startBrew().ok());
  ASSERT_TRUE(setFlushPressure(7'500).ok());
  ASSERT_TRUE(stopBrew().ok());
  testing::Mock::VerifyAndClearExpectations(pump.get());

  testing::InSequence order;
  EXPECT_CALL(*valve, activate());
  EXPECT_CALL(*valve, setState(true));
  EXPECT_CALL(*pump, setTargetPressure(7'500));
  EXPECT_CALL(*pump, activate());
  EXPECT_CALL(*pump, setTargetPressure(8'000));
  EXPECT_CALL(*pump, deactivate());
  EXPECT_CALL(*valve, deactivate());
  ASSERT_TRUE(startBrew(true).ok());
  ASSERT_TRUE(setFlushPressure(8'000).ok());
  // Fixture teardown destroys the dispatcher with the flush still running.
}

TEST_F(DatabaseRpcTest, RejectedStartsPreserveStateAndDoNotAllocateHistory)
{
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew().error_code());
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew(true).error_code());
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_TRUE(setSteam(true).ok());
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew().error_code());
  EXPECT_EQ(grpc::StatusCode::ABORTED, startBrew(true).error_code());
  EXPECT_EQ(BrewStatus_DISABLED, getBrewState().status());
  ASSERT_TRUE(setSteam(false).ok());
  ASSERT_TRUE(startBrew(true).ok());
  EXPECT_EQ(grpc::StatusCode::ABORTED, setSteam(true).error_code());
  ASSERT_TRUE(setPower(false).ok());
  EXPECT_EQ(BrewStatus_DISABLED, getBrewState().status());
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_TRUE(startBrew().ok());
  EXPECT_EQ(1U, getBrewState().brewid());
}

TEST_F(DatabaseRpcTest, JoinsProfilerThroughStoppedCallbackBeforeStartingAnotherBrew)
{
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_TRUE(startBrew().ok());
  const auto firstId = getBrewState().brewid();
  {
    testing::InSequence join;
    EXPECT_CALL(*profiler, deactivate()).WillOnce([this] {
      dispatcher->startBrew(); // This command is queued before the worker delivers its final
                               // callbacks.
      profilerCallback(MockBrewProfiler::step_index_t{0});
      waitForStepZeroSample();
      profilerCallback(MockBrewProfiler::stopped_flag_t{});
      profilerActive = false;
    });
    EXPECT_CALL(*profiler, activate());
  }
  ASSERT_TRUE(stopBrew().ok());
  EXPECT_EQ(firstId, getBrewState().brewid());
  ASSERT_TRUE(startBrew().ok());
  const auto state = getBrewState();
  EXPECT_EQ(BrewStatus_Brewing, state.status());
  EXPECT_NE(firstId, state.brewid());
  testing::Mock::VerifyAndClearExpectations(profiler.get());
  ASSERT_TRUE(stopBrew().ok());
  ASSERT_EQ(BrewStatus_DISABLED, getBrewState().status());
  ASSERT_TRUE(readEntry(state.brewid()).first.ok());
  EXPECT_FALSE(history->get(firstId).get().samples.empty());
  EXPECT_TRUE(history->get(state.brewid()).get().samples.empty());
}

TEST_F(DatabaseRpcTest, SavedSettingsUseConfiguredFlushPressureUntilExplicitlyOverridden)
{
  const auto config =
    OpenpressodConfig::fromString("[global]\ndaemon_data_directory = '" + directory.string() +
                                  "'\n[brew]\nflush_pressure = 4500");
  UserSettingsManager settings(config);
  std::ofstream(config.userSettingsPath()) << R"({"steamTemperature":120000})";
  settings.loadSavedSettings();
  EXPECT_EQ(120'000, settings.getSettings().steamtemperature());
  EXPECT_EQ(4'500U, settings.getSettings().flushpressure());
  std::ofstream(config.userSettingsPath()) << R"({"steamTemperature":120000,"flushPressure":0})";
  settings.loadSavedSettings();
  EXPECT_EQ(0U, settings.getSettings().flushpressure());
}

TEST_F(DatabaseRpcTest, BrewIdAllocationFailureTerminates)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  sql(historyPath,
      "CREATE TRIGGER reject_brew BEFORE INSERT ON brew_history_entries "
      "BEGIN SELECT RAISE(ABORT, 'brew id allocation failed'); END");
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_DEATH(startBrew(), "brew id allocation failed");
}

TEST_F(DatabaseRpcTest, BrewHistoryCompletionFailureTerminates)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  sql(historyPath,
      "CREATE TRIGGER reject_completion BEFORE UPDATE ON brew_history_entries "
      "BEGIN SELECT RAISE(ABORT, 'brew history save failed'); END");
  ASSERT_TRUE(setPower(true).ok());
  ASSERT_DEATH(
    {
      startBrew();
      stopBrew();
      readEntry(getBrewState().brewid()); // Wait for the asynchronous completion attempt.
    },
    "brew history save failed");
}

TEST_F(DatabaseRpcTest, ProfileCrudPreservesCompleteDataMetadataAnd64BitIds)
{
  sql(profilesPath, "INSERT INTO sqlite_sequence(name, seq) VALUES ('profiles', 4294967295)");
  const auto profile = makeProfile("Café 'special' ☕");
  const auto before = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  const auto id = createProfile(profile);
  ASSERT_GT(id, std::numeric_limits<uint32_t>::max());
  const auto stored = getProfile(id);
  const auto after = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  EXPECT_EQ(id, stored.id());
  EXPECT_EQ(profile.SerializeAsString(), stored.profile().SerializeAsString());
  EXPECT_GE(stored.created().seconds(), before);
  EXPECT_LE(stored.created().seconds(), after);
  EXPECT_EQ(stored.created().SerializeAsString(), stored.modified().SerializeAsString());
  const auto found = findProfiles();
  ASSERT_EQ(1, found.profiles_size());
  EXPECT_EQ(stored.SerializeAsString(), found.profiles(0).SerializeAsString());

  sql(profilesPath, "UPDATE profiles SET created_at = 100, modified_at = 200");
  auto replacement = makeProfile("Updated");
  replacement.clear_stopcondition();
  replacement.mutable_steps()->SwapElements(0, 1);
  replacement.mutable_steps()->RemoveLast();
  ASSERT_TRUE(updateProfile(id, replacement).ok());
  const auto updated = getProfile(id);
  EXPECT_EQ(id, updated.id());
  EXPECT_EQ(replacement.SerializeAsString(), updated.profile().SerializeAsString());
  EXPECT_EQ(100, updated.created().seconds());
  EXPECT_GE(updated.modified().seconds(), before);
  ASSERT_TRUE(deleteProfile(id).ok());
  EXPECT_EQ(0, findProfiles().profiles_size());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, deleteProfile(id).error_code());
}

TEST_F(DatabaseRpcTest, MissingTargetsReturnNotFoundAndDoNotStopRepositories)
{
  PersistentId request;
  request.set_id(42);
  PersistentBrewProfile response;
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND,
            rpc(&OpenpressoDaemon::Stub::getPersistentBrewProfile, request, response).error_code());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, updateProfile(42, makeProfile()).error_code());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, deleteProfile(42).error_code());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, removeEntry(42).error_code());
  const auto id = createProfile(makeProfile());
  EXPECT_EQ("Espresso", getProfile(id).profile().name());
  EXPECT_EQ(0, findHistory().entries_size());
}

TEST_F(DatabaseRpcTest, ProfileSearchForwardsFiltersPaginationAndCompleteResults)
{
  EXPECT_EQ(0, findProfiles().profiles_size());
  const auto first = createProfile(makeProfile("Espresso A"));
  const auto second = createProfile(makeProfile("Other"));
  const auto third = createProfile(makeProfile("Espresso B"));
  sql(profilesPath, "UPDATE profiles SET created_at = id * 100, modified_at = id * 200");
  EXPECT_EQ((std::vector<DatabaseId>{first, second, third}), ids(findProfiles()));
  FindBrewProfiles query;
  query.set_namepattern("espresso%");
  query.mutable_mincreated()->set_seconds(100);
  query.mutable_maxcreated()->set_seconds(300);
  query.mutable_minmodified()->set_seconds(200);
  query.mutable_maxmodified()->set_seconds(600);
  EXPECT_EQ((std::vector<DatabaseId>{first, third}), ids(findProfiles(query)));
  query.set_limit(1);
  query.set_cursor(findProfiles(query).nextpagecursor());
  const auto page = findProfiles(query);
  ASSERT_EQ(1, page.profiles_size());
  EXPECT_EQ(getProfile(third).SerializeAsString(), page.profiles(0).SerializeAsString());
  EXPECT_TRUE(page.nextpagecursor().empty());
  query.clear_cursor();
  query.set_limit(0);
  query.mutable_mincreated()->set_seconds(200);
  EXPECT_EQ((std::vector<DatabaseId>{third}), ids(findProfiles(query)));
  query.mutable_maxcreated()->set_seconds(200);
  EXPECT_EQ(0, findProfiles(query).profiles_size());
  query.mutable_maxcreated()->set_seconds(300);
  query.mutable_minmodified()->set_seconds(601);
  EXPECT_EQ(0, findProfiles(query).profiles_size());
  query.mutable_minmodified()->set_seconds(200);
  query.mutable_maxmodified()->set_seconds(599);
  EXPECT_EQ(0, findProfiles(query).profiles_size());
  query.Clear();
  query.set_namepattern("Missing");
  EXPECT_EQ(0, findProfiles(query).profiles_size());
}

TEST_F(DatabaseRpcTest, ProfileSortCursorsHandleTiesAndDeletedAnchors)
{
  const auto first = createProfile(makeProfile("Zulu"));
  const auto second = createProfile(makeProfile(R"(b: "2"\shot)"));
  const auto third = createProfile(makeProfile(R"(B: "2"\shot)"));
  auto storage = db::brew_profiles::makeStorage(profilesPath);
  const auto setDates = [&storage](DatabaseId profileId, uint64_t created, uint64_t modified) {
    auto row = storage.get<db::brew_profiles::ProfileRow>(profileId);
    row.created = created;
    row.modified = modified;
    storage.update(row);
  };
  setDates(first, 30, 20);
  setDates(second, 10, 10);
  setDates(third, 10, 30);

  const std::array sorts{
    std::pair{BrewProfileSortField_UNSPECIFIED, std::vector{first, second, third}},
    std::pair{BrewProfileSortField_DateCreated, std::vector{second, third, first}},
    std::pair{BrewProfileSortField_DateModified, std::vector{second, first, third}},
    std::pair{BrewProfileSortField_ProfileName, std::vector{second, third, first}},
  };
  for (const auto& [field, ascending] : sorts) {
    for (const auto direction : {SortDirection_Ascending, SortDirection_Descending}) {
      auto expected = ascending;
      if (direction == SortDirection_Descending) {
        std::ranges::reverse(expected);
      }
      FindBrewProfiles query;
      query.set_sortfield(field);
      query.set_sortdirection(direction);
      query.set_limit(1);
      for (const auto id : expected) {
        const auto page = findProfiles(query);
        EXPECT_EQ(std::vector{id}, ids(page));
        EXPECT_EQ(id == expected.back(), page.nextpagecursor().empty());
        query.set_cursor(page.nextpagecursor());
      }
    }
  }

  FindBrewProfiles query;
  query.set_sortfield(BrewProfileSortField_ProfileName);
  query.set_limit(1);
  const auto page = findProfiles(query);
  ASSERT_EQ(std::vector{second}, ids(page));
  ASSERT_FALSE(page.nextpagecursor().empty());
  ASSERT_TRUE(deleteProfile(second).ok());
  query.set_cursor(page.nextpagecursor());
  EXPECT_EQ(std::vector{third}, ids(findProfiles(query)));
  query.set_sortdirection(SortDirection_Ascending);
  EXPECT_EQ(std::vector{third}, ids(findProfiles(query)));
}

TEST_F(DatabaseRpcTest, DuplicateNamesAndProfilesReturnAlreadyExistsAndPreserveData)
{
  const auto profile = makeProfile();
  const auto id = createProfile(profile);
  auto original = getProfile(id);
  PersistentId response;
  auto status = rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, profile, response);
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS, status.error_code());
  EXPECT_EQ("Database unique constraint violated", status.error_message());
  auto sameName = profile;
  sameName.set_temperature(94'000);
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS,
            rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, sameName, response).error_code());

  const auto other = createProfile(makeProfile("Other"));
  original.set_generation(original.generation() + 1);
  const auto otherOriginal = getProfile(other);
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS, updateProfile(other, sameName).error_code());
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS, updateProfile(other, profile).error_code());
  EXPECT_EQ(original.SerializeAsString(), getProfile(id).SerializeAsString());
  EXPECT_EQ(otherOriginal.SerializeAsString(), getProfile(other).SerializeAsString());
  EXPECT_EQ(2, findProfiles().profiles_size());
  EXPECT_TRUE(updateProfile(other, makeProfile("Replacement")).ok());
  EXPECT_GT(createProfile(makeProfile("Accepted")), other);
}

TEST_F(DatabaseRpcTest, FingerprintOnlyConflictsReturnAlreadyExists)
{
  const auto first = createProfile(makeProfile("First"));
  const auto other = createProfile(makeProfile("Other"));
  const auto candidate = makeProfile("Distinct name");
  // Isolate the fingerprint constraint without also violating the unique name constraint.
  sql(profilesPath,
      "UPDATE profiles SET fingerprint = " +
        std::to_string(static_cast<int64_t>(db::getFingerprint(candidate))) +
        " WHERE id = " + std::to_string(first));
  const auto original = getProfile(first);
  const auto otherOriginal = getProfile(other);
  PersistentId response;
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS,
            rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, candidate, response).error_code());
  EXPECT_EQ(grpc::StatusCode::ALREADY_EXISTS, updateProfile(other, candidate).error_code());
  EXPECT_EQ(original.SerializeAsString(), getProfile(first).SerializeAsString());
  EXPECT_EQ(otherOriginal.SerializeAsString(), getProfile(other).SerializeAsString());
  EXPECT_TRUE(updateProfile(other, makeProfile("Accepted")).ok());
}

TEST_F(DatabaseRpcTest, CheckAndTriggerFailuresReturnInternalAndRollBackWrites)
{
  const auto id = createProfile(makeProfile());
  const auto original = getProfile(id);
  PersistentId response;
  EXPECT_EQ(grpc::StatusCode::INTERNAL,
            rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, makeProfile(""), response).error_code());
  EXPECT_EQ(grpc::StatusCode::INTERNAL, updateProfile(id, makeProfile("")).error_code());
  EXPECT_EQ(original.SerializeAsString(), getProfile(id).SerializeAsString());
  sql(profilesPath,
      "CREATE TRIGGER fail_step BEFORE INSERT ON steps WHEN NEW.position = 1 "
      "BEGIN SELECT RAISE(ABORT, 'injected failure'); END");
  EXPECT_EQ(
    grpc::StatusCode::INTERNAL,
    rpc(&OpenpressoDaemon::Stub::addPersistentBrewProfile, makeProfile("Rejected"), response).error_code());
  EXPECT_EQ(grpc::StatusCode::INTERNAL, updateProfile(id, makeProfile("Replacement")).error_code());
  EXPECT_EQ(original.SerializeAsString(), getProfile(id).SerializeAsString());
  EXPECT_EQ(1, findProfiles().profiles_size());
  sql(profilesPath, "DROP TRIGGER fail_step");
  EXPECT_GT(createProfile(makeProfile("Accepted")), id);
  EXPECT_TRUE(updateProfile(id, makeProfile("Replacement")).ok());
}

TEST_F(DatabaseRpcTest, HistorySearchReturnsSummariesAnd64BitIds)
{
  EXPECT_EQ(0, findHistory().entries_size());
  sql(historyPath, "INSERT INTO sqlite_sequence(name, seq) VALUES ('brew_history_entries', 4294967295)");
  const auto profile = makeProfile();
  const auto entry = makeEntry(100s + 123ms, profile);
  const auto id = createEntry(entry);
  ASSERT_GT(id, std::numeric_limits<uint32_t>::max());
  const auto result = findHistory();
  ASSERT_EQ(1, result.entries_size());
  const auto& stored = result.entries(0);
  EXPECT_EQ(id, stored.id());
  EXPECT_EQ(profile.name(), stored.profilename());
  EXPECT_EQ(100'123, TimeUtil::TimestampToMilliseconds(stored.startpoint()));
  EXPECT_EQ(10, TimeUtil::DurationToMilliseconds(stored.samplinginterval()));
  EXPECT_EQ(2U, stored.samples());
  EXPECT_EQ(entry.samples.back().weight, stored.weight());
  EXPECT_TRUE(removeEntry(id).ok());
  EXPECT_EQ(0, findHistory().entries_size());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, removeEntry(id).error_code());
}

TEST_F(DatabaseRpcTest, HistorySearchForwardsDateProfileAndPaginationFilters)
{
  const auto profile = makeProfile("Espresso");
  const auto first = createEntry(makeEntry(100s, profile));
  const auto second = createEntry(makeEntry(200s, makeProfile("Other")));
  const auto third = createEntry(makeEntry(300s, profile));
  EXPECT_EQ((std::vector<DatabaseId>{first, second, third}), ids(findHistory()));
  FindBrewHistory query;
  query.set_profilenamepattern("espresso%");
  *query.mutable_mindate() = TimeUtil::MillisecondsToTimestamp(100'000);
  *query.mutable_maxdate() = TimeUtil::MillisecondsToTimestamp(300'000);
  EXPECT_EQ((std::vector<DatabaseId>{first, third}), ids(findHistory(query)));
  query.set_limit(1);
  query.set_cursor(findHistory(query).nextpagecursor());
  EXPECT_EQ((std::vector<DatabaseId>{third}), ids(findHistory(query)));
  EXPECT_TRUE(findHistory(query).nextpagecursor().empty());
  query.clear_cursor();
  query.set_limit(0);
  *query.mutable_exactprofile() = profile;
  EXPECT_EQ((std::vector<DatabaseId>{first, third}), ids(findHistory(query)));
  query.mutable_mindate()->set_seconds(101);
  EXPECT_EQ((std::vector<DatabaseId>{third}), ids(findHistory(query)));
  query.mutable_maxdate()->set_seconds(299);
  EXPECT_EQ(0, findHistory(query).entries_size());
  query.Clear();
  *query.mutable_exactprofile() = makeProfile("Missing");
  EXPECT_EQ(0, findHistory(query).entries_size());
}

TEST_F(DatabaseRpcTest, HistorySortCursorsUseSummaryValuesAndHandleDeletedAnchors)
{
  const auto first = createEntry(makeEntry(200s, makeProfile("Zulu")));
  auto empty = makeEntry(100s, makeProfile("alpha"));
  empty.samples.clear();
  const auto second = createEntry(empty);
  auto negative = makeEntry(100s, makeProfile("Alpha"));
  negative.samplingInterval = 15ms;
  negative.samples.back().weight = -17;
  const auto third = createEntry(negative);

  const auto summaries = findHistory();
  ASSERT_EQ(3, summaries.entries_size());
  EXPECT_EQ(0U, summaries.entries(1).samples());
  EXPECT_EQ(0, summaries.entries(1).weight());

  const std::array sorts{
    std::pair{BrewHistorySortField_UNSPECIFIED, std::vector{first, second, third}},
    std::pair{BrewHistorySortField_Date, std::vector{second, third, first}},
    std::pair{BrewHistorySortField_Duration, std::vector{second, first, third}},
    std::pair{BrewHistorySortField_Weight, std::vector{third, second, first}},
    std::pair{BrewHistorySortField_ProfileName, std::vector{second, third, first}},
  };
  for (const auto& [field, ascending] : sorts) {
    for (const auto direction : {SortDirection_Ascending, SortDirection_Descending}) {
      auto expected = ascending;
      if (direction == SortDirection_Descending) {
        std::ranges::reverse(expected);
      }
      FindBrewHistory query;
      query.set_sortfield(field);
      query.set_sortdirection(direction);
      query.set_limit(1);
      for (const auto id : expected) {
        const auto page = findHistory(query);
        EXPECT_EQ(std::vector{id}, ids(page));
        EXPECT_EQ(id == expected.back(), page.nextpagecursor().empty());
        query.set_cursor(page.nextpagecursor());
      }
    }
  }

  FindBrewHistory query;
  query.set_sortfield(BrewHistorySortField_Date);
  query.set_limit(1);
  const auto page = findHistory(query);
  ASSERT_EQ(std::vector{second}, ids(page));
  ASSERT_FALSE(page.nextpagecursor().empty());
  ASSERT_TRUE(removeEntry(second).ok());
  query.set_cursor(page.nextpagecursor());
  EXPECT_EQ(std::vector{third}, ids(findHistory(query)));
}

TEST_F(DatabaseRpcTest, RemovingCompletedEntriesPreservesSharedHistoryAndIncompleteReservations)
{
  const auto profile = makeProfile();
  const auto first = createEntry(makeEntry(100s + 123ms, profile));
  const auto second = createEntry(makeEntry(200s, profile));
  const auto incomplete = history->createEmptyEntry().get();
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, removeEntry(incomplete).error_code());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, removeEntry(incomplete).error_code());
  EXPECT_EQ((std::vector<DatabaseId>{first, second}), ids(findHistory()));
  EXPECT_TRUE(removeEntry(first).ok());
  const auto remaining = findHistory();
  ASSERT_EQ(1, remaining.entries_size());
  EXPECT_EQ(second, remaining.entries(0).id());
  EXPECT_EQ(profile.name(), remaining.entries(0).profilename());
  EXPECT_TRUE(removeEntry(second).ok());
  EXPECT_EQ(0, findHistory().entries_size());
  // Removing an incomplete reservation must not prevent its later completion.
  history->completeEntry(incomplete, makeEntry(300s, profile)).get();
  EXPECT_EQ((std::vector<DatabaseId>{incomplete}), ids(findHistory()));
}

TEST_F(DatabaseRpcTest, NewSubscriberReceivesLatestIndependentGenerations)
{
  const auto id = profiles->create(makeProfile()).get();
  profiles->update(id, makeProfile("Updated")).get();
  createEntry(makeEntry());

  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + 5s);
  auto events = stub->events(&context, Empty{});
  Event event;
  do {
    ASSERT_TRUE(events->Read(&event));
  } while (!event.has_persistentprofileschanged());
  EXPECT_EQ(2U, event.persistentprofileschanged().generation());
  ASSERT_TRUE(events->Read(&event));
  ASSERT_TRUE(event.has_brewhistorychanged());
  EXPECT_EQ(1U, event.brewhistorychanged().generation());
  context.TryCancel();
  events->Finish();
}

TEST_F(DatabaseRpcTest, DispatcherJoinsPendingRepositoryCallbacksBeforeDestruction)
{
  stub.reset();
  server->Shutdown();
  server->Wait();
  server.reset();
  service.reset();

  const auto brewId = history->createEmptyEntry().get();
  std::promise<void> release;
  history->find({}, [ready = release.get_future()](auto&&) { ready.wait(); });
  auto pending = history->completeEntry(brewId, makeEntry());
  auto destroyed = std::async(std::launch::async, [this] { dispatcher.reset(); });
  EXPECT_EQ(std::future_status::timeout, destroyed.wait_for(50ms));
  release.set_value();
  destroyed.get();

  EXPECT_EQ(1U, pending.get());
  createEntry(makeEntry(200s));
  EXPECT_EQ(2U, history->find({}).get().generation());
  const auto id = profiles->create(makeProfile()).get();
  EXPECT_EQ(1U, profiles->get(id).get().generation());
}

TEST_F(DatabaseRpcTest, BulkDeletesRollBackAndPublishOneEventPerCommittedBatch)
{
  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + 5s);
  auto events = stub->events(&context, Empty{});
  Event event;
  for (int initialEvent = 0; initialEvent < 6; ++initialEvent) {
    ASSERT_TRUE(events->Read(&event));
  }

  ASSERT_TRUE(events->Read(&event));
  ASSERT_TRUE(event.has_persistentprofileschanged());
  EXPECT_EQ(0U, event.persistentprofileschanged().generation());
  ASSERT_TRUE(events->Read(&event));
  ASSERT_TRUE(event.has_brewhistorychanged());
  EXPECT_EQ(0U, event.brewhistorychanged().generation());

  const auto first = createProfile(makeProfile("First"));
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_persistentprofileschanged());
  EXPECT_EQ("First", getProfile(first).profile().name());
  const auto second = createProfile(makeProfile("Second"));
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_persistentprofileschanged());
  ASSERT_TRUE(updateProfile(second, makeProfile("Updated")).ok());
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_persistentprofileschanged());
  EXPECT_EQ("Updated", getProfile(second).profile().name());

  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, deleteProfiles({first, second + 1}).error_code());
  EXPECT_EQ((std::vector{first, second}), ids(findProfiles()));
  ASSERT_TRUE(deleteProfiles({}).ok());
  const auto firstEntry = createEntry(makeEntry(100s));
  const auto secondEntry = createEntry(makeEntry(200s));
  for (auto generation : {1U, 2U}) {
    ASSERT_TRUE(events->Read(&event));
    ASSERT_TRUE(event.has_brewhistorychanged());
    EXPECT_EQ(generation, event.brewhistorychanged().generation());
  }
  const auto incomplete = history->createEmptyEntry().get();
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, removeEntries({firstEntry, incomplete}).error_code());
  EXPECT_EQ((std::vector{firstEntry, secondEntry}), ids(findHistory()));
  ASSERT_TRUE(removeEntries({}).ok());

  ASSERT_TRUE(removeEntries({firstEntry, firstEntry, secondEntry}).ok());
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_brewhistorychanged());
  EXPECT_EQ(3U, event.brewhistorychanged().generation());
  EXPECT_TRUE(findHistory().entries().empty());
  ASSERT_TRUE(deleteProfiles({first, second, second}).ok());
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_persistentprofileschanged());
  EXPECT_EQ(4U, event.persistentprofileschanged().generation());
  EXPECT_TRUE(findProfiles().profiles().empty());

  UserSettings settings;
  settings.set_steamtemperature(140'000);
  Empty empty;
  ASSERT_TRUE(rpc(&OpenpressoDaemon::Stub::setUserSettings, settings, empty).ok());
  ASSERT_TRUE(events->Read(&event));
  EXPECT_TRUE(event.has_usersettings());
  EXPECT_EQ(140'000, event.usersettings().steamtemperature());
  context.TryCancel();
  events->Finish();
}

TEST_F(DatabaseRpcTest, DatabaseFailuresReturnInternalForReadsSearchesAndDeletes)
{
  const auto id = createProfile(makeProfile());
  const auto entryId = createEntry(makeEntry());
  sql(profilesPath,
      "CREATE TRIGGER fail_delete BEFORE DELETE ON profiles "
      "BEGIN SELECT RAISE(ABORT, 'injected failure'); END");
  EXPECT_EQ(grpc::StatusCode::INTERNAL, deleteProfile(id).error_code());
  EXPECT_EQ(id, getProfile(id).id());
  sql(profilesPath, "DROP TRIGGER fail_delete");
  EXPECT_TRUE(deleteProfile(id).ok());

  sql(historyPath,
      "CREATE TRIGGER fail_delete BEFORE DELETE ON brew_history_entries "
      "BEGIN SELECT RAISE(ABORT, 'injected failure'); END");
  EXPECT_EQ(grpc::StatusCode::INTERNAL, removeEntry(entryId).error_code());
  EXPECT_EQ((std::vector<DatabaseId>{entryId}), ids(findHistory()));
  sql(historyPath, "DROP TRIGGER fail_delete");
  EXPECT_TRUE(removeEntry(entryId).ok());

  // Missing tables produce database errors, which must not be mistaken for missing rows.
  sql(profilesPath, "ALTER TABLE profiles RENAME TO unavailable_profiles");
  PersistentId request;
  request.set_id(id);
  PersistentBrewProfile profileResponse;
  EXPECT_EQ(grpc::StatusCode::INTERNAL,
            rpc(&OpenpressoDaemon::Stub::getPersistentBrewProfile, request, profileResponse).error_code());
  BrewProfilesSearchResult profilesResponse;
  EXPECT_EQ(
    grpc::StatusCode::INTERNAL,
    rpc(&OpenpressoDaemon::Stub::findPersistentBrewProfiles, FindBrewProfiles{}, profilesResponse).error_code());
  sql(profilesPath, "ALTER TABLE unavailable_profiles RENAME TO profiles");
  EXPECT_EQ(0, findProfiles().profiles_size());
  sql(historyPath, "ALTER TABLE brew_history_entries RENAME TO unavailable_entries");
  BrewHistorySearchResult historyResponse;
  EXPECT_EQ(grpc::StatusCode::INTERNAL,
            rpc(&OpenpressoDaemon::Stub::findBrewHistory, FindBrewHistory{}, historyResponse).error_code());
  sql(historyPath, "ALTER TABLE unavailable_entries RENAME TO brew_history_entries");
  EXPECT_EQ(0, findHistory().entries_size());
}

TEST_F(DatabaseRpcTest, GetBrewHistoryEntryByIdStreamsStoredMetadataSamplesAndStop)
{
  createEntry(makeEntry(50s, makeProfile("Other")));
  const auto profile = makeProfile("Requested profile");
  const auto entry = makeEntry(100s + 123ms, profile);
  const auto id = createEntry(entry);
  const auto [status, messages] = readEntry(id);
  ASSERT_TRUE(status.ok()) << status.error_message();
  ASSERT_EQ(entry.samples.size() + 2, messages.size());
  ASSERT_TRUE(messages.front().has_brewhistorystart());
  const auto& start = messages.front().brewhistorystart();
  EXPECT_EQ(profile.SerializeAsString(), start.profile().SerializeAsString());
  EXPECT_EQ(100'123, TimeUtil::TimestampToMilliseconds(start.startpoint()));
  EXPECT_EQ(10, TimeUtil::DurationToMilliseconds(start.samplinginterval()));
  for (size_t i = 0; i < entry.samples.size(); ++i) {
    ASSERT_TRUE(messages.at(i + 1).has_sample());
    const auto& actual = messages.at(i + 1).sample();
    const auto& expected = entry.samples.at(i);
    EXPECT_EQ(expected.pressure, actual.pressure());
    EXPECT_EQ(expected.weight, actual.weight());
    EXPECT_EQ(expected.flowRate, actual.flowrate());
    EXPECT_EQ(expected.step, actual.stepindex());
  }
  EXPECT_TRUE(messages.back().has_brewhistorystop());
}

TEST_F(DatabaseRpcTest, GetEmptyCompletedBrewHistoryEntryStreamsStartAndStop)
{
  auto entry = makeEntry();
  entry.samples.clear();
  const auto id = createEntry(entry);
  const auto [status, messages] = readEntry(id);
  ASSERT_TRUE(status.ok()) << status.error_message();
  ASSERT_EQ(2U, messages.size());
  ASSERT_TRUE(messages.front().has_brewhistorystart());
  EXPECT_EQ(entry.profile.SerializeAsString(),
            messages.front().brewhistorystart().profile().SerializeAsString());
  EXPECT_TRUE(messages.back().has_brewhistorystop());
}

TEST_F(DatabaseRpcTest, GetMissingDeletedAndIncompleteEntriesReturnsNotFoundWithoutMessages)
{
  const auto deleted = createEntry(makeEntry());
  ASSERT_TRUE(removeEntry(deleted).ok());
  const auto incomplete = history->createEmptyEntry().get();
  for (const auto id : {DatabaseId{42}, deleted, incomplete}) {
    SCOPED_TRACE(id);
    const auto [status, messages] = readEntry(id);
    EXPECT_EQ(grpc::StatusCode::NOT_FOUND, status.error_code());
    EXPECT_TRUE(messages.empty());
  }
  history->completeEntry(incomplete, makeEntry()).get();
  EXPECT_TRUE(readEntry(incomplete).first.ok());
}

TEST_F(DatabaseRpcTest, ActivatePersistentProfileAppliesStoredContentsAnd64BitId)
{
  using namespace libopenpresso::brew_step_targets;
  using namespace libopenpresso::brew_step_advance_conditions;

  sql(profilesPath, "INSERT INTO sqlite_sequence(name, seq) VALUES ('profiles', 4294967295)");
  auto profile = makeProfile("Persistent profile");
  profile.set_temperature(94'000);
  profile.mutable_stopcondition()->set_value(36'000);
  profile.mutable_steps(0)->set_targetvalue(9'000);
  profile.mutable_steps(1)->set_targetvalue(2'250);
  const auto id = createProfile(profile);
  ASSERT_GT(id, std::numeric_limits<uint32_t>::max());
  const auto original = getProfile(id);
  EXPECT_CALL(*brewController, setTargetTemperature(94'000));
  // Converting float seconds to nanoseconds can introduce sub-microsecond rounding.
  const auto stepTime = testing::AllOf(testing::Ge(5500ms - 1us), testing::Le(5500ms + 1us));
  EXPECT_CALL(
    *profiler,
    setSteps(testing::ElementsAre(
      testing::Pair(testing::VariantWith<ConstantPressure>(testing::Field(&ConstantPressure::pressure, 9'000)),
                    testing::VariantWith<OnStepTime>(testing::Field(&OnStepTime::time, stepTime))),
      testing::Pair(testing::VariantWith<ConstantFlow>(testing::Field(&ConstantFlow::rate, 2'250)),
                    testing::VariantWith<Never>(_)))));
  EXPECT_CALL(*profiler,
              setAutoStopCondition(testing::Matcher<OnWeight>(testing::Field(&OnWeight::weight, 36'000))));
  const auto status = activateProfile(id);
  ASSERT_TRUE(status.ok()) << status.error_message();
  const auto active = getActiveProfile();
  ASSERT_TRUE(active.has_persistent());
  EXPECT_EQ(original.SerializeAsString(), active.persistent().SerializeAsString());
  EXPECT_EQ(original.SerializeAsString(), getProfile(id).SerializeAsString());
  auto config =
    OpenpressodConfig::fromString("[global]\ndaemon_data_directory = '" + directory.string() + "'\n");
  BrewProfileManager saved(config);
  saved.loadSavedProfile();
  EXPECT_EQ(profile.SerializeAsString(), saved.getProfile().SerializeAsString());
}

TEST_F(DatabaseRpcTest, ActivatePersistentProfileLoadsLatestDatabaseVersion)
{
  const auto profile = makeProfile("Original");
  const auto id = createProfile(profile);
  ASSERT_TRUE(activateProfile(id).ok());
  auto replacement = makeProfile("Updated in database");
  replacement.set_temperature(95'000);
  replacement.clear_stopcondition();
  replacement.mutable_steps()->SwapElements(0, 1);
  ASSERT_TRUE(updateProfile(id, replacement).ok());
  EXPECT_EQ(profile.SerializeAsString(), getActiveProfile().profile().SerializeAsString());
  ASSERT_TRUE(activateProfile(id).ok());
  EXPECT_EQ(replacement.SerializeAsString(),
            getActiveProfile().persistent().profile().SerializeAsString());
}

TEST_F(DatabaseRpcTest, MissingPersistentProfileAndEmptyActivationLeaveActiveProfileUnchanged)
{
  const auto initial = getActiveProfile();
  EXPECT_CALL(*brewController, setTargetTemperature(_)).Times(0);
  EXPECT_CALL(*profiler, setSteps(_)).Times(0);
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, activateProfile(42).error_code());
  EXPECT_EQ(grpc::StatusCode::NOT_FOUND, activateProfile(0).error_code());
  Empty response;
  EXPECT_EQ(grpc::StatusCode::INVALID_ARGUMENT,
            rpc(&OpenpressoDaemon::Stub::setActiveBrewProfile, ActivateBrewProfile{}, response).error_code());
  EXPECT_EQ(initial.SerializeAsString(), getActiveProfile().SerializeAsString());
}

TEST_F(DatabaseRpcTest, InvalidProfileLeavesControllerAndSavedProfileUnchanged)
{
  const auto original = makeProfile("Original");
  ASSERT_TRUE(activateProfile(createProfile(original)).ok());
  EXPECT_CALL(*brewController, setTargetTemperature(_)).Times(0);
  EXPECT_CALL(*profiler, setSteps(_)).Times(0);
  const auto reject = [this](const BrewProfile& profile) {
    ActivateBrewProfile request;
    *request.mutable_profile() = profile;
    Empty response;
    EXPECT_EQ(grpc::StatusCode::ABORTED,
              rpc(&OpenpressoDaemon::Stub::setActiveBrewProfile, request, response).error_code());
  };
  reject(BrewProfile{});
  auto invalid = makeProfile("Invalid");
  invalid.mutable_steps(1)->clear_targettype();
  reject(invalid);
  invalid = makeProfile("Invalid");
  invalid.mutable_steps(0)->mutable_advancecondition()->clear_type();
  reject(invalid);
  invalid = makeProfile("Invalid");
  invalid.mutable_stopcondition()->clear_type();
  EXPECT_EQ(grpc::StatusCode::ABORTED, activateProfile(createProfile(invalid)).error_code());

  EXPECT_EQ(original.SerializeAsString(), getActiveProfile().persistent().profile().SerializeAsString());
  auto config =
    OpenpressodConfig::fromString("[global]\ndaemon_data_directory = '" + directory.string() + "'\n");
  BrewProfileManager saved(config);
  saved.loadSavedProfile();
  EXPECT_EQ(original.SerializeAsString(), saved.getProfile().SerializeAsString());
}

TEST_F(DatabaseRpcTest, PersistentActivationDatabaseFailureReturnsInternalAndCanBeRetried)
{
  const auto id = createProfile(makeProfile("Stored"));
  const auto initial = getActiveProfile();
  sql(profilesPath, "ALTER TABLE profiles RENAME TO unavailable_profiles");
  EXPECT_CALL(*brewController, setTargetTemperature(_)).Times(0);
  EXPECT_CALL(*profiler, setSteps(_)).Times(0);
  EXPECT_EQ(grpc::StatusCode::INTERNAL, activateProfile(id).error_code());
  testing::Mock::VerifyAndClearExpectations(brewController.get());
  testing::Mock::VerifyAndClearExpectations(profiler.get());
  sql(profilesPath, "ALTER TABLE unavailable_profiles RENAME TO profiles");
  EXPECT_EQ(initial.SerializeAsString(), getActiveProfile().SerializeAsString());
  ASSERT_TRUE(activateProfile(id).ok());
  EXPECT_EQ(id, getActiveProfile().persistent().id());
}

TEST_F(DatabaseRpcTest, PersistentActivationWhileBrewingIsAbortedAndCanBeRetried)
{
  const auto id = createProfile(makeProfile("Stored"));
  const auto initial = getActiveProfile();
  ON_CALL(*profiler, isActive()).WillByDefault(Return(true));
  EXPECT_CALL(*brewController, setTargetTemperature(_)).Times(0);
  EXPECT_CALL(*profiler, setSteps(_)).Times(0);
  const auto status = activateProfile(id);
  ON_CALL(*profiler, isActive()).WillByDefault(Return(false));
  EXPECT_EQ(grpc::StatusCode::ABORTED, status.error_code());
  EXPECT_EQ(initial.SerializeAsString(), getActiveProfile().SerializeAsString());
  testing::Mock::VerifyAndClearExpectations(brewController.get());
  testing::Mock::VerifyAndClearExpectations(profiler.get());
  ASSERT_TRUE(activateProfile(id).ok());
  EXPECT_EQ(id, getActiveProfile().persistent().id());
}

} // namespace openpressod::test
