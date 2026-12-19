#include "repository.hpp"

#include "brew_history/brew_history_data.hpp"
#include "database/brew_profile_fingerprint.hpp"
#include "database/database_id.hpp"
#include "database/pagination.hpp"
#include "database/state_versioning.hpp"
#include "database/steps_schema.hpp"
#include "schema.hpp"
#include "service/protobuf_helpers.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <google/protobuf/util/time_util.h>
#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/persistent_id.pb.h>
#include <openpresso_proto/sort_direction.pb.h>
#include <sqlite_orm/sqlite_orm.h>

using namespace openpressod::db::brew_history;

BrewHistoryRepository::BrewHistoryRepository(std::string path)
: m_storage(makeStorage(std::move(path)))
{
  m_storage.open_forever();
  m_storage.sync_schema();
}

openpressod::DatabaseId BrewHistoryRepository::createEmptyEntry()
{
  auto transaction = m_storage.immediate_transaction_guard();

  BrewHistoryEntryRow row;
  m_storage.insert(row);
  // sqlite_orm::insert returns int; retain SQLite's full 64-bit row ID.
  row.id = static_cast<DatabaseId>(m_storage.last_insert_rowid());

  transaction.commit();
  return row.id;
}

openpressod::db::Generation BrewHistoryRepository::completeEntry(DatabaseId id,
                                                                 const CompletedBrewHistoryEntry& entry)
{
  auto transaction = m_storage.immediate_transaction_guard();

  auto row = m_storage.get<BrewHistoryEntryRow>(id);
  if (row.profileId) {
    throw std::logic_error("Brew history entry is already complete");
  }
  row.profileId = saveProfile(entry.profile);
  row.startTime =
    std::chrono::duration_cast<std::chrono::milliseconds>(entry.brewStartTime.time_since_epoch()).count();
  row.samplingInterval =
    std::chrono::duration_cast<std::chrono::milliseconds>(entry.samplingInterval).count();
  row.sampleCount = static_cast<int64_t>(entry.samples.size());
  row.finalWeight = entry.samples.empty() ? 0 : entry.samples.back().weight;
  m_storage.update(row);
  saveSamples(id, entry);

  transaction.commit();
  return m_generation.advance();
}

openpressod::CompletedBrewHistoryEntry BrewHistoryRepository::get(DatabaseId id)
{
  auto transaction = m_storage.deferred_transaction_guard();

  const auto row = m_storage.get<BrewHistoryEntryRow>(id);
  if (!row.profileId) {
    throw std::system_error{sqlite_orm::orm_error_code::not_found};
  }
  auto result = loadEntry(row);
  result.generation = m_generation.value();

  transaction.commit();
  return result;
}

void BrewHistoryRepository::erase(const PersistentIdList& ids)
{
  using namespace sqlite_orm;

  auto transaction = m_storage.immediate_transaction_guard();
  const std::set<DatabaseId> uniqueIds(ids.id().begin(), ids.id().end());
  for (const auto brewId : uniqueIds) {
    const auto row = m_storage.get<BrewHistoryEntryRow>(brewId);
    if (!row.profileId.has_value()) {
      throw std::system_error{orm_error_code::not_found};
    }
    m_storage.remove<BrewHistoryEntryRow>(brewId); // ON DELETE CASCADE removes samples.
    if (m_storage.count<BrewHistoryEntryRow>(where(c(&BrewHistoryEntryRow::profileId) == row.profileId)) == 0) {
      m_storage.remove<HistoricalProfileRow>(*row.profileId); // ON DELETE CASCADE removes steps.
    }
  }
  transaction.commit();
  if (!uniqueIds.empty()) {
    m_generation.advance();
  }
}

void BrewHistoryRepository::discardIncomplete()
{
  using namespace sqlite_orm;
  m_storage.remove_all<BrewHistoryEntryRow>(where(is_null(&BrewHistoryEntryRow::profileId)));
}

void BrewHistoryRepository::discardIncomplete(DatabaseId id)
{
  using namespace sqlite_orm;
  m_storage.remove_all<BrewHistoryEntryRow>(where(c(&BrewHistoryEntryRow::id) == id &&
                                                  is_null(&BrewHistoryEntryRow::profileId)));
  if (m_storage.changes() == 0) {
    throw std::system_error{orm_error_code::not_found};
  }
}

openpressod::BrewHistorySearchResult BrewHistoryRepository::find(const FindBrewHistory& query)
{
  const auto field = query.sortfield();
  if (!BrewHistorySortField_IsValid(field)) {
    throw std::invalid_argument{"Unknown brew history sort field"};
  }
  if (!SortDirection_IsValid(query.sortdirection())) {
    throw std::invalid_argument{"Unknown sort direction"};
  }

  auto transaction = m_storage.deferred_transaction_guard();
  BrewHistorySearchResult result;
  result.set_generation(m_generation.value());
  const auto rows = selectSearchRows(query, *result.mutable_nextpagecursor());

  for (const auto& row : rows) {
    toSearchEntry(row, *result.add_entries());
  }

  transaction.commit();
  return result;
}

auto BrewHistoryRepository::searchFilters(const FindBrewHistory& query)
{
  using namespace sqlite_orm;
  using google::protobuf::util::TimeUtil;

  const std::optional<int64_t> minDate =
    query.has_mindate() ? std::optional{TimeUtil::TimestampToMilliseconds(query.mindate())} : std::nullopt;
  const std::optional<int64_t> maxDate =
    query.has_maxdate() ? std::optional{TimeUtil::TimestampToMilliseconds(query.maxdate())} : std::nullopt;
  const std::string pattern = query.has_profilenamepattern() ? query.profilenamepattern() : "%";
  const std::optional<uint64_t> fingerprint =
    query.has_exactprofile() ? std::optional{getFingerprint(query.exactprofile())} : std::nullopt;

  return c(&BrewHistoryEntryRow::startTime) >= ifnull<int64_t>(minDate, &BrewHistoryEntryRow::startTime) &&
         c(&BrewHistoryEntryRow::startTime) <= ifnull<int64_t>(maxDate, &BrewHistoryEntryRow::startTime) &&
         like(&HistoricalProfileRow::name, pattern) &&
         c(&HistoricalProfileRow::fingerprint) ==
           ifnull<uint64_t>(fingerprint, &HistoricalProfileRow::fingerprint);
}

std::vector<BrewHistoryRepository::HistorySummary> BrewHistoryRepository::selectSearchRows(
  const FindBrewHistory& query, std::string& nextCursor)
{
  switch (query.sortfield()) {
  case BrewHistorySortField_Date:
    return selectSearchRowsBy(query, &BrewHistoryEntryRow::startTime, &HistorySummary::startTime, nextCursor);
  case BrewHistorySortField_Duration:
    return selectSearchRowsBy(query, brewDuration(), &HistorySummary::duration, nextCursor);
  case BrewHistorySortField_Weight:
    return selectSearchRowsBy(query, &BrewHistoryEntryRow::finalWeight, &HistorySummary::finalWeight, nextCursor);
  case BrewHistorySortField_ProfileName:
    return selectSearchRowsBy(query, &HistoricalProfileRow::name, &HistorySummary::profileName, nextCursor);
  default:
    return selectSearchRowsBy(query, &BrewHistoryEntryRow::id, &HistorySummary::id, nextCursor);
  }
}

template <typename Column, typename Key>
std::vector<BrewHistoryRepository::HistorySummary> BrewHistoryRepository::selectSearchRowsBy(
  const FindBrewHistory& query, const Column& column, Key HistorySummary::* key, std::string& nextCursor)
{
  const auto filters = searchFilters(query);
  const bool ascending = query.sortdirection() != SortDirection_Descending;
  constexpr bool nameSort = std::is_same_v<Key, std::string>;
  const auto order = pageOrder<nameSort>(column, &BrewHistoryEntryRow::id, ascending);
  const auto rowLimit = pageSize(query.limit());
  const auto maxRows = rowLimit + 1;
  std::vector<HistorySummary> rows;
  if (query.cursor().empty()) {
    rows = selectSearchSummaries(filters, order, maxRows);
  }
  else {
    const auto cursor = decodeCursor<Key>(query.cursor());
    if (ascending) {
      const auto after =
        cursorCondition<SortDirection_Ascending, nameSort>(column, &BrewHistoryEntryRow::id, cursor);
      rows = selectSearchSummaries(filters && after, order, maxRows);
    }
    else {
      const auto after =
        cursorCondition<SortDirection_Descending, nameSort>(column, &BrewHistoryEntryRow::id, cursor);
      rows = selectSearchSummaries(filters && after, order, maxRows);
    }
  }

  if (rows.size() > rowLimit) {
    rows.pop_back();
    const auto& last = rows.back();
    nextCursor = encodeCursor(PaginationCursor{
      .id = static_cast<int64_t>(last.id),
      .key = std::invoke(key, last),
    });
  }
  return rows;
}

template <typename Filters, typename Order>
std::vector<BrewHistoryRepository::HistorySummary> BrewHistoryRepository::selectSearchSummaries(
  const Filters& filters, const Order& order, uint64_t maxRows)
{
  using namespace sqlite_orm;
  const auto summary = struct_<HistorySummary>(&BrewHistoryEntryRow::id,
                                               &BrewHistoryEntryRow::startTime,
                                               &BrewHistoryEntryRow::samplingInterval,
                                               &HistoricalProfileRow::name,
                                               &BrewHistoryEntryRow::sampleCount,
                                               brewDuration(),
                                               &BrewHistoryEntryRow::finalWeight);
  return m_storage.select(summary,
                          from<BrewHistoryEntryRow>(),
                          inner_join<HistoricalProfileRow>(on(c(&BrewHistoryEntryRow::profileId) ==
                                                              &HistoricalProfileRow::id)),
                          where(filters),
                          order,
                          limit(maxRows));
}

void BrewHistoryRepository::toSearchEntry(const HistorySummary& row, BrewHistoryEntry& entry)
{
  using google::protobuf::util::TimeUtil;

  entry.set_id(row.id);
  *entry.mutable_startpoint() = TimeUtil::MillisecondsToTimestamp(row.startTime);
  protobuf_helpers::toProtoDuration(std::chrono::milliseconds{row.samplingInterval},
                                    *entry.mutable_samplinginterval());
  entry.set_profilename(row.profileName);
  entry.set_samples(static_cast<uint32_t>(row.sampleCount));
  entry.set_weight(row.finalWeight);
}

openpressod::DatabaseId BrewHistoryRepository::saveProfile(const BrewProfile& profile)
{
  using namespace sqlite_orm;

  const auto fingerprint = getFingerprint(profile);
  const auto rows =
    m_storage.get_all<HistoricalProfileRow>(where(c(&HistoricalProfileRow::fingerprint) == fingerprint));
  if (!rows.empty()) {
    return rows.front().id;
  }

  HistoricalProfileRow row;
  row.name = profile.name();
  row.temperature = profile.temperature();
  row.fingerprint = fingerprint;
  if (profile.has_stopcondition()) {
    row.stopType = profile.stopcondition().type();
    row.stopValue = profile.stopcondition().value();
  }
  m_storage.insert(row);
  row.id = static_cast<DatabaseId>(m_storage.last_insert_rowid());
  saveSteps(row.id, profile);
  return row.id;
}

openpressod::BrewProfile BrewHistoryRepository::loadProfile(DatabaseId id)
{
  const auto row = m_storage.get<HistoricalProfileRow>(id);
  BrewProfile profile;
  profile.set_name(row.name);
  profile.set_temperature(row.temperature);
  if (row.stopType) {
    auto* condition = profile.mutable_stopcondition();
    condition->set_type(row.stopType.value());
    condition->set_value(row.stopValue.value());
  }
  loadSteps(id, profile);
  return profile;
}

void BrewHistoryRepository::saveSteps(DatabaseId id, const BrewProfile& profile)
{
  for (auto&& [position, step] : profile.steps() | std::views::enumerate) {
    StepRow row;
    row.profileId = id;
    row.position = position;
    row.targetType = step.targettype();
    row.targetValue = step.targetvalue();
    if (step.has_advancecondition()) {
      row.advanceType = step.advancecondition().type();
      row.advanceValue = step.advancecondition().value();
    }
    // REPLACE binds explicit composite PK columns.
    m_storage.replace(row);
  }
}

void BrewHistoryRepository::loadSteps(DatabaseId id, BrewProfile& profile)
{
  using namespace sqlite_orm;

  for (const auto& row :
       m_storage.get_all<StepRow>(where(c(&StepRow::profileId) == id), order_by(&StepRow::position))) {
    auto* step = profile.add_steps();
    step->set_targettype(row.targetType);
    step->set_targetvalue(row.targetValue);
    if (row.advanceType) {
      auto* condition = step->mutable_advancecondition();
      condition->set_type(row.advanceType.value());
      condition->set_value(row.advanceValue.value());
    }
  }
}

void BrewHistoryRepository::saveSamples(DatabaseId id, const CompletedBrewHistoryEntry& entry)
{
  for (auto&& [position, sample] : entry.samples | std::views::enumerate) {
    BrewHistoryEntrySampleRow row;
    row.brewId = id;
    row.position = position;
    row.pressure = sample.pressure;
    row.weight = sample.weight;
    row.flowRate = sample.flowRate;
    row.step = sample.step;
    m_storage.replace(row);
  }
}

openpressod::CompletedBrewHistoryEntry BrewHistoryRepository::loadEntry(const BrewHistoryEntryRow& row)
{
  using namespace sqlite_orm;

  CompletedBrewHistoryEntry entry{};
  entry.brewStartTime = std::chrono::system_clock::time_point{
    std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::milliseconds{row.startTime})};
  entry.samplingInterval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
    std::chrono::milliseconds{row.samplingInterval});
  entry.profile = loadProfile(row.profileId.value());
  for (const auto& sample : m_storage.get_all<BrewHistoryEntrySampleRow>(
         where(c(&BrewHistoryEntrySampleRow::brewId) == row.id),
         order_by(&BrewHistoryEntrySampleRow::position))) {
    entry.samples.push_back({
      .pressure = sample.pressure,
      .weight = sample.weight,
      .flowRate = sample.flowRate,
      .step = sample.step,
    });
  }
  return entry;
}

void BrewHistoryRepository::setGenerationChangeCallback(std::function<void(Generation)> callback)
{
  m_generation.setCallback(std::move(callback));
}
