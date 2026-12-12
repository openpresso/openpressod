#pragma once

#include "metrics/metrics_sampler.hpp"
#include "streaming_reactor.hpp"

#include <openpresso_proto/metrics.pb.h>

namespace openpressod
{

class MetricsStreamReactor final : public StreamingReactor<Metrics> {
public:
  explicit MetricsStreamReactor(MetricsSampler& sampler);
  void OnDone() override;

private:
  void sendSample(const MetricsSample& sample);

private:
  MetricsSampler& m_sampler;
  MetricsSampler::ConsumerId m_consumerId;
};

} // namespace openpressod
