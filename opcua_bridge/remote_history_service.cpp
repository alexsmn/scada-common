#include "opcua_bridge/remote_history_service.h"

#include <utility>

#if defined(SCADA_USE_CORE_MODULE)
// Modules-pilot consumer (SCADA_CXX_MODULES=ON): scada names come from the
// scada.core facade. The import sits after the textual includes because the
// reverse order trips an AppleClang 21 declaration-merging bug in libc++.
import scada.core;
#else
#include "scada/co_result.h"
#include "scada/data_value.h"
#include "scada/locale_negotiation.h"
#include "scada/read_value_id.h"
#include "scada/service_context.h"
#include "scada/variant.h"
#endif

namespace scada::opcua_bridge {
namespace {

// OPC UA Part 5 §6.3.1: Server_ServiceLevel, the standard health indicator a
// non-transparent-redundancy client uses to pick the best server.
constexpr scada::NumericId kServerServiceLevelId = 2267;

// Reads Server_ServiceLevel over the given session.
scada::CoStatusOr<scada::UInt8> ReadServiceLevelVia(
    std::shared_ptr<opcua::ClientSession> session) {
  ClientAttributeServiceAdapter attr{std::move(session)};
  std::vector<scada::ReadValueId> inputs;
  inputs.push_back(
      scada::ReadValueId{.node_id = scada::NodeId{kServerServiceLevelId}});
  auto result = co_await attr.Read(scada::ServiceContext{}, std::move(inputs));
  if (!result.ok()) {
    co_return result.status();
  }
  if (result->empty() || !scada::IsGood(result->front().status_code)) {
    co_return scada::Status{scada::StatusCode::Bad};
  }
  scada::UInt8 level = 0;
  if (!result->front().value.get(level)) {
    co_return scada::Status{scada::StatusCode::Bad};
  }
  co_return level;
}

}  // namespace

RemoteHistoryService::RemoteHistoryService(
    AnyExecutor executor,
    transport::TransportFactory& transport_factory,
    RemoteHistoryServiceConfig config,
    Tracer& tracer)
    : executor_{std::move(executor)},
      transport_factory_{transport_factory},
      config_{std::move(config)},
      session_{std::make_shared<opcua::ClientSession>(executor_,
                                                      transport_factory_)},
      // kPacked because `MakeHistorySessionParams` asks for the private tier
      // tag: this session is entitled to a packed SourceName and knows how to
      // put the marker back. Backlog 819.
      adapter_{session_, tracer, SourceNamePacking::kPacked},
      method_adapter_{session_, tracer} {}

RemoteHistoryService::~RemoteHistoryService() = default;

scada::CoStatus RemoteHistoryService::Connect() {
  return ConnectTo(config_.endpoint_url);
}

opcua::SessionConnectParams MakeHistorySessionParams(
    const RemoteHistoryServiceConfig& config,
    std::string endpoint) {
  return opcua::SessionConnectParams{
      .connection_string = std::move(endpoint),
      .user_name = ToOpcua(config.user_name),
      .password = ToOpcua(config.password),
      // The private tier tag asks the historian for EVERY language it
      // archived rather than making it choose one for us, and additionally
      // licenses it to leave an event's SourceName packed — which plain "mul"
      // must not, because any third-party client may ask for that and a
      // SourceName is a `String` with nowhere to carry the marker (Part 5
      // §6.4.2). "mul" follows it so an upstream predating the tag still
      // answers the LocalizedText fields packed; see `kTierMultiLanguageLocale`
      // and OPC UA Part 3 §8.5.2.2 Multiple language locale,
      // https://reference.opcfoundation.org/Core/Part3/v105/docs/8.5.
      //
      // Without it the historian resolves each event Message against an empty
      // locale list, which Part 4 §5.4 reads as "any locale the server has",
      // and returns the FIRST translation — the locale that server was
      // configured with. Every client of ours then gets that language however
      // it negotiated, because the other translations were discarded one hop
      // upstream. Measured on the demo 2026-09-21: the archive held
      // `mul|{"t":[["ru","Значение > 45"],["en","Value > 45"]]}` and an
      // English session was served the Russian one.
      .locale_ids = {std::string{scada::kTierMultiLanguageLocale},
                     std::string{scada::kMultiLanguageLocale}},
      .security = config.security};
}

scada::CoStatus RemoteHistoryService::ConnectTo(std::string endpoint) {
  auto status = co_await session_->ConnectStatus(
      MakeHistorySessionParams(config_, std::move(endpoint)));
  co_return ToScada(status);
}

scada::CoStatus RemoteHistoryService::Probe() {
  // Liveness keepalive: round-trip a HistoryRead of the standard ServerStatus
  // CurrentTime node (i=2258). A live session returns Good/empty or a
  // non-connectivity Bad; a dead transport returns
  // Bad_Disconnected/Bad_Timeout.
  auto result = co_await adapter_.HistoryReadRaw(
      scada::ServiceContext{},
      scada::HistoryReadRawDetails{.node_id = scada::NodeId{2258}});
  co_return result.status();
}

Awaitable<void> RemoteHistoryService::Disconnect() {
  if (session_->IsConnected()) {
    co_await session_->Disconnect();
  }
}

bool RemoteHistoryService::IsConnected() const {
  return session_->IsConnected(nullptr);
}

scada::CoStatusOr<scada::UInt8> RemoteHistoryService::ReadServiceLevel() {
  return ReadServiceLevelVia(session_);
}

scada::CoStatusOr<scada::UInt8> RemoteHistoryService::ProbeServiceLevel(
    std::string endpoint) {
  return opcua_bridge::ProbeServiceLevel(
      executor_, transport_factory_, std::move(endpoint), config_.user_name,
      config_.password, ToScada(config_.security));
}

scada::CoStatusOr<scada::HistoryReadRawResult>
RemoteHistoryService::HistoryReadRaw(scada::ServiceContext context,
                                     scada::HistoryReadRawDetails details) {
  return adapter_.HistoryReadRaw(std::move(context), std::move(details));
}

scada::CoStatusOr<scada::HistoryReadEventsResult>
RemoteHistoryService::HistoryReadEvents(scada::ServiceContext context,
                                        scada::NodeId node_id,
                                        scada::Time from,
                                        scada::Time to,
                                        scada::EventFilter filter) {
  return adapter_.HistoryReadEvents(std::move(context), std::move(node_id),
                                    from, to, std::move(filter));
}

scada::CoStatusOr<std::vector<scada::StatusCode>>
RemoteHistoryService::HistoryUpdateData(scada::ServiceContext context,
                                        scada::UpdateDataDetails details) {
  return adapter_.HistoryUpdateData(std::move(context), std::move(details));
}

scada::CoStatusOr<std::vector<scada::StatusCode>>
RemoteHistoryService::HistoryUpdateEvent(scada::ServiceContext context,
                                         scada::UpdateEventDetails details) {
  return adapter_.HistoryUpdateEvent(std::move(context), std::move(details));
}

}  // namespace scada::opcua_bridge
