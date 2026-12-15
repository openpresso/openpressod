#include "async_repository.hpp"

#include "database/database_id.hpp"
#include "database/state_versioning.hpp"
#include "repository.hpp"

#include <functional>
#include <future>
#include <optional>
#include <string>
#include <utility>

#include <openpresso_proto/brew_profile.pb.h>
#include <openpresso_proto/persistent_id.pb.h>

using namespace openpressod::db::brew_profiles;
using openpressod::db::Generation;

AsyncBrewProfilesRepository::AsyncBrewProfilesRepository(std::string path)
: m_repository(std::move(path))
{
}

std::future<openpressod::DatabaseId> AsyncBrewProfilesRepository::create(BrewProfile profile)
{
  return m_executor.executeWithFuture(&BrewProfilesRepository::create, &m_repository, std::move(profile));
}

std::future<void> AsyncBrewProfilesRepository::update(DatabaseId id, BrewProfile profile)
{
  return m_executor.executeWithFuture(&BrewProfilesRepository::update, &m_repository, id, std::move(profile));
}

std::future<openpressod::PersistentBrewProfile> AsyncBrewProfilesRepository::get(DatabaseId id)
{
  return m_executor.executeWithFuture(&BrewProfilesRepository::get, &m_repository, id);
}

std::future<void> AsyncBrewProfilesRepository::erase(PersistentIdList ids)
{
  return m_executor.executeWithFuture(&BrewProfilesRepository::erase, &m_repository, std::move(ids));
}

std::future<std::optional<openpressod::PersistentBrewProfile>> AsyncBrewProfilesRepository::find(BrewProfile profile)
{
  using FindProfile =
    std::optional<PersistentBrewProfile> (BrewProfilesRepository::*)(const BrewProfile&);
  constexpr FindProfile findProfile = &BrewProfilesRepository::find;
  return m_executor.executeWithFuture(findProfile, &m_repository, std::move(profile));
}

std::future<openpressod::BrewProfilesSearchResult> AsyncBrewProfilesRepository::find(FindBrewProfiles query)
{
  using FindProfiles = BrewProfilesSearchResult (BrewProfilesRepository::*)(const FindBrewProfiles&);
  constexpr FindProfiles findProfiles = &BrewProfilesRepository::find;
  return m_executor.executeWithFuture(findProfiles, &m_repository, std::move(query));
}

std::future<void> AsyncBrewProfilesRepository::setGenerationChangeCallback(std::function<void(Generation)> callback)
{
  return m_executor.executeWithFuture(&BrewProfilesRepository::setGenerationChangeCallback,
                                      &m_repository,
                                      std::move(callback));
}
