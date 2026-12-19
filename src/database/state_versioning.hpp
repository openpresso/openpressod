#ifndef DATABASE_STATE_VERSIONING_HPP
#define DATABASE_STATE_VERSIONING_HPP

#include <cstdint>
#include <functional>
#include <utility>

namespace openpressod::db
{

using Generation = uint64_t;

class GenerationCounter {
public:
  Generation value() const noexcept
  {
    return m_value;
  }

  // Registration reports the current snapshot immediately on the repository thread.
  void setCallback(std::function<void(Generation)> callback)
  {
    m_callback = std::move(callback);
    notify();
  }

  Generation advance()
  {
    ++m_value;
    notify();
    return m_value;
  }

private:
  void notify() const
  {
    if (m_callback) {
      m_callback(m_value);
    }
  }

private:
  Generation m_value = 0;
  std::function<void(Generation)> m_callback;
};

} // namespace openpressod::db

#endif // DATABASE_STATE_VERSIONING_HPP
