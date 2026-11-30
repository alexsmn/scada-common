#pragma once

#include "base/lifetime.h"
#include "metrics/tracer.h"
// A core history service backed by an *external* OPC UA historian reached as an
// OPC UA client. Owns a ClientSession and its connection lifecycle; delegates
// reads/updates over the wire via ClientHistoryServiceAdapter. This is the
// server-side end of the separable historian tier -- see
// docs/historian-opcua-pluggable-seam.md §7 "Reaching an external historian".

#include "opcua_bridge/client_adapters.h"

#include "base/lifetime.h"
#include "scada/history_service.h"
#include "scada/history_update_service.h"
#include "scada/session_service.h"  // scada::LocalizedText
#include "scada/status.h"

#include "opcua/client/client_session.h"
#include "scada/co_result.h"

#include <memory>
#include <string>
#include <vector>

namespace transport {
class TransportFactory;
}

namespace scada::opcua_bridge {

// Connection settings for an external OPC UA historian.
struct RemoteHistoryServiceConfig {
  std::string endpoint_url;        // e.g. "opc.tcp://historian-host:4840"
  scada::LocalizedText user_name;  // empty = anonymous
  scada::LocalizedText password;
  // Endpoint security negotiation for the historian session (default None).
  opcua::SessionSecuritySettings security;
};

// The session parameters for the link to the external historian.
//
// Named and exposed for the `locale_ids` in it, which must be the private tier
// tag followed by "mul" — every language the historian holds, plus the licence
// to leave an event's SourceName packed. This is a TIER HOP: one session serves
// every client this server will ever answer, so asking for a single language
// makes the historian resolve on our behalf and the answer reaches all of them
// in that language. An archived event Message is packed (`MessageLocale` is
// literally `mul`), and resolving it here throws the other languages away
// before this server can choose per session. SourceName needs the extra tag
// because its wire type is a plain `String`; see `kTierMultiLanguageLocale`
// (`core/scada/locale_negotiation.h`) and backlog 819.
//
// Tested rather than written inline because the failure is invisible: the
// journal is always readable, just always in one language. See
// `docs/server/locale-negotiation.md` §3.3.
opcua::SessionConnectParams MakeHistorySessionParams(
    const RemoteHistoryServiceConfig& config,
    std::string endpoint);

// Presents an external OPC UA historian as the core history read + update
// services. Implements both interfaces so the server-side router can route
// HistoryRead and HistoryUpdate to the remote historian (mirrors how
// RootNodeManager cross-casts a registered HistoryService to its update side).
class RemoteHistoryService : public scada::HistoryService,
                             public scada::HistoryUpdateService {
 public:
  // `tracer` makes the historian-bound client calls emit CLIENT spans that
  // propagate their trace to the remote historian.
  RemoteHistoryService(AnyExecutor executor,
                       transport::TransportFactory& transport_factory,
                       RemoteHistoryServiceConfig config,
                       Tracer& tracer = Tracer::None());
  ~RemoteHistoryService() override;

  // Opens the session to the configured (primary) historian endpoint and
  // returns the connect status (connect/activation failures surface here).
  [[nodiscard]] scada::CoStatus Connect();
  // Connects to a specific endpoint using the configured credentials. Used by a
  // failover loop that drives the candidate endpoint list itself.
  [[nodiscard]] scada::CoStatus ConnectTo(std::string endpoint);
  // Cheap liveness keepalive: round-trips a HistoryRead of the standard
  // ServerStatus node. Returns a connectivity Bad (e.g. Bad_Disconnected /
  // Bad_Timeout) when the session is no longer usable, letting a caller detect
  // a silent mid-session drop that IsConnected() would not surface promptly.
  [[nodiscard]] scada::CoStatus Probe();
  [[nodiscard]] Awaitable<void> Disconnect();
  [[nodiscard]] bool IsConnected() const;

  // Reads the current session's advertised Server_ServiceLevel (OPC UA Part 4
  // §6.6). Used by a failover loop to prefer the highest-ServiceLevel server.
  [[nodiscard]] scada::CoStatusOr<scada::UInt8> ReadServiceLevel();
  // Opens a *transient* session to `endpoint`, reads its ServiceLevel, and
  // disconnects — without disturbing the active session — so the loop can
  // compare candidates for ServiceLevel-aware preemption. Returns a
  // connectivity Bad if the endpoint is unreachable (e.g. a gated standby with
  // its listener closed).
  [[nodiscard]] scada::CoStatusOr<scada::UInt8> ProbeServiceLevel(
      std::string endpoint);

  // Method calls over the same session. The historian holds the event
  // archive, so it is where an event Acknowledge has to land
  // (AcknowledgeableConditionType_Acknowledge, OPC UA Part 9 §5.7.3,
  // https://reference.opcfoundation.org/Core/Part9/v105/docs/5.7.3); a server
  // linking the historian routes that method here (backlog 1203).
  scada::MethodService& method_service() SCADA_LIFETIME_BOUND {
    return method_adapter_;
  }

  // scada::HistoryService
  scada::CoStatusOr<scada::HistoryReadRawResult> HistoryReadRaw(
      scada::ServiceContext context,
      scada::HistoryReadRawDetails details) override;
  scada::CoStatusOr<scada::HistoryReadEventsResult> HistoryReadEvents(
      scada::ServiceContext context,
      scada::NodeId node_id,
      scada::Time from,
      scada::Time to,
      scada::EventFilter filter) override;

  // scada::HistoryUpdateService
  scada::CoStatusOr<std::vector<scada::StatusCode>> HistoryUpdateData(
      scada::ServiceContext context,
      scada::UpdateDataDetails details) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> HistoryUpdateEvent(
      scada::ServiceContext context,
      scada::UpdateEventDetails details) override;

 private:
  AnyExecutor executor_;
  transport::TransportFactory& transport_factory_;
  RemoteHistoryServiceConfig config_;
  // Declaration order is load-bearing: the session must outlive the adapter
  // that holds it.
  std::shared_ptr<opcua::ClientSession> session_;
  ClientHistoryServiceAdapter adapter_;
  ClientMethodServiceAdapter method_adapter_;
};

}  // namespace scada::opcua_bridge
