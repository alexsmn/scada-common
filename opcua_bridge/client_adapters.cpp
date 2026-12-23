#include "opcua_bridge/client_adapters.h"

#include "metrics/trace_attribute_util.h"
#include "opcua/metrics/trace_id.h"
#include "opcua_bridge/vector_conversion.h"
#include "scada/co_result.h"
#include "scada/namespace_remapper.h"
#include "scada/proxy_namespace_table.h"
#include "scada/read_value_id.h"
#include "scada/remapping_services.h"
#include "scada/standard_node_ids.h"

#include <boost/signals2/connection.hpp>

#include <algorithm>
#include <any>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace scada::opcua_bridge {

namespace {

// Starts a CLIENT span parented from the context's trace and rewrites the
// context so the span's traceparent rides `ToOpcua(context)` into the OPC UA
// request header (see ServiceRequestHeader::trace_parent in opcuapp).
TraceSpan StartClientSpan(Tracer& tracer,
                          std::string_view name,
                          scada::ServiceContext& context) {
  TraceSpan span =
      tracer.StartSpan(name, TraceSpanKind::kClient, context.trace_id());
  if (std::string trace_parent = span.traceparent(); !trace_parent.empty()) {
    context = context.with_trace_id(trace_parent);
  }
  return span;
}

// The traceparent for an opcuapp call that takes it as a bare string: the
// context's trace id, which StartClientSpan has already advanced to its own
// span when that span exports, if it is a W3C traceparent; empty otherwise —
// the rule ClientSession applies to calls that take a context. Passing
// `span.traceparent()` instead drops the caller's trace whenever this hop's
// tracer has no exporting sink, as a probe or test client's does.
std::string WireTraceParent(const scada::ServiceContext& context) {
  return opcua::IsW3CTraceParent(context.trace_id()) ? context.trace_id()
                                                     : std::string{};
}

// Annotates a span with a batched request's size and (capped) node ids;
// `node_id_of` projects one input to its node id string.
template <class Items, class NodeIdOf>
void SetBatchAttributes(TraceSpan& span,
                        const Items& items,
                        NodeIdOf&& node_id_of) {
  span.SetAttribute("scada.input_count", std::to_string(std::size(items)));
  span.SetAttribute("scada.node_ids",
                    metrics::JoinForAttribute(items, node_id_of));
}

}  // namespace

// --- SessionService -----------------------------------------------------
Awaitable<void> ClientSessionServiceAdapter::Connect(
    scada::SessionConnectParams params) {
  co_await session_->Connect(ToOpcua(params));
}
scada::CoStatus ClientSessionServiceAdapter::ConnectStatus(
    scada::SessionConnectParams params) {
  co_return ToScada(co_await session_->ConnectStatus(ToOpcua(params)));
}
Awaitable<void> ClientSessionServiceAdapter::Reconnect() {
  co_await session_->Reconnect();
}
Awaitable<void> ClientSessionServiceAdapter::Disconnect() {
  co_await session_->Disconnect();
}

// --- ViewService --------------------------------------------------------
scada::CoStatusOr<std::vector<scada::BrowseResult>>
ClientViewServiceAdapter::Browse(scada::ServiceContext context,
                                 std::vector<scada::BrowseDescription> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/Browse", context);
  SetBatchAttributes(span, inputs, [](const scada::BrowseDescription& input) {
    return input.node_id.ToString();
  });
  auto result =
      co_await session_->Browse(ToOpcua(context), ToOpcuaVector(inputs));
  co_return ToScada(result);
}

scada::CoStatusOr<std::vector<scada::BrowsePathResult>>
ClientViewServiceAdapter::TranslateBrowsePaths(
    scada::ServiceContext context,
    std::vector<scada::BrowsePath> inputs) {
  // The caller's trace continues here; the remote session carries the
  // identity, so the context goes no further than the span.
  auto span =
      StartClientSpan(tracer_, "opcua.client/TranslateBrowsePaths", context);
  SetBatchAttributes(span, inputs, [](const scada::BrowsePath& input) {
    return input.node_id.ToString();
  });
  auto result = co_await session_->TranslateBrowsePaths(
      ToOpcuaVector(inputs), WireTraceParent(context));
  co_return ToScada(result);
}

// --- AttributeService ---------------------------------------------------
scada::CoStatusOr<std::vector<scada::DataValue>>
ClientAttributeServiceAdapter::Read(scada::ServiceContext context,
                                    std::vector<scada::ReadValueId> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/Read", context);
  SetBatchAttributes(span, inputs, [](const scada::ReadValueId& input) {
    return input.node_id.ToString();
  });
  auto opcua_inputs = std::make_shared<const std::vector<opcua::ReadValueId>>(
      ToOpcuaVector(inputs));
  auto result =
      co_await session_->Read(ToOpcua(context), std::move(opcua_inputs));
  co_return ToScada(result);
}

scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientAttributeServiceAdapter::Write(scada::ServiceContext context,
                                     std::vector<scada::WriteValue> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/Write", context);
  SetBatchAttributes(span, inputs, [](const scada::WriteValue& input) {
    return input.node_id.ToString();
  });
  auto opcua_inputs = std::make_shared<const std::vector<opcua::WriteValue>>(
      ToOpcuaVector(inputs));
  auto result =
      co_await session_->Write(ToOpcua(context), std::move(opcua_inputs));
  co_return ToScada(result);
}

// --- MethodService ------------------------------------------------------
scada::CoStatusOr<scada::CallResult> ClientMethodServiceAdapter::Call(
    scada::NodeId node_id,
    scada::NodeId method_id,
    std::vector<scada::Variant> arguments,
    scada::ServiceContext context) {
  auto span = StartClientSpan(tracer_, "opcua.client/Call", context);
  span.SetAttribute("scada.object_node_id", node_id.ToString());
  span.SetAttribute("scada.method_node_id", method_id.ToString());
  // The context carries the traceparent to the wire header. Identity is not
  // sent: it comes from the activated session, and the client has no rights
  // bitmask to hand the server anyway.
  auto result =
      co_await session_->Call(ToOpcua(context), ToOpcua(node_id),
                              ToOpcua(method_id), ToOpcuaVector(arguments));
  if (!result.ok()) {
    co_return ToScada(result.status());
  }
  co_return ToScada(*result);
}

// --- NodeManagementService ---------------------------------------------
scada::CoStatusOr<std::vector<scada::AddNodesResult>>
ClientNodeManagementServiceAdapter::AddNodes(
    scada::ServiceContext context,
    std::vector<scada::AddNodesItem> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/AddNodes", context);
  SetBatchAttributes(span, inputs, [](const scada::AddNodesItem& input) {
    return input.requested_id.ToString();
  });
  auto result =
      co_await session_->AddNodes(ToOpcua(context), ToOpcuaVector(inputs));
  co_return ToScada(result);
}
scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientNodeManagementServiceAdapter::DeleteNodes(
    scada::ServiceContext context,
    std::vector<scada::DeleteNodesItem> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/DeleteNodes", context);
  SetBatchAttributes(span, inputs, [](const scada::DeleteNodesItem& input) {
    return input.node_id.ToString();
  });
  auto result =
      co_await session_->DeleteNodes(ToOpcua(context), ToOpcuaVector(inputs));
  co_return ToScada(result);
}
scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientNodeManagementServiceAdapter::AddReferences(
    scada::ServiceContext context,
    std::vector<scada::AddReferencesItem> inputs) {
  auto span = StartClientSpan(tracer_, "opcua.client/AddReferences", context);
  SetBatchAttributes(span, inputs, [](const scada::AddReferencesItem& input) {
    return input.source_node_id.ToString();
  });
  auto result =
      co_await session_->AddReferences(ToOpcua(context), ToOpcuaVector(inputs));
  co_return ToScada(result);
}
scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientNodeManagementServiceAdapter::DeleteReferences(
    scada::ServiceContext context,
    std::vector<scada::DeleteReferencesItem> inputs) {
  auto span =
      StartClientSpan(tracer_, "opcua.client/DeleteReferences", context);
  SetBatchAttributes(span, inputs,
                     [](const scada::DeleteReferencesItem& input) {
                       return input.source_node_id.ToString();
                     });
  auto result = co_await session_->DeleteReferences(ToOpcua(context),
                                                    ToOpcuaVector(inputs));
  co_return ToScada(result);
}

// --- MonitoredItemSubscription -----------------------------------------
Awaitable<std::vector<scada::MonitoredItemCreateResult>>
ClientMonitoredItemSubscriptionAdapter::AddItems(
    std::vector<scada::MonitoredItemCreateRequest> requests) {
  scada::ServiceContext context = context_;
  auto span =
      StartClientSpan(tracer_, "opcua.client/CreateMonitoredItems", context);
  SetBatchAttributes(span, requests,
                     [](const scada::MonitoredItemCreateRequest& request) {
                       return request.item_to_monitor.node_id.ToString();
                     });
  auto results = co_await inner_->AddItems(ToOpcuaVector(requests));
  for (size_t i = 0; i < requests.size() && i < results.size(); ++i) {
    const auto* filter =
        std::get_if<scada::EventFilter>(&requests[i].parameters.filter);
    if (filter && filter->refresh_conditions && results[i].status.good()) {
      refreshed_items_[requests[i].client_handle] =
          results[i].monitored_item_id;
      inner_->RequestConditionRefresh(results[i].monitored_item_id);
    }
  }
  co_return ToScadaVector(results);
}
Awaitable<std::vector<scada::Status>>
ClientMonitoredItemSubscriptionAdapter::RemoveItems(
    std::span<const scada::MonitoredItemId> item_ids) {
  std::erase_if(refreshed_items_, [item_ids](const auto& item) {
    return std::ranges::find(item_ids, item.second) != item_ids.end();
  });
  // MonitoredItemId is std::uint32_t on both sides.
  auto results = co_await inner_->RemoveItems(item_ids);
  co_return ToScadaVector(results);
}
scada::CoStatusOr<std::vector<scada::MonitoredItemNotification>>
ClientMonitoredItemSubscriptionAdapter::ReadNext(std::size_t max_count) {
  for (;;) {
    auto result = co_await inner_->ReadNext(max_count);
    if (!result.ok())
      co_return ToScada(result.status());
    std::vector<scada::MonitoredItemNotification> notifications;
    notifications.reserve(result->size());
    for (const opcua::ItemNotification& notification : *result) {
      scada::MonitoredItemNotification converted =
          ToScada(notification, source_name_packing_);
      if (!AnswerRefreshRequired(converted))
        notifications.push_back(std::move(converted));
    }
    // Nothing left of a batch that was all RefreshRequired: wait for the next.
    if (!notifications.empty() || result->empty())
      co_return notifications;
  }
}
bool ClientMonitoredItemSubscriptionAdapter::AnswerRefreshRequired(
    const scada::MonitoredItemNotification& notification) {
  const auto* event = std::get_if<scada::EventNotification>(&notification);
  if (!event)
    return false;
  const auto* payload = std::any_cast<scada::Event>(&event->event);
  if (!payload || payload->event_type_id != scada::id::RefreshRequiredEventType)
    return false;
  auto item = refreshed_items_.find(event->client_handle);
  if (item == refreshed_items_.end())
    return false;
  inner_->RequestConditionRefresh(item->second);
  return true;
}
void ClientMonitoredItemSubscriptionAdapter::Close(scada::Status status) {
  inner_->Close(ToOpcua(status));
}

// --- MonitoredItemService ----------------------------------------------
scada::StatusOr<std::unique_ptr<scada::MonitoredItemSubscription>>
ClientMonitoredItemServiceAdapter::CreateSubscription(
    scada::ServiceContext context,
    scada::MonitoredItemSubscriptionOptions options) {
  auto span =
      StartClientSpan(tracer_, "opcua.client/CreateSubscription", context);
  auto result =
      session_->CreateSubscription(ToOpcua(context), ToOpcua(options));
  if (!result.ok())
    return ToScada(result.status());
  return std::unique_ptr<scada::MonitoredItemSubscription>{
      std::make_unique<ClientMonitoredItemSubscriptionAdapter>(
          std::move(*result), context, tracer_, source_name_packing_)};
}

// --- HistoryService / HistoryUpdateService -----------------------------
scada::CoStatusOr<scada::HistoryReadRawResult>
ClientHistoryServiceAdapter::HistoryReadRaw(
    scada::ServiceContext context,
    scada::HistoryReadRawDetails details) {
  // The caller's trace continues here; the remote session carries the
  // identity, so the context goes no further than the span.
  auto span = StartClientSpan(tracer_, "opcua.client/HistoryReadRaw", context);
  span.SetAttribute("scada.node_id", details.node_id.ToString());
  auto result = co_await session_->HistoryReadRaw(ToOpcua(details),
                                                  WireTraceParent(context));
  if (!result.ok()) {
    co_return ToScada(result.status());
  }
  co_return ToScada(*result);
}

scada::CoStatusOr<scada::HistoryReadEventsResult>
ClientHistoryServiceAdapter::HistoryReadEvents(scada::ServiceContext context,
                                               scada::NodeId node_id,
                                               scada::Time from,
                                               scada::Time to,
                                               scada::EventFilter filter) {
  scada::HistoryReadEventsDetails details{.node_id = std::move(node_id),
                                          .from = from,
                                          .to = to,
                                          .filter = std::move(filter)};
  // The caller's trace continues downstream. The caller's identity does not:
  // the downstream judges this link's own session.
  auto span =
      StartClientSpan(tracer_, "opcua.client/HistoryReadEvents", context);
  span.SetAttribute("scada.node_id", details.node_id.ToString());
  auto result = co_await session_->HistoryReadEvents(ToOpcua(details),
                                                     WireTraceParent(context));
  if (!result.ok()) {
    co_return ToScada(result.status());
  }
  co_return ToScada(*result, source_name_packing_);
}

scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientHistoryServiceAdapter::HistoryUpdateData(
    scada::ServiceContext context,
    scada::UpdateDataDetails details) {
  auto span =
      StartClientSpan(tracer_, "opcua.client/HistoryUpdateData", context);
  auto result = co_await session_->HistoryUpdateData(ToOpcua(details),
                                                     WireTraceParent(context));
  if (!result.ok()) {
    co_return ToScada(result.status());
  }
  co_return ToScadaVector(*result);
}

scada::CoStatusOr<std::vector<scada::StatusCode>>
ClientHistoryServiceAdapter::HistoryUpdateEvent(
    scada::ServiceContext context,
    scada::UpdateEventDetails details) {
  auto span =
      StartClientSpan(tracer_, "opcua.client/HistoryUpdateEvent", context);
  auto result = co_await session_->HistoryUpdateEvent(ToOpcua(details),
                                                      WireTraceParent(context));
  if (!result.ok()) {
    co_return ToScada(result.status());
  }
  co_return ToScadaVector(*result);
}

// --- factory ------------------------------------------------------------
::DataServices CreateClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    Tracer& tracer,
    SourceNamePacking packing) {
  ::DataServices services;
  services.session_service_ =
      std::make_shared<ClientSessionServiceAdapter>(session);
  services.view_service_ =
      std::make_shared<ClientViewServiceAdapter>(session, tracer);
  services.attribute_service_ =
      std::make_shared<ClientAttributeServiceAdapter>(session, tracer);
  services.method_service_ =
      std::make_shared<ClientMethodServiceAdapter>(session, tracer);
  services.node_management_service_ =
      std::make_shared<ClientNodeManagementServiceAdapter>(session, tracer);
  services.monitored_item_service_ =
      std::make_shared<ClientMonitoredItemServiceAdapter>(session, tracer,
                                                          packing);
  services.history_service_ =
      std::make_shared<ClientHistoryServiceAdapter>(session, tracer, packing);
  return services;
}

namespace {

// Owns a client session's raw service adapters plus a NamespaceRemapper wrapped
// around them, and keeps the remapper in step with the server's published
// NamespaceArray (ADR 0003).
//
// The remapper is rebuilt on every (re)connect from the server's own
// Server_NamespaceArray (read into the session during activation), matched by
// URI against the client's local table — the remote indexes are learned, never
// assumed. A server namespace the client does not know is appended to
// `local_table_` and gets a fresh local index (backlog 1053); the table lives
// as long as the holder, so that index survives a reconnect and NodeIds the
// client cached before it still name the same namespace. `remapper_` starts
// empty (identity), which is correct: nothing is browsed or subscribed before
// the first connect populates it, and the state callback fires when activation
// completes, before the client acts on the session. The wrappers hold
// references to `remapper_` and to `inner_`, so both must be declared before
// them and outlive them (this holder is kept alive by the aliasing shared_ptrs
// handed back in AsDataServices).
class RemappingClientServices
    : public std::enable_shared_from_this<RemappingClientServices> {
 public:
  RemappingClientServices(
      std::shared_ptr<opcua::ClientSession> session,
      ::DataServices inner,
      std::shared_ptr<scada::ConnectionNamespaceTable> local_table,
      scada::ConnectionId connection,
      Tracer& tracer)
      : session_{std::move(session)},
        inner_{std::move(inner)},
        local_table_{std::move(local_table)},
        connection_{connection},
        view_{*inner_.view_service_, remapper_},
        attribute_{*inner_.attribute_service_, remapper_},
        method_{*inner_.method_service_, remapper_},
        node_management_{*inner_.node_management_service_, remapper_},
        monitored_item_{*inner_.monitored_item_service_, remapper_},
        history_{*inner_.history_service_, remapper_} {
    (void)tracer;
    state_conn_ = session_->SubscribeSessionStateChanged(
        [this](bool connected, const auto&) {
          if (connected) {
            remapper_ = scada::aggregation::NamespaceRemapper::BuildByUri(
                *local_table_, connection_, session_->namespace_table().uris());
          }
        });
  }

  // A ::DataServices whose service pointers alias into this holder, so the
  // holder lives exactly as long as the services the caller keeps. Session and
  // executor pass through unwrapped — neither carries address-space NodeIds
  // that need translation.
  ::DataServices AsDataServices() {
    auto self = shared_from_this();
    ::DataServices services;
    services.session_service_ = {self, inner_.session_service_.get()};
    services.view_service_ = {self, &view_};
    services.attribute_service_ = {self, &attribute_};
    services.method_service_ = {self, &method_};
    services.node_management_service_ = {self, &node_management_};
    services.monitored_item_service_ = {self, &monitored_item_};
    services.history_service_ = {self, &history_};
    services.monitored_item_executor_ = inner_.monitored_item_executor_;
    // GetOrAdd, not Find: every URI the server publishes is in the table from
    // the connect's BuildByUri on, and one it does not publish gets a fresh
    // index the remapper does not own, which reaches the wire as unpublished
    // (kUnpublishedNamespaceIndex) and is refused there as an unknown node.
    services.namespace_index_for_uri_ =
        [self](std::string_view uri) -> std::optional<scada::NamespaceIndex> {
      return self->local_table_->GetOrAdd(self->connection_, uri);
    };
    // Find, never add: an index the table holds is one it handed out, and an
    // index it does not hold names no namespace at all.
    services.namespace_uri_for_index_ =
        [self](scada::NamespaceIndex index) -> std::optional<std::string> {
      return self->local_table_->UriOf(index);
    };
    return services;
  }

 private:
  std::shared_ptr<opcua::ClientSession> session_;
  ::DataServices inner_;
  const std::shared_ptr<scada::ConnectionNamespaceTable> local_table_;
  const scada::ConnectionId connection_;
  scada::aggregation::NamespaceRemapper remapper_;
  scada::aggregation::RemappingViewService view_;
  scada::aggregation::RemappingAttributeService attribute_;
  scada::aggregation::RemappingMethodService method_;
  scada::aggregation::RemappingNodeManagementService node_management_;
  scada::aggregation::RemappingMonitoredItemService monitored_item_;
  scada::aggregation::RemappingHistoryService history_;
  boost::signals2::scoped_connection state_conn_;
};

}  // namespace

::DataServices CreateRemappingClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    std::vector<std::string> local_namespace_uris,
    Tracer& tracer,
    SourceNamePacking packing) {
  return CreateRemappingClientDataServices(
      std::move(session),
      std::make_shared<scada::ConnectionNamespaceTable>(
          std::move(local_namespace_uris)),
      scada::kPrimaryConnection, tracer, packing);
}

::DataServices CreateRemappingClientDataServices(
    std::shared_ptr<opcua::ClientSession> session,
    std::shared_ptr<scada::ConnectionNamespaceTable> local_table,
    scada::ConnectionId connection,
    Tracer& tracer,
    SourceNamePacking packing) {
  ::DataServices inner = CreateClientDataServices(session, tracer, packing);
  auto holder = std::make_shared<RemappingClientServices>(
      std::move(session), std::move(inner), std::move(local_table), connection,
      tracer);
  return holder->AsDataServices();
}

scada::CoStatusOr<scada::UInt8> ProbeServiceLevel(
    AnyExecutor executor,
    transport::TransportFactory& transport_factory,
    std::string endpoint,
    scada::LocalizedText user_name,
    scada::LocalizedText password,
    scada::SessionSecuritySettings security) {
  auto probe = std::make_shared<opcua::ClientSession>(std::move(executor),
                                                      transport_factory);
  auto services = CreateClientDataServices(probe);
  auto status = co_await services.session_service_->ConnectStatus(
      scada::SessionConnectParams{.connection_string = std::move(endpoint),
                                  .user_name = std::move(user_name),
                                  .password = std::move(password),
                                  .security = std::move(security)});
  if (!status) {
    co_return status;
  }
  auto value = co_await scada::Read(
      *services.attribute_service_, scada::ServiceContext{},
      scada::ReadValueId{scada::NodeId{scada::id::Server_ServiceLevel}});
  co_await services.session_service_->Disconnect();
  if (!scada::IsGood(value.status_code)) {
    co_return scada::Status{value.status_code};
  }
  scada::UInt8 level = 0;
  if (!value.value.get(level)) {
    co_return scada::Status{scada::StatusCode::Bad};
  }
  co_return level;
}

}  // namespace scada::opcua_bridge
