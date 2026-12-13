#include "repository.hpp"

#include "database/brew_profile_fingerprint.hpp"
#include "database/database_id.hpp"
#include "database/pagination.hpp"
#include "database/state_versioning.hpp"
#include "database/steps_schema.hpp"
#include "schema.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <set>
#include <sqlite3.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <google/protobuf/util/time_util.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/persistent_id.pb.h>
#include <openpresso_proto/sort_direction.pb.h>
#include <sqlite_orm/sqlite_orm.h>

using namespace openpressod::db::brew_profiles;

BrewProfilesRepository::BrewProfilesRepository(std::string path)
: m_storage(makeStorage(std::move(path)))
{
  m_storage.on_open = [](sqlite3* connection) {
    const auto result = sqlite3_extended_result_codes(connection, 1);
    if (result != SQLITE_OK) {
      throw std::system_error{sqlite_orm::sqlite_errc(result)};
    }
  };
  m_storage.open_forever();
  m_storage.sync_schema();
}

openpressod::DatabaseId BrewProfilesRepository::create(const BrewProfile& profile)
{
  auto transaction = m_storage.immediate_transaction_guard();

  auto now = nowSeconds();
  ProfileRow row = makeProfileRow(0, profile);
  row.created = now;
  row.modified = now;
  m_storage.insert(row);
  // sqlite_orm::insert returns int; retain SQLite's full 64-bit row ID.
  row.id = static_cast<DatabaseId>(m_storage.last_insert_rowid());
  saveSteps(row.id, profile);
  transaction.commit();

  m_generation.advance();

  return row.id;
}

void BrewProfilesRepository::update(DatabaseId id, const BrewProfile& profile)
{
  auto transaction = m_storage.immediate_transaction_guard();

  auto previous = m_storage.get<ProfileRow>(id);
  ProfileRow row = makeProfileRow(id, profile);
  row.created = previous.created;
  row.modified = nowSeconds();
  m_storage.update(row);

  m_storage.remove_all<StepRow>(sqlite_orm::where(sqlite_orm::c(&StepRow::profileId) == id));
  saveSteps(id, profile);
  transaction.commit();

  m_generation.advance();
}

openpressod::PersistentBrewProfile BrewProfilesRepository::get(DatabaseId id)
{
  auto row = m_storage.get<ProfileRow>(id);

  PersistentBrewProfile result;
  toPersistentProfile(row, result);
  loadSteps(id, *result.mutable_profile());
  result.set_generation(m_generation.value());

  return result;
}

void BrewProfilesRepository::erase(const PersistentIdList& ids)
{
  auto transaction = m_storage.immediate_transaction_guard();
  const std::set<DatabaseId> uniqueIds(ids.id().begin(), ids.id().end());
  for (const auto profileId : uniqueIds) {
    m_storage.remove<ProfileRow>(profileId); // ON DELETE CASCADE removes steps.
    if (m_storage.changes() == 0) {
      throw std::system_error{sqlite_orm::orm_error_code::not_found};
    }
  }
  transaction.commit();
  if (!uniqueIds.empty()) {
    m_generation.advance();
  }
}

openpressod::PersistentBrewProfile BrewProfilesRepository::find(const BrewProfile& profile)
{
  using namespace sqlite_orm;
  auto fingerprint = getFingerprint(profile);

  auto rows = m_storage.get_all<ProfileRow>(where(c(&ProfileRow::fingerprint) == fingerprint));

  if (rows.empty()) {
    throw std::system_error{orm_error_code::not_found};
  }

  PersistentBrewProfile result;
  toPersistentProfile(rows.front(), result);
  loadSteps(rows.front().id, *result.mutable_profile());
  result.set_generation(m_generation.value());

  return result;
}

openpressod::BrewProfilesSearchResult BrewProfilesRepository::find(const FindBrewProfiles& query)
{
  const auto field = query.sortfield();
  if (!BrewProfileSortField_IsValid(field)) {
    throw std::invalid_argument{"Unknown brew profile sort field"};
  }
  if (!SortDirection_IsValid(query.sortdirection())) {
    throw std::invalid_argument{"Unknown sort direction"};
  }

  BrewProfilesSearchResult result;
  const auto rows = selectSearchRows(query, *result.mutable_nextpagecursor());

  for (const auto& row : rows) {
    auto* profile = result.add_profiles();
    toPersistentProfile(row, *profile);
    profile->set_generation(m_generation.value());
    loadSteps(row.id, *profile->mutable_profile());
  }
  result.set_generation(m_generation.value());

  return result;
}

auto BrewProfilesRepository::searchFilters(const FindBrewProfiles& query)
{
  using namespace sqlite_orm;
  using google::protobuf::util::TimeUtil;

  const auto minCreated = query.has_mincreated()
                            ? std::optional{TimeUtil::TimestampToSeconds(query.mincreated())}
                            : std::nullopt;
  const auto maxCreated = query.has_maxcreated()
                            ? std::optional{TimeUtil::TimestampToSeconds(query.maxcreated())}
                            : std::nullopt;
  const auto minModified = query.has_minmodified()
                             ? std::optional{TimeUtil::TimestampToSeconds(query.minmodified())}
                             : std::nullopt;
  const auto maxModified = query.has_maxmodified()
                             ? std::optional{TimeUtil::TimestampToSeconds(query.maxmodified())}
                             : std::nullopt;
  const std::string pattern = query.has_namepattern() ? query.namepattern() : "%";

  return c(&ProfileRow::created) >= ifnull<int64_t>(minCreated, &ProfileRow::created) &&
         c(&ProfileRow::created) <= ifnull<int64_t>(maxCreated, &ProfileRow::created) &&
         c(&ProfileRow::modified) >= ifnull<int64_t>(minModified, &ProfileRow::modified) &&
         c(&ProfileRow::modified) <= ifnull<int64_t>(maxModified, &ProfileRow::modified) &&
         like(&ProfileRow::name, pattern);
}

std::vector<ProfileRow> BrewProfilesRepository::selectSearchRows(const FindBrewProfiles& query,
                                                                 std::string& nextCursor)
{
  switch (query.sortfield()) {
  case BrewProfileSortField_DateCreated:
    return selectSearchRowsBy(query, &ProfileRow::created, nextCursor);
  case BrewProfileSortField_DateModified:
    return selectSearchRowsBy(query, &ProfileRow::modified, nextCursor);
  case BrewProfileSortField_ProfileName:
    return selectSearchRowsBy(query, &ProfileRow::name, nextCursor);
  default:
    return selectSearchRowsBy(query, &ProfileRow::id, nextCursor);
  }
}

template <typename Key>
std::vector<ProfileRow> BrewProfilesRepository::selectSearchRowsBy(const FindBrewProfiles& query,
                                                                   Key ProfileRow::* column,
                                                                   std::string& nextCursor)
{
  using namespace sqlite_orm;

  const auto filters = searchFilters(query);
  const bool ascending = query.sortdirection() != SortDirection_Descending;
  constexpr bool nameSort = std::is_same_v<Key, std::string>;
  const auto order = pageOrder<nameSort>(column, &ProfileRow::id, ascending);
  const auto rowLimit = pageSize(query.limit());
  const auto maxRows = limit(rowLimit + 1);
  std::vector<ProfileRow> rows;
  if (query.cursor().empty()) {
    rows = m_storage.get_all<ProfileRow>(where(filters), order, maxRows);
  }
  else {
    const auto cursor = decodeCursor<Key>(query.cursor());
    if (ascending) {
      const auto after =
        cursorCondition<SortDirection_Ascending, nameSort>(column, &ProfileRow::id, cursor);
      rows = m_storage.get_all<ProfileRow>(where(filters && after), order, maxRows);
    }
    else {
      const auto after =
        cursorCondition<SortDirection_Descending, nameSort>(column, &ProfileRow::id, cursor);
      rows = m_storage.get_all<ProfileRow>(where(filters && after), order, maxRows);
    }
  }

  if (rows.size() > rowLimit) {
    rows.pop_back();
    const auto& last = rows.back();
    nextCursor = encodeCursor(PaginationCursor{
      .id = static_cast<int64_t>(last.id),
      .key = std::invoke(column, last),
    });
  }
  return rows;
}

ProfileRow BrewProfilesRepository::makeProfileRow(DatabaseId id, const BrewProfile& profile)
{
  ProfileRow row;
  row.id = id;
  row.name = profile.name();
  row.temperature = profile.temperature();
  if (profile.has_stopcondition()) {
    row.stopType = profile.stopcondition().type();
    row.stopValue = profile.stopcondition().value();
  }
  row.fingerprint = getFingerprint(profile);

  return row;
}

uint64_t BrewProfilesRepository::nowSeconds()
{
  auto now = std::chrono::system_clock::now();
  return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
}

void BrewProfilesRepository::saveSteps(DatabaseId id, const BrewProfile& profile)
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
    // REPLACE binds explicit composite PK columns
    m_storage.replace(row);
  }
}

void BrewProfilesRepository::loadSteps(DatabaseId id, BrewProfile& profile)
{
  for (const auto& step :
       m_storage.get_all<StepRow>(sqlite_orm::where(sqlite_orm::c(&StepRow::profileId) == id),
                                  sqlite_orm::order_by(&StepRow::position))) {
    auto* profileStep = profile.add_steps();
    profileStep->set_targettype(static_cast<openpressod::BrewStepTargetType>(step.targetType));
    profileStep->set_targetvalue(step.targetValue);
    if (step.advanceType) {
      auto* condition = profileStep->mutable_advancecondition();
      condition->set_type(step.advanceType.value());
      condition->set_value(step.advanceValue.value());
    }
  }
}

void BrewProfilesRepository::toPersistentProfile(const ProfileRow& row, PersistentBrewProfile& profile)
{
  using google::protobuf::util::TimeUtil;
  profile.set_id(row.id);
  profile.mutable_profile()->set_name(row.name);
  profile.mutable_profile()->set_temperature(row.temperature);
  if (row.stopType.has_value()) {
    profile.mutable_profile()->mutable_stopcondition()->set_type(row.stopType.value());
    profile.mutable_profile()->mutable_stopcondition()->set_value(row.stopValue.value());
  }
  *profile.mutable_created() = TimeUtil::SecondsToTimestamp(static_cast<int64_t>(row.created));
  *profile.mutable_modified() = TimeUtil::SecondsToTimestamp(static_cast<int64_t>(row.modified));
}

void BrewProfilesRepository::setGenerationChangeCallback(std::function<void(Generation)> callback)
{
  m_generation.setCallback(std::move(callback));
}
