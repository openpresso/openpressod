#include "flush_brew_manager.hpp"

#include "config/libopenpresso_config_labels.hpp"

#include <libopenpresso/interfaces/libopenpresso_core.hpp>
#include <libopenpresso/types.hpp>

using namespace openpressod;

FlushBrewManager::FlushBrewManager(const libopenpresso::CorePtr& core)
: m_valve{core->getLogicalOutput(libopenpresso_config_labels::VALVE_DRIVER_LABEL)}
, m_pressureController{core->getPressureController(libopenpresso_config_labels::PRESSURE_CONTROLLER_LABEL)}
{
}

void FlushBrewManager::setPressure(libopenpresso::millibars_t pressure)
{
  m_pressure = pressure;
  if (m_active) {
    m_pressureController->setTargetPressure(pressure);
  }
}

void FlushBrewManager::activate()
{
  m_valve->activate();
  m_valve->setState(true);
  m_pressureController->setTargetPressure(m_pressure);
  m_pressureController->activate();
  m_active = true;
}

void FlushBrewManager::deactivate()
{
  if (!m_active) {
    return;
  }

  m_pressureController->deactivate();
  m_valve->deactivate();
  m_active = false;
}

bool FlushBrewManager::isActive() const noexcept
{
  return m_active;
}
