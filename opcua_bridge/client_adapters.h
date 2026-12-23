#pragma once

// Client-side inverse adapters: present opcuapp's concrete ClientSession as the
// SCADA `core` services (scada::*Service), assembled into a ::DataServices the
// client consumes. Each method converts its arguments opcua<-core, calls the
// session, and converts the result core<-opcua -- the mirror of
// server_adapters.h.

#include "metrics/tracer.h"
#include "opcua_bridge/service_conversion.h"

#include "scada/connection_namespace_table.h"
#include "scada/data_services.h"
#include "scada/history_service.h"
#include "scada/history_update_service.h"
#include "scada/method_service.h"
#include "scada/monitored_item_service.h"

#include "opcua/client/client_session.h"
#include "scada/co_result.h"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace scada::opcua_bridge {

class ClientSessionServiceAdapter : public scada::SessionService {
 public:
  explicit ClientSessionServiceAdapter(std::shared_ptr<opcua::ClientSession> s)
      : session_{std::move(s)} {}

  Awaitable<void> Connect(scada::SessionConnectParams params) override;
  // Forward to opcuapp's ClientSession::ConnectStatus so connect/activation
  // failures (e.g. Bad_WrongLoginCredentials) surface to the client. Without
  // this override the core SessionService default runs Connect() and
  // unconditionally reports Good, swallowing every connect failure.
  scada::CoStatus ConnectStatus(scada::SessionConnectParams params) override;
  Awaitable<void> Reconnect() override;
  Awaitable<void> Disconnect() override;

  bool IsConnected(scada::Duration* ping_delay = nullptr) const override {
    if (!ping_delay)
      return session_->IsConnected(nullptr);
    opcua::Duration opcua_ping{};
    const bool connected = session_->IsConnected(&opcua_ping);
    *ping_delay = ToScada(opcua_ping);
    return connected;
  }
  scada::NodeId GetUserId() const override {
    return ToScada(session_->GetUserId());
  }
  std::uint32_t GetAccessRights() const override {
    return session_->GetAccessRights();
  }
  std::string GetHostName() const override { return session_->GetHostName(); }
  bool IsScada() const override { return session_->IsScada(); }

  boost::signals2::scoped_connection SubscribeSessionStateChanged(
      const SessionStateChangedCallback& callback) override {
    return session_->SubscribeSessionStateChanged(
        [callback](bool connected, const opcua::Status& status) {
          callback(connected, ToScada(status));
        });
  }
  // The session debugger is an opaque diagnostic type that cannot be bridged.
  scada::SessionDebugger* GetSessionDebugger() override { return nullptr; }

 private:
  std::shared_ptr<opcua::ClientSession> session_;
};

class ClientViewServiceAdapter : public scada::ViewService {
 public:
  explicit ClientViewServiceAdapter(std::shared_ptr<opcua::ClientSession> s,
                                    Tracer& tracer = Tracer::None())
      : session_{std::move(s)}, tracer_{tracer} {}

  scada::CoStatusOr<std::vector<scada::BrowseResult>> Browse(
      scada::ServiceContext context,
      std::vector<scada::BrowseDescription> inputs) override;
  scada::CoStatusOr<std::vector<scada::BrowsePathResult>> TranslateBrowsePaths(
      scada::ServiceContext context,
      std::vector<scada::BrowsePath> inputs) override;

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
};

class ClientAttributeServiceAdapter : public scada::AttributeService {
 public:
  explicit ClientAttributeServiceAdapter(
      std::shared_ptr<opcua::ClientSession> s,
      Tracer& tracer = Tracer::None())
      : session_{std::move(s)}, tracer_{tracer} {}

  scada::CoStatusOr<std::vector<scada::DataValue>> Read(
      scada::ServiceContext context,
      std::vector<scada::ReadValueId> inputs) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> Write(
      scada::ServiceContext context,
      std::vector<scada::WriteValue> inputs) override;

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
};

class ClientMethodServiceAdapter : public scada::MethodService {
 public:
  explicit ClientMethodServiceAdapter(std::shared_ptr<opcua::ClientSession> s,
                                      Tracer& tracer = Tracer::None())
      : session_{std::move(s)}, tracer_{tracer} {}

  scada::CoStatusOr<scada::CallResult> Call(
      scada::NodeId node_id,
      scada::NodeId method_id,
      std::vector<scada::Variant> arguments,
      scada::ServiceContext context) override;

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
};

class ClientNodeManagementServiceAdapter : public scada::NodeManagementService {
 public:
  explicit ClientNodeManagementServiceAdapter(
      std::shared_ptr<opcua::ClientSession> s,
      Tracer& tracer = Tracer::None())
      : session_{std::move(s)}, tracer_{tracer} {}

  scada::CoStatusOr<std::vector<scada::AddNodesResult>> AddNodes(
      scada::ServiceContext context,
      std::vector<scada::AddNodesItem> inputs) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> DeleteNodes(
      scada::ServiceContext context,
      std::vector<scada::DeleteNodesItem> inputs) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> AddReferences(
      scada::ServiceContext context,
      std::vector<scada::AddReferencesItem> inputs) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> DeleteReferences(
      scada::ServiceContext context,
      std::vector<scada::DeleteReferencesItem> inputs) override;

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
};

// Wraps an inner opcua MonitoredItemSubscription as the core interface.
class ClientMonitoredItemSubscriptionAdapter
    : public scada::MonitoredItemSubscription {
 public:
  // `context` is the one the subscription was created with, so AddItems can
  // span item creation — where a monitored item's destination is decided —
  // under the caller's trace.
  //
  // `packing` is the owning service's; see `ClientMonitoredItemServiceAdapter`.
  ClientMonitoredItemSubscriptionAdapter(
      std::unique_ptr<opcua::MonitoredItemSubscription> inner,
      scada::ServiceContext context,
      Tracer& tracer,
      SourceNamePacking packing = SourceNamePacking::kResolved)
      : inner_{std::move(inner)},
        context_{std::move(context)},
        tracer_{tracer},
        source_name_packing_{packing} {}

  Awaitable<std::vector<scada::MonitoredItemCreateResult>> AddItems(
      std::vector<scada::MonitoredItemCreateRequest> requests) override;
  Awaitable<std::vector<scada::Status>> RemoveItems(
      std::span<const scada::MonitoredItemId> item_ids) override;
  scada::CoStatusOr<std::vector<scada::MonitoredItemNotification>> ReadNext(
      std::size_t max_count) override;
  void Close(scada::Status status) override;

 private:
  // Takes a RefreshRequiredEvent of an item that asked for a refresh: requests
  // it again and returns true, for the event is not one to deliver (OPC UA
  // Part 9 §5.11.4 RefreshRequiredEventType,
  // https://reference.opcfoundation.org/Core/Part9/v105/docs/5.11.4).
  bool AnswerRefreshRequired(
      const scada::MonitoredItemNotification& notification);

  std::unique_ptr<opcua::MonitoredItemSubscription> inner_;
  // The items whose filter asks for a ConditionRefresh, by client handle.
  std::map<std::uint32_t, scada::MonitoredItemId> refreshed_items_;
  const scada::ServiceContext context_;
  Tracer& tracer_;
  const SourceNamePacking source_name_packing_;
};

// Presents the remote server's subscriptions as the core monitored-item
// service.
class ClientMonitoredItemServiceAdapter : public scada::MonitoredItemService {
 public:
  // `packing` must be `kPacked` only when `s` was opened asking for
  // `scada::kTierMultiLanguageLocale`: it says each arriving event SourceName
  // is a packed payload whose "mul" marker the wire field could not carry.
  // Same contract as `ClientHistoryServiceAdapter`'s. Backlog 819.
  explicit ClientMonitoredItemServiceAdapter(
      std::shared_ptr<opcua::ClientSession> s,
      Tracer& tracer = Tracer::None(),
      SourceNamePacking packing = SourceNamePacking::kResolved)
      : session_{std::move(s)},
        tracer_{tracer},
        source_name_packing_{packing} {}

  scada::StatusOr<std::unique_ptr<scada::MonitoredItemSubscription>>
  CreateSubscription(scada::ServiceContext context,
                     scada::MonitoredItemSubscriptionOptions options) override;

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
  const SourceNamePacking source_name_packing_;
};

// Presents a remote OPC UA historian (reached over the client session) as the
// core history read + update services. Implements both interfaces because the
// SCADA historian exposes both; the server-side router cross-casts a registered
// HistoryService to its update interface (mirrors RootNodeManager).
class ClientHistoryServiceAdapter : public scada::HistoryService,
                                    public scada::HistoryUpdateService {
 public:
  // `packing` must be `kPacked` only when the session this adapter reads
  // through was opened asking for `kTierMultiLanguageLocale` — see
  // `MakeHistorySessionParams`. It says that an arriving SourceName is a packed
  // payload whose "mul" marker the wire field could not carry, so this end
  // re-attaches it; getting it wrong in that direction turns a plain name into
  // a value labelled as packed, which `DecodeMultiLanguage` then returns
  // unchanged, so the cost is a wrong locale label rather than lost text.
  // Backlog 819.
  explicit ClientHistoryServiceAdapter(
      std::shared_ptr<opcua::ClientSession> s,
      Tracer& tracer = Tracer::None(),
      SourceNamePacking packing = SourceNamePacking::kResolved)
      : session_{std::move(s)},
        tracer_{tracer},
        source_name_packing_{packing} {}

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
  std::shared_ptr<opcua::ClientSession> session_;
  Tracer& tracer_;
  SourceNamePacking source_name_packing_;
};

// Assembles a ::DataServices backed by the given opcua client session.
// `tracer` (typically the core module's) makes every context-carrying call
// emit a CLIENT span and propagate its traceparent to the remote tier via the
// OPC UA request header.
//
// `packing` must be `kPacked` exactly when the session is connected asking for
// `scada::kTierMultiLanguageLocale` — a tier-to-tier link. It applies to the
// event SourceNames of live subscriptions and of HistoryReadEvents alike.
::DataServices CreateClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    Tracer& tracer = Tracer::None(),
    SourceNamePacking packing = SourceNamePacking::kResolved);

// Assembles a ::DataServices that translates NodeIds between the client's own
// namespace index space and the remote server's, so a client keeps using its
// compiled-in NamespaceIndexes:: constants against a server that numbers its
// namespaces differently — any tier that publishes only the namespaces it
// serves (ADR 0003).
//
// `local_namespace_uris[i]` is the URI at the CLIENT's NamespaceIndex i (its
// own canonical array). The remote array is learned from the server, never
// assumed: on every (re)connect the session's Server_NamespaceArray (i=2255) is
// matched against `local_namespace_uris` by URI and the bidirectional remapper
// rebuilt. A server namespace absent from `local_namespace_uris` gets a fresh
// client index past the end of that array, stable for the life of the returned
// services; a client namespace the server does not publish reaches the wire as
// an unknown namespace (NamespaceRemapper::BuildByUri). This is deliberately
// model-agnostic — the caller supplies its local array — so this boundary
// layer links no model or config-table vocabulary.
//
// Shared by every OPC UA client of a tier: the desktop client and the
// historian's external history-collection client. OPC UA Part 3 §8.2.2 makes
// the URI the stable identity,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/8.2.2 .
//
// `packing` as for `CreateClientDataServices`.
::DataServices CreateRemappingClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    std::vector<std::string> local_namespace_uris,
    Tracer& tracer = Tracer::None(),
    SourceNamePacking packing = SourceNamePacking::kResolved);

// As above, for one of several connections a client holds at once: the
// client's index space is `local_table`, shared by every connection, and this
// connection's namespaces are `connection`'s entries in it, so two servers
// publishing the same URI get two local indexes and a local index names its
// server (scada::ConnectionNamespaceTable). The overload above is this one with
// a table of its own, seeded with `local_namespace_uris`, as the primary
// connection.
::DataServices CreateRemappingClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    std::shared_ptr<scada::ConnectionNamespaceTable> local_table,
    scada::ConnectionId connection,
    Tracer& tracer = Tracer::None(),
    SourceNamePacking packing = SourceNamePacking::kResolved);

// Probes a peer's Server_ServiceLevel (i=2267) over a throwaway session, so
// probing a standby does not disturb the active session. Shared by the
// redundant inter-tier clients (remote historian / aggregating proxy / remote
// config) for ServiceLevel-aware failover. OPC UA Part 4 §6.6 Non-Transparent
// Redundancy, https://reference.opcfoundation.org/Core/Part4/v105/docs/6.6
//
// `security` must be the link's own: the probe presents the link's
// credentials, so a probe made over SecurityPolicy None sent the password of a
// SignAndEncrypt link in clear text on every reconnect, and against a server
// that refuses None sessions it failed every time, so the link never got past
// "no endpoint reachable". Both until 2026-11-01.
[[nodiscard]] scada::CoStatusOr<scada::UInt8> ProbeServiceLevel(
    AnyExecutor executor,
    transport::TransportFactory& transport_factory,
    std::string endpoint,
    scada::LocalizedText user_name,
    scada::LocalizedText password,
    scada::SessionSecuritySettings security);

}  // namespace scada::opcua_bridge
