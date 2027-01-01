#include "opcua_bridge/service_conversion.h"

#include <chrono>

#include "opcua_bridge/vector_conversion.h"

#include "scada/event_util.h"
#include "scada/locale_negotiation.h"

#include "opcua/events/event_filter.h"
#include "opcua/events/event_util.h"

#include <any>
#include <string>
#include <string_view>
#include <variant>

namespace scada::opcua_bridge {

namespace {

// No configuration's name has a slash in it (kNoConfigurationChosen is one
// slash alone).
constexpr std::string_view kAssistantScopePrefix = "/assistant/";

}  // namespace

std::string ToSessionScope(const std::string& configuration,
                           const std::string& assistant_key) {
  return assistant_key.empty()
             ? configuration
             : std::string{kAssistantScopePrefix} + assistant_key;
}

std::string ConfigurationOfScope(const std::string& session_scope) {
  return session_scope.starts_with(kAssistantScopePrefix) ? std::string{}
                                                          : session_scope;
}

std::string AssistantKeyOfScope(const std::string& session_scope) {
  return session_scope.starts_with(kAssistantScopePrefix)
             ? session_scope.substr(kAssistantScopePrefix.size())
             : std::string{};
}

opcua::ServiceContext ToOpcua(const scada::ServiceContext& c) {
  return opcua::ServiceContext{}
      .with_user_id(ToOpcua(c.user_id()))
      .with_user_rights(c.user_rights())
      .with_request_id(c.request_id())
      .with_trace_id(c.trace_id())
      .with_peer(c.peer())
      .with_locale_ids(c.locale_ids())
      .with_on_behalf_of(ToOpcua(c.on_behalf_of()))
      .with_command_origin(ToOpcua(c.command_origin()))
      .with_session_scope(ToSessionScope(c.configuration(), c.assistant_key()));
}
scada::ServiceContext ToScada(const opcua::ServiceContext& c) {
  return scada::ServiceContext{}
      .with_user_id(ToScada(c.user_id()))
      .with_user_rights(c.user_rights())
      .with_request_id(c.request_id())
      .with_trace_id(c.trace_id())
      .with_peer(c.peer())
      .with_locale_ids(c.locale_ids())
      .with_on_behalf_of(ToScada(c.on_behalf_of()))
      .with_command_origin(ToScada(c.command_origin()))
      .with_configuration(ConfigurationOfScope(c.session_scope()))
      .with_assistant_key(AssistantKeyOfScope(c.session_scope()));
}

opcua::ReadValueId ToOpcua(const scada::ReadValueId& v) {
  return {.node_id = ToOpcua(v.node_id),
          .attribute_id = ToOpcua(v.attribute_id)};
}
scada::ReadValueId ToScada(const opcua::ReadValueId& v) {
  return {.node_id = ToScada(v.node_id),
          .attribute_id = ToScada(v.attribute_id)};
}

opcua::WriteValue ToOpcua(const scada::WriteValue& v) {
  return {.node_id = ToOpcua(v.node_id),
          .attribute_id = ToOpcua(v.attribute_id),
          .value = ToOpcua(v.value),
          .flags = ToOpcua(v.flags)};
}
scada::WriteValue ToScada(const opcua::WriteValue& v) {
  return {.node_id = ToScada(v.node_id),
          .attribute_id = ToScada(v.attribute_id),
          .value = ToScada(v.value),
          .flags = ToScada(v.flags)};
}

opcua::CallResult ToOpcua(const scada::CallResult& v) {
  return {.output_arguments = ToOpcuaVector(v.output_arguments)};
}
scada::CallResult ToScada(const opcua::CallResult& v) {
  return {.output_arguments = ToScadaVector(v.output_arguments)};
}

opcua::BrowseDescription ToOpcua(const scada::BrowseDescription& v) {
  return {.node_id = ToOpcua(v.node_id),
          .direction = ToOpcua(v.direction),
          .reference_type_id = ToOpcua(v.reference_type_id),
          .include_subtypes = v.include_subtypes,
          .node_class_mask = v.node_class_mask,
          .result_mask = v.result_mask};
}
scada::BrowseDescription ToScada(const opcua::BrowseDescription& v) {
  return {.node_id = ToScada(v.node_id),
          .direction = ToScada(v.direction),
          .reference_type_id = ToScada(v.reference_type_id),
          .include_subtypes = v.include_subtypes,
          .node_class_mask = v.node_class_mask,
          .result_mask = v.result_mask};
}

opcua::ReferenceDescription ToOpcua(const scada::ReferenceDescription& v) {
  return {.reference_type_id = ToOpcua(v.reference_type_id),
          .forward = v.forward,
          .node_id = ToOpcua(v.node_id),
          .node_class = ToOpcua(v.node_class),
          .browse_name = ToOpcua(v.browse_name),
          .display_name = ToOpcua(v.display_name),
          .type_definition = ToOpcua(v.type_definition)};
}
scada::ReferenceDescription ToScada(const opcua::ReferenceDescription& v) {
  return {.reference_type_id = ToScada(v.reference_type_id),
          .forward = v.forward,
          .node_id = ToScada(v.node_id),
          .node_class = ToScada(v.node_class),
          .browse_name = ToScada(v.browse_name),
          .display_name = ToScada(v.display_name),
          .type_definition = ToScada(v.type_definition)};
}

opcua::BrowseResult ToOpcua(const scada::BrowseResult& v) {
  return {.status_code = ToOpcua(v.status_code),
          .continuation_point = v.continuation_point,
          .references = ToOpcuaVector(v.references)};
}
scada::BrowseResult ToScada(const opcua::BrowseResult& v) {
  return {.status_code = ToScada(v.status_code),
          .continuation_point = v.continuation_point,
          .references = ToScadaVector(v.references)};
}

opcua::RelativePathElement ToOpcua(const scada::RelativePathElement& v) {
  return {.reference_type_id = ToOpcua(v.reference_type_id),
          .inverse = v.inverse,
          .include_subtypes = v.include_subtypes,
          .target_name = ToOpcua(v.target_name)};
}
scada::RelativePathElement ToScada(const opcua::RelativePathElement& v) {
  return {.reference_type_id = ToScada(v.reference_type_id),
          .inverse = v.inverse,
          .include_subtypes = v.include_subtypes,
          .target_name = ToScada(v.target_name)};
}

opcua::BrowsePath ToOpcua(const scada::BrowsePath& v) {
  return {.node_id = ToOpcua(v.node_id),
          .relative_path = ToOpcuaVector(v.relative_path)};
}
scada::BrowsePath ToScada(const opcua::BrowsePath& v) {
  return {.node_id = ToScada(v.node_id),
          .relative_path = ToScadaVector(v.relative_path)};
}

opcua::BrowsePathTarget ToOpcua(const scada::BrowsePathTarget& v) {
  return {.target_id = ToOpcua(v.target_id),
          .remaining_path_index = v.remaining_path_index};
}
scada::BrowsePathTarget ToScada(const opcua::BrowsePathTarget& v) {
  return {.target_id = ToScada(v.target_id),
          .remaining_path_index = v.remaining_path_index};
}

opcua::BrowsePathResult ToOpcua(const scada::BrowsePathResult& v) {
  return {.status_code = ToOpcua(v.status_code),
          .targets = ToOpcuaVector(v.targets)};
}
scada::BrowsePathResult ToScada(const opcua::BrowsePathResult& v) {
  return {.status_code = ToScada(v.status_code),
          .targets = ToScadaVector(v.targets)};
}

opcua::NodeAttributes ToOpcua(const scada::NodeAttributes& v) {
  opcua::NodeAttributes out;
  out.browse_name = ToOpcua(v.browse_name);
  out.display_name = ToOpcua(v.display_name);
  out.data_type = ToOpcua(v.data_type);
  out.value = ToOpcua(v.value);
  return out;
}
scada::NodeAttributes ToScada(const opcua::NodeAttributes& v) {
  scada::NodeAttributes out;
  out.browse_name = ToScada(v.browse_name);
  out.display_name = ToScada(v.display_name);
  out.data_type = ToScada(v.data_type);
  out.value = ToScada(v.value);
  return out;
}

opcua::AddNodesItem ToOpcua(const scada::AddNodesItem& v) {
  return {.requested_id = ToOpcua(v.requested_id),
          .parent_id = ToOpcua(v.parent_id),
          .node_class = ToOpcua(v.node_class),
          .type_definition_id = ToOpcua(v.type_definition_id),
          .attributes = ToOpcua(v.attributes)};
}
scada::AddNodesItem ToScada(const opcua::AddNodesItem& v) {
  return {.requested_id = ToScada(v.requested_id),
          .parent_id = ToScada(v.parent_id),
          .node_class = ToScada(v.node_class),
          .type_definition_id = ToScada(v.type_definition_id),
          .attributes = ToScada(v.attributes)};
}

opcua::AddNodesResult ToOpcua(const scada::AddNodesResult& v) {
  return {.status_code = ToOpcua(v.status_code),
          .added_node_id = ToOpcua(v.added_node_id)};
}
scada::AddNodesResult ToScada(const opcua::AddNodesResult& v) {
  return {.status_code = ToScada(v.status_code),
          .added_node_id = ToScada(v.added_node_id)};
}

opcua::DeleteNodesItem ToOpcua(const scada::DeleteNodesItem& v) {
  return {.node_id = ToOpcua(v.node_id),
          .delete_target_references = v.delete_target_references};
}
scada::DeleteNodesItem ToScada(const opcua::DeleteNodesItem& v) {
  return {.node_id = ToScada(v.node_id),
          .delete_target_references = v.delete_target_references};
}

opcua::AddReferencesItem ToOpcua(const scada::AddReferencesItem& v) {
  return {.source_node_id = ToOpcua(v.source_node_id),
          .reference_type_id = ToOpcua(v.reference_type_id),
          .forward = v.forward,
          .target_server_uri = v.target_server_uri,
          .target_node_id = ToOpcua(v.target_node_id),
          .target_node_class = ToOpcua(v.target_node_class)};
}
scada::AddReferencesItem ToScada(const opcua::AddReferencesItem& v) {
  return {.source_node_id = ToScada(v.source_node_id),
          .reference_type_id = ToScada(v.reference_type_id),
          .forward = v.forward,
          .target_server_uri = v.target_server_uri,
          .target_node_id = ToScada(v.target_node_id),
          .target_node_class = ToScada(v.target_node_class)};
}

opcua::DeleteReferencesItem ToOpcua(const scada::DeleteReferencesItem& v) {
  return {.source_node_id = ToOpcua(v.source_node_id),
          .reference_type_id = ToOpcua(v.reference_type_id),
          .forward = v.forward,
          .target_node_id = ToOpcua(v.target_node_id),
          .delete_bidirectional = v.delete_bidirectional};
}
scada::DeleteReferencesItem ToScada(const opcua::DeleteReferencesItem& v) {
  return {.source_node_id = ToScada(v.source_node_id),
          .reference_type_id = ToScada(v.reference_type_id),
          .forward = v.forward,
          .target_node_id = ToScada(v.target_node_id),
          .delete_bidirectional = v.delete_bidirectional};
}

opcua::DataChangeFilter ToOpcua(const scada::DataChangeFilter& v) {
  // Core's DataChangeFilter only carries the deadband magnitude. The wire type
  // additionally encodes the trigger and deadband type; a non-zero deadband
  // implies an absolute deadband, which is what the server-side deadband logic
  // (DataChangeFilter §7.22.2) checks for.
  return {.trigger = opcua::DataChangeTrigger::StatusValue,
          .deadband_type = v.deadband_value > 0 ? opcua::DeadbandType::Absolute
                                                : opcua::DeadbandType::None,
          .deadband_value = v.deadband_value};
}
scada::DataChangeFilter ToScada(const opcua::DataChangeFilter& v) {
  return {.deadband_value = v.deadband_value};
}

opcua::AggregateFilter ToOpcua(const scada::AggregateFilter& v) {
  return {.start_time = ToOpcua(v.start_time),
          .interval = ToOpcua(v.interval),
          .aggregate_type = ToOpcua(v.aggregate_type)};
}
scada::AggregateFilter ToScada(const opcua::AggregateFilter& v) {
  return {.start_time = ToScada(v.start_time),
          .interval = ToScada(v.interval),
          .aggregate_type = ToScada(v.aggregate_type)};
}

opcua::EventFilter ToOpcua(const scada::EventFilter& v) {
  opcua::EventFilter out;
  out.types = v.types;
  out.of_type = ToOpcuaVector(v.of_type);
  out.child_of = ToOpcuaVector(v.child_of);
  return out;
}
scada::EventFilter ToScada(const opcua::EventFilter& v) {
  scada::EventFilter out;
  out.types = v.types;
  out.of_type = ToScadaVector(v.of_type);
  out.child_of = ToScadaVector(v.child_of);
  return out;
}

namespace {

// Maps a core MonitoringFilter to/from the wire filter. The wire
// MonitoringFilter is variant<DataChangeFilter, boost::json::value>. A core
// DataChangeFilter maps to the wire DataChangeFilter. Core event/aggregate
// filters use SCADA's own model (event-type/node selection; aggregate
// type/interval) rather than the OPC UA SelectClauses shape, so the bridge
// serializes them into a self-describing json object tagged with "_scada". Both
// ends of the SCADA path are the bridge. An event filter for our server names
// no SelectClauses, and opcuapp then selects its full SCADA list
// (DefaultEventFieldPaths); one for a third-party server names the standard
// list it was asked for (`scada::EventFilter::Fields`). An absent (monostate)
// core filter maps to a missing wire filter.

// The explicit select list a `scada::EventFilter::Fields` stands for; null for
// kScada, which names none and lets our server project its own.
const std::vector<std::vector<std::string>>* SelectFieldPaths(
    scada::EventFilter::Fields fields) {
  switch (fields) {
    case scada::EventFilter::Fields::kScada:
      return nullptr;
    case scada::EventFilter::Fields::kStandard:
      return &opcua::StandardEventFieldPaths();
    case scada::EventFilter::Fields::kStandardWithConditions:
      return &opcua::ConditionEventFieldPaths();
    case scada::EventFilter::Fields::kStandardWithAlarms:
      return &opcua::AlarmEventFieldPaths();
    case scada::EventFilter::Fields::kScadaWithConditions:
      return &opcua::ScadaConditionEventFieldPaths();
  }
  return nullptr;
}

boost::json::value EventFilterToJson(const scada::EventFilter& v) {
  boost::json::array of_type;
  for (const auto& id : v.of_type)
    of_type.emplace_back(id.ToString());
  boost::json::array child_of;
  for (const auto& id : v.child_of)
    child_of.emplace_back(id.ToString());
  boost::json::object json{{"_scada", "event"},
                           {"types", v.types},
                           {"of_type", std::move(of_type)},
                           {"child_of", std::move(child_of)}};
  // A third-party server gets real SelectClauses (OPC UA Part 4 §7.22.3
  // EventFilter,
  // https://reference.opcfoundation.org/Core/Part4/v105/docs/7.22.3); without
  // them opcuapp would send DefaultEventFieldPaths, whose SCADA extensions a
  // strict server rejects (backlog 1055).
  if (const auto* paths = SelectFieldPaths(v.fields)) {
    json["Body"] = opcua::BuildEventFilter(*paths).as_object().at("Body");
  }
  return json;
}

scada::EventFilter EventFilterFromJson(const boost::json::object& obj) {
  scada::EventFilter out;
  if (obj.contains("Body")) {
    const auto paths = opcua::ParseEventFilterFieldPaths(obj);
    if (paths == opcua::StandardEventFieldPaths())
      out.fields = scada::EventFilter::Fields::kStandard;
    else if (paths == opcua::ConditionEventFieldPaths())
      out.fields = scada::EventFilter::Fields::kStandardWithConditions;
    else if (paths == opcua::AlarmEventFieldPaths())
      out.fields = scada::EventFilter::Fields::kStandardWithAlarms;
    else if (paths == opcua::ScadaConditionEventFieldPaths())
      out.fields = scada::EventFilter::Fields::kScadaWithConditions;
  }
  out.types = static_cast<unsigned>(obj.at("types").to_number<std::uint64_t>());
  for (const auto& id : obj.at("of_type").as_array())
    out.of_type.push_back(scada::NodeId::FromString(id.as_string().c_str()));
  for (const auto& id : obj.at("child_of").as_array())
    out.child_of.push_back(scada::NodeId::FromString(id.as_string().c_str()));
  return out;
}

boost::json::value AggregateFilterToJson(const scada::AggregateFilter& v) {
  return boost::json::object{
      {"_scada", "aggregate"},
      {"start_time_us", base::EncodeWireMicroseconds(v.start_time)},
      {"interval_us", v.interval.count()},
      {"aggregate_type", v.aggregate_type.ToString()}};
}

scada::AggregateFilter AggregateFilterFromJson(const boost::json::object& obj) {
  scada::AggregateFilter out;
  out.start_time =
      base::DecodeWireTime(obj.at("start_time_us").to_number<std::int64_t>());
  out.interval = std::chrono::microseconds{
      obj.at("interval_us").to_number<std::int64_t>()};
  out.aggregate_type =
      scada::NodeId::FromString(obj.at("aggregate_type").as_string().c_str());
  return out;
}

std::optional<opcua::MonitoringFilter> ToOpcuaFilter(
    const scada::MonitoringFilter& f) {
  return std::visit(
      [](const auto& x) -> std::optional<opcua::MonitoringFilter> {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, std::monostate>)
          return std::nullopt;
        else if constexpr (std::is_same_v<T, scada::DataChangeFilter>)
          return opcua::MonitoringFilter{ToOpcua(x)};
        else if constexpr (std::is_same_v<T, scada::EventFilter>)
          return opcua::MonitoringFilter{EventFilterToJson(x)};
        else  // scada::AggregateFilter
          return opcua::MonitoringFilter{AggregateFilterToJson(x)};
      },
      f);
}
scada::MonitoringFilter ToScadaFilter(
    const std::optional<opcua::MonitoringFilter>& f) {
  if (!f.has_value())
    return std::monostate{};
  if (const auto* data_change = std::get_if<opcua::DataChangeFilter>(&*f))
    return ToScada(*data_change);
  const auto& json = std::get<boost::json::value>(*f);
  if (json.is_object()) {
    const auto& obj = json.as_object();
    if (const auto* tag = obj.if_contains("_scada");
        tag != nullptr && tag->is_string()) {
      if (tag->as_string() == "event")
        return EventFilterFromJson(obj);
      if (tag->as_string() == "aggregate")
        return AggregateFilterFromJson(obj);
    }
  }
  // Opaque/standard json filter (e.g. OPC UA SelectClauses) we do not map back
  // to a typed core filter.
  return std::monostate{};
}
}  // namespace

// The queue an event MonitoredItem asks for when its caller names none. For an
// event item a queueSize of 1 means only "the minimum queue size the Server
// requires" (OPC UA Part 4 §7.21 MonitoringParameters,
// https://reference.opcfoundation.org/Core/Part4/v105/docs/7.21): with it, of
// two events raised in one publishing interval a server kept one, and every
// event subscriber lost the other — the client's journal dropped an
// open62541 alarm's return to normal ~50 ms after its raise (measured
// 2026-11-30). 0 would ask for the server's default, but our own server
// revises 0 to 1. A server revises a larger request down to its own maximum
// (ours: `max_queue_size`, 10 by default, in
// scada-server-framework/modules/opcua/opcua_module.h). A data item keeps 1:
// the latest value is all its subscribers want.
constexpr size_t kDefaultEventQueueSize = 1000;

opcua::MonitoringParameters ToOpcua(const scada::MonitoringParameters& v) {
  opcua::MonitoringParameters out;
  out.sampling_interval_ms =
      v.sampling_interval.has_value()
          ? std::chrono::duration<double, std::milli>(*v.sampling_interval)
                .count()
          : 0.0;
  out.filter = ToOpcuaFilter(v.filter);
  out.queue_size = static_cast<opcua::UInt32>(
      v.queue_size.value_or(std::holds_alternative<scada::EventFilter>(v.filter)
                                ? kDefaultEventQueueSize
                                : 1));
  return out;
}
scada::MonitoringParameters ToScada(const opcua::MonitoringParameters& v) {
  scada::MonitoringParameters out;
  out.sampling_interval = std::chrono::round<std::chrono::microseconds>(
      std::chrono::duration<double, std::milli>{v.sampling_interval_ms});
  out.filter = ToScadaFilter(v.filter);
  out.queue_size = static_cast<size_t>(v.queue_size);
  return out;
}

opcua::Event ToOpcua(const scada::Event& v, SourceNamePacking packing) {
  opcua::Event out;
  out.event_type_id = ToOpcua(v.event_type_id);
  out.event_id = v.event_id;
  out.time = ToOpcua(v.time);
  out.receive_time = ToOpcua(v.receive_time);
  out.change_mask = v.change_mask;
  out.severity = v.severity;
  out.source_node_id = ToOpcua(v.source_node_id);
  // Part 5 §6.4.2 types SourceName as a `String`, so unlike `message` it has
  // nowhere to carry the "mul" marker that tells a receiver to unpack it. Which
  // way it goes is therefore the CALLER's to say, from the requesting session's
  // locale ids, and the default is to resolve against no preference — Part 4
  // §5.4's "any locale the server has" — which yields the leading translation
  // and never JSON.
  //
  // **`kPacked` is not licensed by a session asking for "mul".** That was tried
  // (50cd12402) on the reasoning that a peer asking for "mul" is entitled to
  // every language and `message` already relies on exactly that. The contract
  // is real; what defeats it is that any client may legally ask for "mul",
  // including a third party with no idea what our JSON is, and it would receive
  // the packed payload in a field the spec says is a plain name.
  // `ToOpcua(LocalizedText)` keeps `message`'s locale field, so a receiver
  // knows to unpack that one; `source_name` arrives as a bare string and
  // `DecodeMultiLanguage` unpacks only a value whose locale is special — so a
  // packed payload sent here is passed on verbatim and displayed. Measured on
  // the demo 2026-09-21: the object column showed
  // `{"t":[["ru","I ВЛ-110 П"],["en","I OHL-110 P"]]}` to every session, which
  // is worse than the wrong language.
  //
  // So the licence is `kTierMultiLanguageLocale`, a private-use tag only our
  // own tiers send, and `RequestsPackedStrings` is the only thing that should
  // ever decide `packing`. Backlog 819.
  out.source_name =
      packing == SourceNamePacking::kPacked
          ? UtfConvert<char>(v.source_name.text)
          : UtfConvert<char>(
                scada::ResolveLocalizedText(v.source_name, {}).text);
  out.user_id = ToOpcua(v.user_id);
  out.value = ToOpcua(v.value);
  out.qualifier = ToOpcua(v.qualifier);
  out.message = ToOpcua(v.message);
  out.acked = v.acked;
  out.acknowledged_time = ToOpcua(v.acknowledged_time);
  out.acknowledged_user_id = ToOpcua(v.acknowledged_user_id);
  out.foreign_event_id = v.foreign_event_id;
  out.condition_id = ToOpcua(v.condition_id);
  out.active = v.active;
  return out;
}
scada::Event ToScada(const opcua::Event& v, SourceNamePacking packing) {
  scada::Event out;
  out.event_type_id = ToScada(v.event_type_id);
  out.event_id = v.event_id;
  out.time = ToScada(v.time);
  out.receive_time = ToScada(v.receive_time);
  out.change_mask = v.change_mask;
  out.severity = v.severity;
  out.source_node_id = ToScada(v.source_node_id);
  // One string in, one language out, with none declared: the wire type says
  // nothing about which language it is.
  //
  // `kPacked` says this session asked the peer for
  // `kTierMultiLanguageLocale`, so the string it sent is a packed payload and
  // the "mul" marker the field could not carry is re-attached here. Labelling
  // it is safe even when the peer ignored the tag and sent one plain name:
  // `DecodeMultiLanguage` returns a malformed payload as itself
  // (`DecodingMalformedMulYieldsTheValueItself`), so the name survives intact
  // and only its declared locale is a white lie — and that locale is dropped
  // again by every projection out of here, all of which take `.text`.
  out.source_name =
      scada::LocalizedText{packing == SourceNamePacking::kPacked
                               ? scada::String{scada::kMultiLanguageLocale}
                               : scada::String{},
                           UtfConvert<char16_t>(v.source_name)};
  out.user_id = ToScada(v.user_id);
  out.value = ToScada(v.value);
  out.qualifier = ToScada(v.qualifier);
  out.message = ToScada(v.message);
  out.acked = v.acked;
  out.acknowledged_time = ToScada(v.acknowledged_time);
  out.acknowledged_user_id = ToScada(v.acknowledged_user_id);
  out.foreign_event_id = v.foreign_event_id;
  out.condition_id = ToScada(v.condition_id);
  out.active = v.active;
  return out;
}

opcua::HistoryReadRawDetails ToOpcua(const scada::HistoryReadRawDetails& v) {
  return {.node_id = ToOpcua(v.node_id),
          .from = ToOpcua(v.from),
          .to = ToOpcua(v.to),
          .max_count = v.max_count,
          .aggregation = ToOpcua(v.aggregation),
          .release_continuation_point = v.release_continuation_point,
          .continuation_point = v.continuation_point};
}
scada::HistoryReadRawDetails ToScada(const opcua::HistoryReadRawDetails& v) {
  return {.node_id = ToScada(v.node_id),
          .from = ToScada(v.from),
          .to = ToScada(v.to),
          .max_count = v.max_count,
          .aggregation = ToScada(v.aggregation),
          .release_continuation_point = v.release_continuation_point,
          .continuation_point = v.continuation_point};
}

opcua::HistoryReadEventsDetails ToOpcua(
    const scada::HistoryReadEventsDetails& v) {
  return {.node_id = ToOpcua(v.node_id),
          .from = ToOpcua(v.from),
          .to = ToOpcua(v.to),
          .filter = ToOpcua(v.filter)};
}
scada::HistoryReadEventsDetails ToScada(
    const opcua::HistoryReadEventsDetails& v) {
  return {.node_id = ToScada(v.node_id),
          .from = ToScada(v.from),
          .to = ToScada(v.to),
          .filter = ToScada(v.filter)};
}

namespace {

// The values of a history service, each with its quality in its StatusCode:
// the wire has no Qualifier, so a sample stored offline would otherwise leave
// as Good (scada::ReportedStatusCode, which a live value goes through too).
// Unlike there, an empty value keeps its status: a stored one is a statement
// about the past, not a value still awaited.
std::vector<opcua::DataValue> ToOpcuaHistory(
    const std::vector<scada::DataValue>& values) {
  std::vector<opcua::DataValue> result;
  result.reserve(values.size());
  for (const scada::DataValue& value : values) {
    result.push_back(ToOpcua(value));
    if (!value.value.is_null()) {
      result.back().status_code = ToOpcua(scada::ReportedStatusCode(value));
    }
  }
  return result;
}

}  // namespace

opcua::HistoryReadRawResult ToOpcua(const scada::HistoryReadRawResult& v) {
  return {.values = ToOpcuaHistory(v.values),
          .continuation_point = v.continuation_point};
}
scada::HistoryReadRawResult ToScada(const opcua::HistoryReadRawResult& v) {
  return {.values = ToScadaVector(v.values),
          .continuation_point = v.continuation_point};
}

opcua::HistoryReadEventsResult ToOpcua(const scada::HistoryReadEventsResult& v,
                                       SourceNamePacking packing) {
  // Not `ToOpcuaVector`: that helper maps a one-argument conversion, and the
  // packing has to reach every event.
  std::vector<opcua::Event> events;
  events.reserve(v.events.size());
  for (const scada::Event& event : v.events)
    events.push_back(ToOpcua(event, packing));
  return {.events = std::move(events)};
}
scada::HistoryReadEventsResult ToScada(const opcua::HistoryReadEventsResult& v,
                                       SourceNamePacking packing) {
  std::vector<scada::Event> events;
  events.reserve(v.events.size());
  for (const opcua::Event& event : v.events)
    events.push_back(ToScada(event, packing));
  return {.events = std::move(events)};
}

opcua::UpdateDataDetails ToOpcua(const scada::UpdateDataDetails& v) {
  // PerformUpdateType is the OPC UA Part 11 §6.8.3 enumeration on both sides
  // with identical wire values, so the cast is value-preserving.
  return {.node_id = ToOpcua(v.node_id),
          .perform_insert_replace =
              static_cast<opcua::PerformUpdateType>(v.perform_insert_replace),
          .values = ToOpcuaHistory(v.values)};
}
scada::UpdateDataDetails ToScada(const opcua::UpdateDataDetails& v) {
  return {.node_id = ToScada(v.node_id),
          .perform_insert_replace =
              static_cast<scada::PerformUpdateType>(v.perform_insert_replace),
          .values = ToScadaVector(v.values)};
}

opcua::UpdateEventDetails ToOpcua(const scada::UpdateEventDetails& v) {
  return {.node_id = ToOpcua(v.node_id),
          .perform_insert_replace =
              static_cast<opcua::PerformUpdateType>(v.perform_insert_replace),
          .events = ToOpcuaVector(v.events)};
}
scada::UpdateEventDetails ToScada(const opcua::UpdateEventDetails& v) {
  return {.node_id = ToScada(v.node_id),
          .perform_insert_replace =
              static_cast<scada::PerformUpdateType>(v.perform_insert_replace),
          .events = ToScadaVector(v.events)};
}

opcua::MonitoredItemSubscriptionOptions ToOpcua(
    const scada::MonitoredItemSubscriptionOptions& v) {
  return {.max_pending_notifications = v.max_pending_notifications,
          .max_batch_size = v.max_batch_size};
}
scada::MonitoredItemSubscriptionOptions ToScada(
    const opcua::MonitoredItemSubscriptionOptions& v) {
  return {.max_pending_notifications = v.max_pending_notifications,
          .max_batch_size = v.max_batch_size};
}

opcua::MonitoredItemCreateRequest ToOpcua(
    const scada::MonitoredItemCreateRequest& v) {
  // The wire request carries the per-item client_handle inside its
  // requested_parameters.
  opcua::MonitoringParameters parameters = ToOpcua(v.parameters);
  parameters.client_handle = v.client_handle;
  return {.item_to_monitor = ToOpcua(v.item_to_monitor),
          .monitoring_mode = opcua::MonitoringMode::Reporting,
          .requested_parameters = std::move(parameters)};
}
scada::MonitoredItemCreateRequest ToScada(
    const opcua::MonitoredItemCreateRequest& v) {
  return {.item_to_monitor = ToScada(v.item_to_monitor),
          .parameters = ToScada(v.requested_parameters),
          .client_handle = v.requested_parameters.client_handle};
}

opcua::MonitoredItemCreateResult ToOpcua(
    const scada::MonitoredItemCreateResult& v) {
  // The wire result has no client_handle field; it is correlated by request
  // order on the caller side.
  return {.status = ToOpcua(v.status), .monitored_item_id = v.item_id};
}
scada::MonitoredItemCreateResult ToScada(
    const opcua::MonitoredItemCreateResult& v) {
  return {.item_id = v.monitored_item_id, .status = ToScada(v.status)};
}

namespace {

// Re-attaches the "mul" marker a packed SourceName lost crossing the wire as a
// plain `String`, for an event rebuilt by `AssembleEvent`. Only scada::Event
// and its DeviceFrameEvent extension carry a SourceName.
void RelabelPackedSourceName(std::any& event) {
  scada::Event* base = std::any_cast<scada::Event>(&event);
  if (!base) {
    if (auto* frame = std::any_cast<scada::DeviceFrameEvent>(&event))
      base = &frame->base;
  }
  if (base && base->source_name.locale.empty())
    base->source_name.locale = scada::String{scada::kMultiLanguageLocale};
}

}  // namespace

scada::MonitoredItemNotification ToScada(const opcua::ItemNotification& n,
                                         SourceNamePacking packing) {
  // The wire notification is one of two standard types. A
  // MonitoredItemNotification (client_handle + DataValue) maps to a core
  // DataChangeNotification. An EventFieldList (client_handle + projected event
  // fields) maps to a core EventNotification; the std::any payload is
  // reassembled from the event fields via the core AssembleEvent. Consumers
  // correlate by client_handle.
  return std::visit(
      [packing](const auto& x) -> scada::MonitoredItemNotification {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, opcua::MonitoredItemNotification>) {
          return scada::DataChangeNotification{.item_id = 0,
                                               .client_handle = x.client_handle,
                                               .value = ToScada(x.value)};
        } else {  // opcua::EventFieldList
          // Reassemble the core event std::any from the wire EventFieldList.
          // OPC UA Part 4 §7.22.3 EventFilter delivers each Event as the field
          // values selected by the SelectClauses,
          // https://reference.opcfoundation.org/Core/Part4/v105/docs/7.22 .
          // Two layouts arrive on the SCADA path: the model-notification
          // payloads (GeneralModelChange / SemanticChange) cross as their
          // per-type DisassembleEvent layout, which AssembleEvent rebuilds by
          // the type id at field 0; a scada::Event payload crosses as the
          // DEFAULT full-fidelity projection (our server's event filter
          // carries no SelectClauses, so the serving side projects
          // DefaultEventFieldPaths) and is rebuilt the same way the
          // HistoryReadEvents decode rebuilds it. A third-party server
          // answers one of the standard lists (backlog 1055). An unrecognized
          // layout yields an empty payload.
          std::vector<scada::Variant> fields = ToScadaVector(x.event_fields);
          std::any event =
              fields.empty() ? std::any{} : scada::AssembleEvent(fields);
          // The notification names no fields, so the select list it answers
          // is told apart by length: our server's full SCADA list, or one of
          // the standard lists a third-party server is asked for.
          const auto* field_paths =
              opcua::KnownEventFieldPathsForCount(x.event_fields.size());
          if (!event.has_value() && field_paths) {
            // Reconstruction fills only the fields the peer actually sent, so a
            // notification carrying no event (a monitored item's initial status
            // report, or any peer that pads the select clauses with nulls)
            // comes back as a default-constructed event. Keep it only if it has
            // an identity: EventId is mandatory and never null for a real event
            // (OPC UA Part 5 §6.4.2 BaseEventType,
            // https://reference.opcfoundation.org/Core/Part5/v105/docs/6.4.2),
            // so a zero id means "there was no event here" — yield an empty
            // payload rather than a phantom one. These fields arrive from
            // outside the process and must degrade, never panic a consumer.
            scada::Event reconstructed = ToScada(
                opcua::ReconstructEventFromFields(*field_paths, x.event_fields),
                packing);
            if (reconstructed.event_id != 0) {
              event = std::any{std::move(reconstructed)};
            }
          } else if (packing == SourceNamePacking::kPacked) {
            // The AssembleEvent route rebuilds SourceName from a bare string
            // too, so it needs the same "mul" label re-attached; see
            // `ToScada(const opcua::Event&, SourceNamePacking)`.
            RelabelPackedSourceName(event);
          }
          return scada::EventNotification{.item_id = 0,
                                          .client_handle = x.client_handle,
                                          .status = scada::StatusCode::Good,
                                          .event = std::move(event)};
        }
      },
      n);
}

opcua::SessionSecuritySettings ToOpcua(
    const scada::SessionSecuritySettings& v) {
  return {.mode = static_cast<opcua::SessionSecuritySettings::Mode>(v.mode),
          .required_policy_uri = v.required_policy_uri,
          .client_certificate_path = v.client_certificate_path,
          .client_private_key_path = v.client_private_key_path,
          .trusted_certificates_dir = v.trusted_certificates_dir,
          .issuer_certificates_dir = v.issuer_certificates_dir,
          .crl_dir = v.crl_dir,
          .rejected_certificates_dir = v.rejected_certificates_dir};
}
scada::SessionSecuritySettings ToScada(
    const opcua::SessionSecuritySettings& v) {
  return {.mode = static_cast<scada::SessionSecuritySettings::Mode>(v.mode),
          .required_policy_uri = v.required_policy_uri,
          .client_certificate_path = v.client_certificate_path,
          .client_private_key_path = v.client_private_key_path,
          .trusted_certificates_dir = v.trusted_certificates_dir,
          .issuer_certificates_dir = v.issuer_certificates_dir,
          .crl_dir = v.crl_dir,
          .rejected_certificates_dir = v.rejected_certificates_dir};
}

opcua::SessionConnectParams ToOpcua(const scada::SessionConnectParams& v) {
  return {.host = v.host,
          .connection_string = v.connection_string,
          .user_name = ToOpcua(v.user_name),
          .password = ToOpcua(v.password),
          .allow_remote_logoff = v.allow_remote_logoff,
          .locale_ids = v.locale_ids,
          .security = ToOpcua(v.security)};
}
scada::SessionConnectParams ToScada(const opcua::SessionConnectParams& v) {
  return {.host = v.host,
          .connection_string = v.connection_string,
          .user_name = ToScada(v.user_name),
          .password = ToScada(v.password),
          .allow_remote_logoff = v.allow_remote_logoff,
          .locale_ids = v.locale_ids,
          .security = ToScada(v.security)};
}

}  // namespace scada::opcua_bridge
