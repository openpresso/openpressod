#include "metrics_stream_reactor.hpp"

#include "metrics/metrics_sampler.hpp"
#include "protobuf_helpers.hpp"

#include <utility>

#include <openpresso_proto/metrics.pb.h>

using namespace openpressod;

MetricsStreamReactor::MetricsStreamReactor(MetricsSampler& sampler)
: m_sampler{sampler}
, m_consumerId{sampler.addConsumer([this](const MetricsSample& sample) { sendSample(sample); })}
{
}

void MetricsStreamReactor::OnDone()
{
  m_sampler.removeConsumer(m_consumerId);
  delete this;
}

void MetricsStreamReactor::sendSample(const MetricsSample& sample)
{
  Metrics metrics;
  metrics.set_pressure(sample.pressure);
  metrics.set_weight(sample.weight);
  metrics.set_flowrate(sample.flowRate);
  metrics.set_temperature(sample.temperature);
  protobuf_helpers::toProtoDuration(sample.brewTimer, *metrics.mutable_brewtimer());
  if (sample.pid.has_value()) {
    auto* pid = metrics.mutable_pidmetrics();
    pid->set_p(sample.pid->p);
    pid->set_i(sample.pid->i);
    pid->set_d(sample.pid->d);
    pid->set_f(sample.pid->f);
    pid->set_sum(sample.pid->sum);
  }
  pushMessage(std::move(metrics));
}
