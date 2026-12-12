#ifndef FLUSH_BREW_MANAGER_HPP
#define FLUSH_BREW_MANAGER_HPP

#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <libopenpresso/interfaces/logical_output.hpp>
#include <libopenpresso/interfaces/pressure_controller.hpp>
#include <libopenpresso/types.hpp>

namespace openpressod
{

class FlushBrewManager {
public:
  explicit FlushBrewManager(const libopenpresso::CorePtr& core);

  void setPressure(libopenpresso::millibars_t pressure);
  void activate();
  void deactivate();
  bool isActive() const noexcept;

private:
  libopenpresso::LogicalOutputPtr m_valve;
  libopenpresso::PressureControllerPtr m_pressureController;
  libopenpresso::millibars_t m_pressure{};
  bool m_active = false;
};

} // namespace openpressod

#endif // FLUSH_BREW_MANAGER_HPP
