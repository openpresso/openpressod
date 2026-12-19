#include "brew_history_stream_reactor.hpp"

#include "brew_history/brew_history_manager.hpp"
#include "database/database_id.hpp"
#include "database/state_versioning.hpp"
#include "protobuf_helpers.hpp"

#include <chrono>
#include <utility>

#include <grpcpp/support/status.h>
#include <openpresso_proto/brew_history.pb.h>
#include <openpresso_proto/brew_profile.pb.h>

using namespace openpressod;

BrewHistoryStreamReactor::BrewHistoryStreamReactor(BrewHistoryManager* owner, DatabaseId brewId)
: m_brewId{brewId}
, m_owner{owner}
{
}

void BrewHistoryStreamReactor::OnDone()
{
  m_owner->removeStreamReactor(this);
}

DatabaseId BrewHistoryStreamReactor::brewId() const noexcept
{
  return m_brewId;
}

void BrewHistoryStreamReactor::sendBrewStop(db::Generation generation)
{
  pushMessages({makeBrewStop(generation)}, true);
}

BrewHistoryStream BrewHistoryStreamReactor::makeBrewStart(std::chrono::steady_clock::duration samplingInterval,
                                                          std::chrono::system_clock::time_point startPoint,
                                                          BrewProfile profile)
{
  using namespace protobuf_helpers;

  BrewHistoryStream message;
  toProtoDuration(samplingInterval, *message.mutable_brewhistorystart()->mutable_samplinginterval());
  toProtoTimestamp(startPoint, *message.mutable_brewhistorystart()->mutable_startpoint());
  *message.mutable_brewhistorystart()->mutable_profile() = std::move(profile);
  return message;
}

BrewHistoryStream BrewHistoryStreamReactor::makeBrewStop(db::Generation generation)
{
  BrewHistoryStream message;
  message.mutable_brewhistorystop()->set_generation(generation);
  return message;
}

void BrewHistoryStreamReactor::sendEntryNotFound()
{
  abortStream(grpc::Status{grpc::StatusCode::NOT_FOUND, "Brew history entry not found"});
}
