#ifndef BREW_PROFILE_MANAGER_HPP
#define BREW_PROFILE_MANAGER_HPP

#include <filesystem>

#include <libopenpresso/brew_steps_data.hpp>
#include <libopenpresso/types.hpp>
#include <openpresso_proto/brew_profile.pb.h>

namespace openpressod
{

class OpenpressodConfig;
class StateManager;

class BrewProfileManager {
public:
  explicit BrewProfileManager(const OpenpressodConfig& config);
  void loadSavedProfile();
  void loadDefaultProfile();
  void saveProfile(const BrewProfile& profile);
  const BrewProfile& getProfile() const noexcept;

  void applyBrewProfile(StateManager& stateManager);

private:
  static BrewProfile makeDefaultProfile(const OpenpressodConfig& config);
  static void validateProfile(const BrewProfile& profile);
  static libopenpresso::step_target_t getStepTarget(const BrewStep& step);
  static libopenpresso::next_step_condition_t getStepCondition(const BrewStep& step);
  static libopenpresso::time_delta_t ToDuration(float value);
  static libopenpresso::milligrams_t ToWeight(float value);
  void setAutoStopCondition(StateManager& stateManager) const;

private:
  std::filesystem::path m_profilePath;
  BrewProfile m_currentProfile;
  BrewProfile m_defaultProfile;
};

} // namespace openpressod

#endif // BREW_PROFILE_MANAGER_HPP
