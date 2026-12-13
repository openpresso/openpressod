#ifndef BREW_HISTORY_REPOSITORY_HPP
#define BREW_HISTORY_REPOSITORY_HPP

#include "brew_history/brew_history_data.hpp"
#include "database/database_id.hpp"
#include "database/state_versioning.hpp"
#include "schema.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/persistent_id.pb.h>

namespace openpressod::db::brew_history
{

class BrewHistoryRepository {
  struct HistorySummary {
    DatabaseId id = 0;
    int64_t startTime = 0;
    int64_t samplingInterval = 0;
    std::string profileName;
    int64_t sampleCount = 0;
    int64_t duration = 0;
    int32_t finalWeight = 0;
  };

public:
  explicit BrewHistoryRepository(std::string path);
  BrewHistoryRepository(BrewHistoryRepository&&) = delete;
  BrewHistoryRepository(const BrewHistoryRepository&) = default;
  auto operator=(const BrewHistoryRepository&) = delete;
  auto operator=(BrewHistoryRepository&&) = delete;
  ~BrewHistoryRepository() = default;

  // Reserve a persistent ID; incomplete entries are excluded from get() and find().
  DatabaseId createEmptyEntry();
  Generation completeEntry(DatabaseId id, const CompletedBrewHistoryEntry& entry);
  CompletedBrewHistoryEntry get(DatabaseId id);
  void erase(const PersistentIdList& ids);
  void discardIncomplete();
  void discardIncomplete(DatabaseId id);
  BrewHistorySearchResult find(const FindBrewHistory& query);
  void setGenerationChangeCallback(std::function<void(Generation)> callback);

private:
  static auto searchFilters(const FindBrewHistory& query);
  std::vector<HistorySummary> selectSearchRows(const FindBrewHistory& query, std::string& nextCursor);
  template <typename Column, typename Key>
  std::vector<HistorySummary> selectSearchRowsBy(const FindBrewHistory& query,
                                                 const Column& column,
                                                 Key HistorySummary::* key,
                                                 std::string& nextCursor);
  template <typename Filters, typename Order>
  std::vector<HistorySummary> selectSearchSummaries(const Filters& filters, const Order& order, uint64_t maxRows);
  static void toSearchEntry(const HistorySummary& row, BrewHistoryEntry& entry);

  DatabaseId saveProfile(const BrewProfile& profile);
  BrewProfile loadProfile(DatabaseId id);
  void saveSteps(DatabaseId id, const BrewProfile& profile);
  void loadSteps(DatabaseId id, BrewProfile& profile);
  void saveSamples(DatabaseId id, const CompletedBrewHistoryEntry& entry);
  CompletedBrewHistoryEntry loadEntry(const BrewHistoryEntryRow& row);

private:
  Storage m_storage;
  GenerationCounter m_generation;
};

} // namespace openpressod::db::brew_history

#endif // BREW_HISTORY_REPOSITORY_HPP
