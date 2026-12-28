#include "opcua_bridge/server_adapters.h"

#include "metrics/trace_attribute_util.h"
#include "opcua_bridge/vector_conversion.h"

#include "scada/data_value.h"
#include "scada/event_util.h"
#include "scada/locale_negotiation.h"

#include "opcua/events/event_filter.h"
#include "opcua/types/co_result.h"

#include <algorithm>
#include <any>
#include <atomic>
#include <variant>

namespace scada::opcua_bridge {
namespace {

// Parses the EventFilter select-clause browse paths from a wire monitoring
// filter, falling back to the default BaseEventType fields when none is
// present.
std::vector<std::vector<std::string>> ParseWireEventFieldPaths(
    const std::optional<opcua::MonitoringFilter>& filter) {
  const auto* raw_filter =
      filter ? std::get_if<boost::json::value>(&*filter) : nullptr;
  if (!raw_filter)
    return opcua::NormalizeEventFieldPaths({});
  return opcua::ParseEventFilterFieldPaths(*raw_filter);
}

// A server-synthesized EventId: the wall clock plus a process-wide counter.
// Unique enough for the "never null" rule, but not resolvable by the
// Acknowledge method, so only for events that are not acknowledgeable.
opcua::EventId SynthesizedEventId() {
  static std::atomic<opcua::UInt64> counter{0};
  return (static_cast<opcua::UInt64>(opcua::DateTime::Now().ToInternalValue())
          << 12) |
         (counter.fetch_add(1, std::memory_order_relaxed) & 0xfff);
}

// Whether `field_paths` is a select list our own peers ask with: none at all
// (normalized to DefaultEventFieldPaths) or the SCADA list plus the condition
// fields (the proxy's downstream event tap). Those peers rebuild a model
// notification from its private DisassembleEvent layout; anyone else gets the
// fields it selected.
bool IsScadaEventFieldList(
    const std::vector<std::vector<std::string>>& field_paths) {
  return field_paths == opcua::DefaultEventFieldPaths() ||
         field_paths == opcua::ScadaConditionEventFieldPaths();
}

// A model notification (GeneralModelChange or SemanticChange) as a plain
// BaseEventType event, for projection onto a standard select list. Only the
// BaseEventType fields are filled; a select clause naming one of the subtype's
// own fields (Changes) projects as null. The Server object is the notifier
// these events are raised on, so it is their SourceNode.
opcua::Event ModelNotificationAsEvent(const std::any& event) {
  opcua::Event result;
  result.event_type_id =
      std::any_cast<scada::SemanticChangeEvent>(&event)
          ? opcua::NodeId{opcua::id::SemanticChangeEventType}
          : opcua::NodeId{opcua::id::GeneralModelChangeEventType};
  result.event_id = SynthesizedEventId();
  result.time = opcua::DateTime::Now();
  result.receive_time = result.time;
  result.severity = opcua::kSeverityMin;
  result.source_node_id = opcua::NodeId{opcua::id::Server};
  result.source_name = "Server";
  return result;
}

// The value of a DeviceFrameEventType property (common/model/nodesets/
// devices.xml) that `field_path` selects, or null when it names none of them.
opcua::Variant DeviceFrameField(const scada::DeviceFrame& frame,
                                const std::vector<std::string>& field_path) {
  if (field_path.size() != 1) {
    return {};
  }
  const std::string& name = field_path[0];
  if (name == "Direction") {
    return ToOpcua(scada::Variant{frame.direction});
  } else if (name == "RawData") {
    return ToOpcua(scada::Variant{frame.raw_data});
  } else if (name == "Format") {
    return ToOpcua(scada::Variant{frame.format});
  } else if (name == "TypeId") {
    return ToOpcua(scada::Variant{frame.type_id});
  } else if (name == "Cause") {
    return ToOpcua(scada::Variant{frame.cause});
  } else if (name == "ObjectAddress") {
    return ToOpcua(scada::Variant{frame.object_address});
  } else if (name == "SendSequence") {
    return ToOpcua(scada::Variant{frame.send_sequence});
  } else if (name == "ReceiveSequence") {
    return ToOpcua(scada::Variant{frame.receive_sequence});
  }
  return {};
}

// A device frame projected onto a standard select list: each clause gets the
// base event's field, or the frame's own property where the clause names one.
std::vector<opcua::Variant> ProjectDeviceFrameEvent(
    const std::vector<std::vector<std::string>>& field_paths,
    const scada::DeviceFrameEvent& event,
    opcua::Event base) {
  std::vector<opcua::Variant> fields =
      opcua::ProjectEventFields(field_paths, std::any{std::move(base)});
  for (std::size_t i = 0; i < field_paths.size() && i < fields.size(); ++i) {
    if (opcua::Variant value = DeviceFrameField(event.frame, field_paths[i]);
        !value.is_null()) {
      fields[i] = std::move(value);
    }
  }
  return fields;
}

}  // namespace

// Starts a SERVER span continuing the caller's trace from the request-header
// traceparent (delivered in the opcua ServiceContext by the server runtime),
// and rewrites the context so downstream calls parent from this span.
namespace {

// Splits a "address:port" peer (IPv6 addresses bracketed) into the OTel
// server-span attributes `client.address` / `client.port`,
// https://opentelemetry.io/docs/specs/semconv/general/attributes/#client-attributes.
void SetPeerAttributes(TraceSpan& span, const std::string& peer) {
  if (peer.empty()) {
    return;
  }
  const auto colon = peer.rfind(':');
  if (colon == std::string::npos) {
    span.SetAttribute("client.address", peer);
    return;
  }
  std::string_view address{peer.data(), colon};
  if (address.size() >= 2 && address.front() == '[' && address.back() == ']') {
    address = address.substr(1, address.size() - 2);
  }
  span.SetAttribute("client.address", address);
  span.SetAttribute("client.port", std::string_view{peer}.substr(colon + 1));
}

TraceSpan StartServerSpan(Tracer& tracer,
                          std::string_view name,
                          opcua::ServiceContext& context) {
  TraceSpan span =
      tracer.StartSpan(name, TraceSpanKind::kServer, context.trace_id());
  SetPeerAttributes(span, context.peer());
  // OTel identity convention: `user.id` is the authenticated caller,
  // https://opentelemetry.io/docs/specs/semconv/registry/attributes/user/.
  // Omitted for an anonymous session (null user id).
  if (!context.user_id().is_null()) {
    span.SetAttribute("user.id", context.user_id().ToString());
  }
  if (std::string trace_parent = span.traceparent(); !trace_parent.empty()) {
    context = context.with_trace_id(trace_parent);
  }
  return span;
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

opcua::ServiceCallbacks ServerServiceAdapters::MakeCallbacks() {
  return {
      .read =
          [this](
              opcua::ServiceContext context,
              std::shared_ptr<const std::vector<opcua::ReadValueId>> inputs) {
            return attribute.Read(std::move(context), std::move(inputs));
          },
      .write =
          [this](opcua::ServiceContext context,
                 std::shared_ptr<const std::vector<opcua::WriteValue>> inputs) {
            return attribute.Write(std::move(context), std::move(inputs));
          },
      .browse =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::BrowseDescription> inputs) {
            return view.Browse(std::move(context), std::move(inputs));
          },
      .translate_browse_paths =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::BrowsePath> inputs) {
            return view.TranslateBrowsePaths(std::move(context),
                                             std::move(inputs));
          },
      .call =
          [this](opcua::NodeId node_id, opcua::NodeId method_id,
                 std::vector<opcua::Variant> arguments,
                 opcua::ServiceContext context) {
            return method.Call(std::move(node_id), std::move(method_id),
                               std::move(arguments), std::move(context));
          },
      .history_read_raw =
          [this](opcua::ServiceContext context,
                 opcua::HistoryReadRawDetails details) {
            return history.HistoryReadRaw(std::move(context),
                                          std::move(details));
          },
      .history_read_events =
          [this](opcua::ServiceContext context, opcua::NodeId node_id,
                 opcua::DateTime from, opcua::DateTime to,
                 opcua::EventFilter filter) {
            return history.HistoryReadEvents(std::move(context),
                                             std::move(node_id), from, to,
                                             std::move(filter));
          },
      .history_update =
          [this](opcua::ServiceContext context,
                 opcua::UpdateDataDetails details) {
            return history_update.HistoryUpdateData(std::move(context),
                                                    std::move(details));
          },
      .history_update_event =
          [this](opcua::ServiceContext context,
                 opcua::UpdateEventDetails details) {
            return history_update.HistoryUpdateEvent(std::move(context),
                                                     std::move(details));
          },
      .add_nodes =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::AddNodesItem> inputs) {
            return node_management.AddNodes(std::move(context),
                                            std::move(inputs));
          },
      .delete_nodes =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::DeleteNodesItem> inputs) {
            return node_management.DeleteNodes(std::move(context),
                                               std::move(inputs));
          },
      .add_references =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::AddReferencesItem> inputs) {
            return node_management.AddReferences(std::move(context),
                                                 std::move(inputs));
          },
      .delete_references =
          [this](opcua::ServiceContext context,
                 std::vector<opcua::DeleteReferencesItem> inputs) {
            return node_management.DeleteReferences(std::move(context),
                                                    std::move(inputs));
          },
      .create_subscription =
          [this](opcua::ServiceContext context,
                 opcua::MonitoredItemSubscriptionOptions options) {
            return monitored_item.CreateSubscription(std::move(context),
                                                     std::move(options));
          },
  };
}

// --- AttributeService ---------------------------------------------------
opcua::CoStatusOr<std::vector<opcua::DataValue>> AttributeServiceAdapter::Read(
    opcua::ServiceContext context,
    std::shared_ptr<const std::vector<opcua::ReadValueId>> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/Read", context);
  SetBatchAttributes(span, *inputs, [](const opcua::ReadValueId& input) {
    return input.node_id.ToString();
  });
  auto result = co_await inner_.Read(ToScada(context), ToScadaVector(*inputs));
  // Value is the only attribute fed by a data source that may not have produced
  // anything yet; the rest are address-space metadata whose absence the service
  // already reports as Bad_WrongAttributeId. See scada::ReportedStatusCode
  // (core/scada/data_value.h) for why an empty Variant may not go out at Good.
  if (result.ok()) {
    auto& values = *result;
    const std::size_t count = std::min(values.size(), inputs->size());
    for (std::size_t i = 0; i < count; ++i) {
      if ((*inputs)[i].attribute_id == opcua::AttributeId::Value)
        values[i].status_code = scada::ReportedStatusCode(values[i]);
    }
  }
  co_return ToOpcua(result);
}

opcua::CoStatusOr<std::vector<opcua::StatusCode>>
AttributeServiceAdapter::Write(
    opcua::ServiceContext context,
    std::shared_ptr<const std::vector<opcua::WriteValue>> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/Write", context);
  auto result = co_await inner_.Write(ToScada(context), ToScadaVector(*inputs));
  co_return ToOpcua(result);
}

// --- ViewService --------------------------------------------------------
opcua::CoStatusOr<std::vector<opcua::BrowseResult>> ViewServiceAdapter::Browse(
    opcua::ServiceContext context,
    std::vector<opcua::BrowseDescription> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/Browse", context);
  SetBatchAttributes(span, inputs, [](const opcua::BrowseDescription& input) {
    return input.node_id.ToString();
  });
  auto result = co_await inner_.Browse(ToScada(context), ToScadaVector(inputs));
  co_return ToOpcua(result);
}

opcua::CoStatusOr<std::vector<opcua::BrowsePathResult>>
ViewServiceAdapter::TranslateBrowsePaths(
    opcua::ServiceContext context,
    std::vector<opcua::BrowsePath> inputs) {
  // The session's caller travels with the translation, so the server resolves
  // no path through a namespace the caller may not browse (OPC UA Part 3
  // §8.55 PermissionType bit 0 Browse,
  // https://reference.opcfoundation.org/Core/Part3/v105/docs/8.55).
  auto span =
      StartServerSpan(tracer_, "opcua.server/TranslateBrowsePaths", context);
  SetBatchAttributes(span, inputs, [](const opcua::BrowsePath& input) {
    return input.node_id.ToString();
  });
  auto result = co_await inner_.TranslateBrowsePaths(ToScada(context),
                                                     ToScadaVector(inputs));
  co_return ToOpcua(result);
}

// --- MethodService ------------------------------------------------------
opcua::CoStatusOr<opcua::CallResult> MethodServiceAdapter::Call(
    opcua::NodeId node_id,
    opcua::NodeId method_id,
    std::vector<opcua::Variant> arguments,
    opcua::ServiceContext context) {
  // ToScada(const opcua::ServiceContext&) carries the caller's user id and its
  // user_rights bitmask, so the scada MethodService sees the real caller for
  // permission enforcement (e.g. the Call permission at the router).
  auto span = StartServerSpan(tracer_, "opcua.server/Call", context);
  span.SetAttribute("scada.object_node_id", node_id.ToString());
  span.SetAttribute("scada.method_node_id", method_id.ToString());
  auto result =
      co_await inner_.Call(ToScada(node_id), ToScada(method_id),
                           ToScadaVector(arguments), ToScada(context));
  if (!result.ok()) {
    co_return ToOpcua(result.status());
  }
  co_return ToOpcua(*result);
}

// --- NodeManagementService ---------------------------------------------
opcua::CoStatusOr<std::vector<opcua::AddNodesResult>>
NodeManagementServiceAdapter::AddNodes(
    opcua::ServiceContext context,
    std::vector<opcua::AddNodesItem> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/AddNodes", context);
  SetBatchAttributes(span, inputs, [](const opcua::AddNodesItem& input) {
    return input.requested_id.ToString();
  });
  auto result =
      co_await inner_.AddNodes(ToScada(context), ToScadaVector(inputs));
  co_return ToOpcua(result);
}

opcua::CoStatusOr<std::vector<opcua::StatusCode>>
NodeManagementServiceAdapter::DeleteNodes(
    opcua::ServiceContext context,
    std::vector<opcua::DeleteNodesItem> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/DeleteNodes", context);
  SetBatchAttributes(span, inputs, [](const opcua::DeleteNodesItem& input) {
    return input.node_id.ToString();
  });
  auto result =
      co_await inner_.DeleteNodes(ToScada(context), ToScadaVector(inputs));
  co_return ToOpcua(result);
}

opcua::CoStatusOr<std::vector<opcua::StatusCode>>
NodeManagementServiceAdapter::AddReferences(
    opcua::ServiceContext context,
    std::vector<opcua::AddReferencesItem> inputs) {
  auto span = StartServerSpan(tracer_, "opcua.server/AddReferences", context);
  SetBatchAttributes(span, inputs, [](const opcua::AddReferencesItem& input) {
    return input.source_node_id.ToString();
  });
  auto result =
      co_await inner_.AddReferences(ToScada(context), ToScadaVector(inputs));
  co_return ToOpcua(result);
}

opcua::CoStatusOr<std::vector<opcua::StatusCode>>
NodeManagementServiceAdapter::DeleteReferences(
    opcua::ServiceContext context,
    std::vector<opcua::DeleteReferencesItem> inputs) {
  auto span =
      StartServerSpan(tracer_, "opcua.server/DeleteReferences", context);
  SetBatchAttributes(span, inputs,
                     [](const opcua::DeleteReferencesItem& input) {
                       return input.source_node_id.ToString();
                     });
  auto result =
      co_await inner_.DeleteReferences(ToScada(context), ToScadaVector(inputs));
  co_return ToOpcua(result);
}

// --- HistoryService -----------------------------------------------------
opcua::CoStatusOr<opcua::HistoryReadRawResult>
HistoryServiceAdapter::HistoryReadRaw(opcua::ServiceContext context,
                                      opcua::HistoryReadRawDetails details) {
  // The session's caller travels with the read, so the server can require
  // ReadHistory (OPC UA Part 3 §8.55 PermissionType bit 7 ReadHistory,
  // https://reference.opcfoundation.org/Core/Part3/v105/docs/8.55).
  auto span = StartServerSpan(tracer_, "opcua.server/HistoryReadRaw", context);
  span.SetAttribute("scada.node_id", details.node_id.ToString());
  auto result =
      co_await inner_.HistoryReadRaw(ToScada(context), ToScada(details));
  if (!result.ok()) {
    co_return ToOpcua(result.status());
  }
  // The archive keeps the qualifier, which the encoding does not carry. A
  // sample without a value is left alone: its status already says why.
  for (scada::DataValue& value : result->values) {
    if (!value.value.is_null())
      value.status_code = scada::ReportedStatusCode(value);
  }
  co_return ToOpcua(*result);
}

opcua::CoStatusOr<opcua::HistoryReadEventsResult>
HistoryServiceAdapter::HistoryReadEvents(opcua::ServiceContext context,
                                         opcua::NodeId node_id,
                                         opcua::DateTime from,
                                         opcua::DateTime to,
                                         opcua::EventFilter filter) {
  auto span =
      StartServerSpan(tracer_, "opcua.server/HistoryReadEvents", context);
  span.SetAttribute("scada.node_id", node_id.ToString());
  // The session's caller travels with the read, so the server withholds the
  // events it may not receive (OPC UA Part 3 §8.55 PermissionType bit 11
  // ReceiveEvents,
  // https://reference.opcfoundation.org/Core/Part3/v105/docs/8.55).
  auto result = co_await inner_.HistoryReadEvents(
      ToScada(context), ToScada(node_id), ToScada(from), ToScada(to),
      ToScada(filter));
  if (!result.ok()) {
    co_return ToOpcua(result.status());
  }
  // A stored message carries every language the server could say it in when
  // the event was produced; this session gets one of them. A message stored
  // before events were multi-language resolves to itself.
  const std::vector<scada::String> locale_ids = context.locale_ids();
  for (scada::Event& event : result->events) {
    event.message = scada::ResolveLocalizedText(event.message, locale_ids);
    // And SourceName, for the same reason: it carries every language the source
    // node's DisplayName had. Part 5 §6.4.2 makes its wire field a plain
    // string, so whether the resolved value may stay packed is not this loop's
    // call — it is `packing` below, and for all but our own tiers the answer is
    // no.
    event.source_name =
        scada::ResolveLocalizedText(event.source_name, locale_ids);
  }
  // A peer that asked for the private tier tag knows how to unpack a packed
  // SourceName, so it may have one; anybody else — including a third party
  // legitimately asking for "mul" — gets the one language resolved above.
  // Backlog 819.
  const SourceNamePacking packing = scada::RequestsPackedStrings(locale_ids)
                                        ? SourceNamePacking::kPacked
                                        : SourceNamePacking::kResolved;
  co_return ToOpcua(*result, packing);
}

// --- HistoryUpdateService ----------------------------------------------
opcua::CoStatusOr<std::vector<opcua::StatusCode>>
HistoryUpdateServiceAdapter::HistoryUpdateData(
    opcua::ServiceContext context,
    opcua::UpdateDataDetails details) {
  auto span =
      StartServerSpan(tracer_, "opcua.server/HistoryUpdateData", context);
  span.SetAttribute("scada.node_id", details.node_id.ToString());
  span.SetAttribute("scada.input_count", std::to_string(details.values.size()));
  auto result =
      co_await inner_.HistoryUpdateData(ToScada(context), ToScada(details));
  if (!result.ok()) {
    co_return ToOpcua(result.status());
  }
  co_return ToOpcuaVector(*result);
}

opcua::CoStatusOr<std::vector<opcua::StatusCode>>
HistoryUpdateServiceAdapter::HistoryUpdateEvent(
    opcua::ServiceContext context,
    opcua::UpdateEventDetails details) {
  auto span =
      StartServerSpan(tracer_, "opcua.server/HistoryUpdateEvent", context);
  span.SetAttribute("scada.node_id", details.node_id.ToString());
  auto result =
      co_await inner_.HistoryUpdateEvent(ToScada(context), ToScada(details));
  if (!result.ok()) {
    co_return ToOpcua(result.status());
  }
  co_return ToOpcuaVector(*result);
}

// --- MonitoredItemSubscription -----------------------------------------
opcua::Awaitable<std::vector<opcua::MonitoredItemCreateResult>>
MonitoredItemSubscriptionAdapter::AddItems(
    std::vector<opcua::MonitoredItemCreateRequest> requests) {
  // Remember the EventFilter select-clause paths per client_handle so ReadNext
  // can project core events onto them into a standard wire EventFieldList.
  for (const auto& request : requests) {
    field_paths_by_handle_[request.requested_parameters.client_handle] =
        ParseWireEventFieldPaths(request.requested_parameters.filter);
    if (!event_item_handle_.has_value() &&
        request.item_to_monitor.attribute_id ==
            opcua::AttributeId::EventNotifier) {
      event_item_handle_ = request.requested_parameters.client_handle;
    }
  }
  opcua::ServiceContext context = context_;
  auto span =
      StartServerSpan(tracer_, "opcua.server/CreateMonitoredItems", context);
  SetBatchAttributes(span, requests,
                     [](const opcua::MonitoredItemCreateRequest& request) {
                       return request.item_to_monitor.node_id.ToString();
                     });
  auto results = co_await inner_->AddItems(ToScadaVector(requests));
  co_return ToOpcuaVector(results);
}

opcua::ItemNotification MonitoredItemSubscriptionAdapter::ToItemNotification(
    const scada::MonitoredItemNotification& notification) const {
  return std::visit(
      [this](const auto& x) -> opcua::ItemNotification {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, scada::DataChangeNotification>) {
          // Every sample of a value-less item would otherwise be published as
          // Good over an empty Variant — see scada::ReportedStatusCode
          // (core/scada/data_value.h).
          scada::DataValue value = x.value;
          value.status_code = scada::ReportedStatusCode(value);
          return opcua::MonitoredItemNotification{
              .client_handle = x.client_handle, .value = ToOpcua(value)};
        } else if constexpr (std::is_same_v<T, scada::EventNotification>) {
          // Project the core event onto this item's EventFilter select clauses,
          // producing a standard wire EventFieldList. The core event payload is
          // a std::any carrying a scada::Event; convert it to opcua::Event,
          // then project by field path.
          std::vector<std::vector<std::string>> field_paths;
          if (const auto it = field_paths_by_handle_.find(x.client_handle);
              it != field_paths_by_handle_.end()) {
            field_paths = it->second;
          } else {
            field_paths = opcua::NormalizeEventFieldPaths({});
          }
          std::vector<opcua::Variant> event_fields;
          if (const auto* scada_event = std::any_cast<scada::Event>(&x.event)) {
            // SourceName is a plain `String` on the wire (Part 5 §6.4.2), so
            // whether it may stay packed is the subscribing session's call:
            // only a peer that asked for the private tier tag can unpack it.
            // HistoryReadEvents decides the same way. Without this a tier
            // subscriber got the leading translation of every name, and the
            // proxy served it to English clients in Russian. Backlog 819.
            event_fields = opcua::ProjectEventFields(
                field_paths,
                std::any{ToOpcua(*scada_event, source_name_packing_)});
          } else if (const auto* frame_event =
                         std::any_cast<scada::DeviceFrameEvent>(&x.event);
                     frame_event && !IsScadaEventFieldList(field_paths)) {
            // A device frame on a standard select list (the web client's
            // device watch): its base event, plus DeviceFrameEventType's own
            // properties where a clause names them. The private layout below
            // is for our peers, which rebuild the frame from it.
            event_fields = ProjectDeviceFrameEvent(
                field_paths, *frame_event,
                ToOpcua(frame_event->base, source_name_packing_));
          } else if (x.event.has_value() &&
                     !IsScadaEventFieldList(field_paths)) {
            // A model notification on a standard select list (the web
            // client's, or any third-party client's): an OfType BaseEventType
            // where clause admits it, and the client reads one field per
            // select clause. The private layout below gave such a client two
            // fields, which it showed as a blank event (backlog 1233).
            event_fields = opcua::ProjectEventFields(
                field_paths, std::any{ModelNotificationAsEvent(x.event)});
          } else if (x.event.has_value()) {
            // Non-system SCADA events (GeneralModelChangeEventType,
            // SemanticChangeEventType) on a SCADA peer's select list: send
            // their full per-type DisassembleEvent layout as the
            // EventFieldList, which the SCADA client reassembles via
            // AssembleEvent (symmetric SCADA-to-SCADA transport). OPC UA Part 4
            // §7.22.3 EventFilter / EventFieldList,
            // https://reference.opcfoundation.org/Core/Part4/v105/docs/7.22 ;
            // Part 3 §9.32.6 GeneralModelChangeEventType,
            // https://reference.opcfoundation.org/Core/Part3/v105/docs/9.32 .
            event_fields = ToOpcuaVector(scada::DisassembleEvent(x.event));
          } else {
            // Payload-less notifications are filtered out in ReadNext (see the
            // comment there); reaching here would mean a caller bypassed it, so
            // emit an empty field list rather than a full projection of nulls
            // that a peer would mistake for a real event.
          }
          return opcua::EventFieldList{.client_handle = x.client_handle,
                                       .event_fields = std::move(event_fields)};
        } else if constexpr (std::is_same_v<T, scada::OverflowNotification>) {
          if (event_item_handle_.has_value()) {
            // Event subscriptions surface the overflow as the standard
            // EventQueueOverflowEventType notification on the event item's
            // handle; it deliberately bypasses where clauses (OPC UA Part 4
            // §7.22,
            // https://reference.opcfoundation.org/Core/Part4/v105/docs/7.22).
            // The bridge has no event-id generator, so the EventId is
            // synthesized from the wall clock plus a process-wide counter —
            // unique enough for the "never null" rule, but not resolvable by
            // the Acknowledge method (overflow events are not ackable).
            opcua::Event overflow_event;
            overflow_event.event_type_id =
                opcua::NodeId{opcua::id::EventQueueOverflowEventType};
            overflow_event.event_id = SynthesizedEventId();
            overflow_event.time = opcua::DateTime::Now();
            overflow_event.receive_time = overflow_event.time;
            overflow_event.severity = opcua::kSeverityCritical;
            overflow_event.source_node_id = opcua::NodeId{opcua::id::Server};
            overflow_event.source_name = "Server";
            // Translated like every other server-emitted message, then
            // resolved to this subscription's LocaleIds: Message is a
            // LocalizedText (Part 5 §6.4.2 BaseEventType,
            // https://reference.opcfoundation.org/Core/Part5/v105/docs/6.4.2)
            // chosen per session (Part 4 §5.4 Locale Negotiation,
            // https://reference.opcfoundation.org/Core/Part4/v105/docs/5.4).
            // Backlog 797.
            constexpr std::string_view kOverflowMessage =
                "Event queue overflowed; event notifications were lost";
            const scada::LocalizedText message =
                translate_message_
                    ? translate_message_(kOverflowMessage)
                    : scada::LocalizedText{
                          u"Event queue overflowed; event notifications were "
                          u"lost"};
            overflow_event.message = ToOpcua(
                scada::ResolveLocalizedText(message, context_.locale_ids()));

            std::vector<std::vector<std::string>> field_paths;
            if (const auto it =
                    field_paths_by_handle_.find(*event_item_handle_);
                it != field_paths_by_handle_.end()) {
              field_paths = it->second;
            } else {
              field_paths = opcua::NormalizeEventFieldPaths({});
            }
            return opcua::EventFieldList{
                .client_handle = *event_item_handle_,
                .event_fields = opcua::ProjectEventFields(
                    field_paths, std::any{std::move(overflow_event)})};
          }
          // Overflow has no client_handle; surface as a status-only data-change
          // notification with handle 0 so the dropped-notifications signal
          // survives by status.
          opcua::DataValue value;
          value.status_code = ToOpcua(x.status).code();
          return opcua::MonitoredItemNotification{.client_handle = 0,
                                                  .value = value};
        } else {
          // ItemStatusNotification: no value or event payload. Surface as a
          // status-only data-change notification so the correlation/status
          // signal still reaches the consumer.
          opcua::DataValue value;
          value.status_code = ToOpcua(x.status).code();
          return opcua::MonitoredItemNotification{
              .client_handle = x.client_handle, .value = value};
        }
      },
      notification);
}

opcua::Awaitable<std::vector<opcua::Status>>
MonitoredItemSubscriptionAdapter::RemoveItems(
    std::span<const opcua::MonitoredItemId> item_ids) {
  // MonitoredItemId is std::uint32_t on both sides.
  auto results = co_await inner_->RemoveItems(item_ids);
  co_return ToOpcuaVector(results);
}

opcua::CoStatusOr<std::vector<opcua::ItemNotification>>
MonitoredItemSubscriptionAdapter::ReadNext(std::size_t max_count) {
  auto result = co_await inner_->ReadNext(max_count);
  if (!result.ok())
    co_return ToOpcua(result.status());
  std::vector<opcua::ItemNotification> notifications;
  notifications.reserve(result->size());
  for (const auto& notification : *result) {
    // An event notification with no payload is the monitored item's initial
    // status report (EventSource::Subscribe fires one as soon as the item is
    // created), not an event. It has no wire representation — an EventFieldList
    // carries event fields and no status — so publishing it can only emit one
    // null Variant per select clause, which a peer cannot tell apart from a
    // real event whose every field happens to be null. That ambiguity is what
    // made the aggregating proxy relay a phantom event with a zero EventId
    // (OPC UA Part 5 §6.4.2 BaseEventType requires a non-null EventId,
    // https://reference.opcfoundation.org/Core/Part5/v105/docs/6.4.2). Drop it.
    if (const auto* event =
            std::get_if<scada::EventNotification>(&notification);
        event && !event->event.has_value()) {
      continue;
    }
    notifications.push_back(ToItemNotification(notification));
  }
  co_return notifications;
}

void MonitoredItemSubscriptionAdapter::Close(opcua::Status status) {
  inner_->Close(ToScada(status));
}

// --- MonitoredItemService ----------------------------------------------
opcua::StatusOr<std::unique_ptr<opcua::MonitoredItemSubscription>>
MonitoredItemServiceAdapter::CreateSubscription(
    opcua::ServiceContext context,
    opcua::MonitoredItemSubscriptionOptions options) {
  auto span =
      StartServerSpan(tracer_, "opcua.server/CreateSubscription", context);
  auto result = inner_.CreateSubscription(ToScada(context), ToScada(options));
  if (!result.ok())
    return ToOpcua(result.status());
  return std::unique_ptr<opcua::MonitoredItemSubscription>{
      std::make_unique<MonitoredItemSubscriptionAdapter>(
          std::move(*result), context, tracer_, translate_message_)};
}

// --- ConditionRefreshSource ---------------------------------------------
opcua::Awaitable<std::vector<opcua::Event>>
ConditionRefreshSourceAdapter::GetRetainedConditions(
    opcua::ServiceContext context,
    opcua::ReadValueId item_to_monitor,
    std::optional<opcua::MonitoringFilter> filter) {
  // The item's content filter, read the way the item itself was created.
  scada::EventFilter event_filter;
  if (filter) {
    const scada::MonitoringParameters parameters =
        ToScada(opcua::MonitoringParameters{.filter = std::move(filter)});
    if (const auto* parsed =
            std::get_if<scada::EventFilter>(&parameters.filter))
      event_filter = *parsed;
  }
  const SourceNamePacking packing =
      scada::RequestsPackedStrings(context.locale_ids())
          ? SourceNamePacking::kPacked
          : SourceNamePacking::kResolved;
  std::vector<scada::Event> events = co_await inner_->GetRetainedConditions(
      ToScada(context), ToScada(item_to_monitor.node_id),
      std::move(event_filter));
  std::vector<opcua::Event> result;
  result.reserve(events.size());
  for (scada::Event& event : events) {
    event.message =
        scada::ResolveLocalizedText(event.message, context.locale_ids());
    result.push_back(ToOpcua(event, packing));
  }
  co_return result;
}

// --- Authenticator ------------------------------------------------------
opcua::CoStatusOr<opcua::AuthenticationResult>
AuthenticatorAdapter::Authenticate(opcua::LocalizedText user_name,
                                   opcua::LocalizedText password) {
  auto result =
      co_await inner_->Authenticate(ToScada(user_name), ToScada(password));
  if (!result.ok())
    co_return ToOpcua(result.status());
  co_return ToOpcua(*result);
}

}  // namespace scada::opcua_bridge
