#ifndef BREW_PROFILES_REPOSITORY_HPP
#define BREW_PROFILES_REPOSITORY_HPP

#include "database/database_id.hpp"
#include "database/state_versioning.hpp"
#include "schema.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/persistent_id.pb.h>

namespace openpressod::db::brew_profiles
{

class BrewProfilesRepository {
public:
  explicit BrewProfilesRepository(std::string path);
  BrewProfilesRepository(BrewProfilesRepository&&) = delete;
  BrewProfilesRepository(const BrewProfilesRepository&) = default;
  auto operator=(const BrewProfilesRepository&) = delete;
  auto operator=(BrewProfilesRepository&&) = delete;
  ~BrewProfilesRepository() = default;

  DatabaseId create(const BrewProfile& profile);
  void update(DatabaseId id, const BrewProfile& profile);
  PersistentBrewProfile get(DatabaseId id);
  // Rolls back the deletion when any requested ID is missing.
  void erase(const PersistentIdList& ids);
  std::optional<PersistentBrewProfile> find(const BrewProfile& profile);
  BrewProfilesSearchResult find(const FindBrewProfiles& query);

  void setGenerationChangeCallback(std::function<void(Generation)> callback);

private:
  static auto searchFilters(const FindBrewProfiles& query);
  std::vector<ProfileRow> selectSearchRows(const FindBrewProfiles& query, std::string& nextCursor);
  template <typename Key>
  std::vector<ProfileRow> selectSearchRowsBy(const FindBrewProfiles& query,
                                             Key ProfileRow::* column,
                                             std::string& nextCursor);

  static ProfileRow makeProfileRow(DatabaseId id, const BrewProfile& profile);
  static uint64_t nowSeconds();
  void saveSteps(DatabaseId id, const BrewProfile& profile);
  void loadSteps(DatabaseId id, BrewProfile& profile);
  static void toPersistentProfile(const ProfileRow& row, PersistentBrewProfile& profile);

private:
  Storage m_storage;
  GenerationCounter m_generation;
};

} // namespace openpressod::db::brew_profiles

#endif // BREW_PROFILES_REPOSITORY_HPP
