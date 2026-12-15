#ifndef BREW_HISTORY_STREAM_REACTOR_HPP
#define BREW_HISTORY_STREAM_REACTOR_HPP

#include "database/database_id.hpp"
#include "database/state_versioning.hpp"
#include "streaming_reactor.hpp"

#include <chrono>
#include <list>
#include <ranges>
#include <utility>

#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>

namespace openpressod
{

class BrewHistoryManager;

class BrewHistoryStreamReactor final : public StreamingReactor<BrewHistoryStream> {
public:
  explicit BrewHistoryStreamReactor(BrewHistoryManager* owner, DatabaseId brewId);

  void OnDone() override;

  DatabaseId brewId() const noexcept;

  template <std::ranges::input_range R>
  void sendBrewStart(std::chrono::steady_clock::duration samplingInterval,
                     std::chrono::system_clock::time_point startPoint,
                     BrewProfile profile,
                     const R& samples)
  {
    std::list<BrewHistoryStream> queue = {makeBrewStart(samplingInterval, startPoint, std::move(profile))};
    queue.splice(queue.end(), makeSamples(samples));
    pushMessages(std::move(queue));
  }

  template <typename T>
  void sendSample(const T& sampleData)
  {
    pushMessage(makeSample(sampleData));
  }

  void sendBrewStop(db::Generation generation);
  void sendEntryNotFound();

  template <std::ranges::input_range R>
  void sendCompletedBrew(std::chrono::steady_clock::duration samplingInterval,
                         std::chrono::system_clock::time_point startPoint,
                         BrewProfile profile,
                         const R& samples,
                         db::Generation generation)
  {
    std::list<BrewHistoryStream> queue = {makeBrewStart(samplingInterval, startPoint, std::move(profile))};
    queue.splice(queue.end(), makeSamples(samples));
    queue.push_back(makeBrewStop(generation));
    pushMessages(std::move(queue), true);
  }

private:
  static BrewHistoryStream makeBrewStart(std::chrono::steady_clock::duration samplingInterval,
                                         std::chrono::system_clock::time_point startPoint,
                                         BrewProfile profile);

  static BrewHistoryStream makeBrewStop(db::Generation generation);

  template <typename T>
  static BrewHistoryStream makeSample(const T& sampleData)
  {
    BrewHistoryStream message;
    message.mutable_sample()->set_pressure(sampleData.pressure);
    message.mutable_sample()->set_weight(sampleData.weight);
    message.mutable_sample()->set_flowrate(sampleData.flowRate);
    message.mutable_sample()->set_stepindex(sampleData.step);
    return message;
  }

  template <std::ranges::input_range R>
  std::list<BrewHistoryStream> makeSamples(const R& samples)
  {
    auto samplesView =
      samples | std::views::transform([](auto&& sample) { return makeSample(sample); });

    return {samplesView.begin(), samplesView.end()};
  }

private:
  DatabaseId m_brewId;
  BrewHistoryManager* m_owner;
};

} // namespace openpressod

#endif // BREW_HISTORY_STREAM_REACTOR_HPP
