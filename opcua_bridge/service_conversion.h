#pragma once

// Converters for the OPC UA service-interface structs (the parameter and result
// types of AttributeService / ViewService / MethodService /
// NodeManagementService / HistoryService / MonitoredItemService). Builds on the
// foundational converters in conversion.h; every struct here is a mechanical
// aggregate of those.

#include "opcua_bridge/conversion.h"

#include "scada/attribute_service.h"
#include "scada/authentication.h"
#include "scada/event.h"
#include "scada/history_types.h"
#include "scada/method_service.h"
#include "scada/monitored_item.h"
#include "scada/monitoring_parameters.h"
#include "scada/node_attributes.h"
#include "scada/node_management_service.h"
#include "scada/read_value_id.h"
#include "scada/service_context.h"
#include "scada/session_service.h"
#include "scada/view_service.h"
#include "scada/write_flags.h"
#include <chrono>

#include "opcua/events/event.h"
#include "opcua/message.h"
#include "opcua/monitored/monitored_item.h"
#include "opcua/services/attribute_types.h"
#include "opcua/services/history_types.h"
#include "opcua/services/node_management_types.h"
#include "opcua/services/service_context.h"
#include "opcua/services/view_types.h"
#include "opcua/session/authentication.h"
#include "opcua/session/session_types.h"
#include "opcua/types/node_attributes.h"
#include "opcua/types/read_value_id.h"
#include "opcua/types/write_flags.h"

namespace scada::opcua_bridge {

// --- enums (identical underlying values) --------------------------------
inline opcua::AttributeId ToOpcua(scada::AttributeId v) {
  return static_cast<opcua::AttributeId>(v);
}
inline scada::AttributeId ToScada(opcua::AttributeId v) {
  return static_cast<scada::AttributeId>(v);
}
inline opcua::NodeClass ToOpcua(scada::NodeClass v) {
  return static_cast<opcua::NodeClass>(v);
}
inline scada::NodeClass ToScada(opcua::NodeClass v) {
  return static_cast<scada::NodeClass>(v);
}
inline opcua::BrowseDirection ToOpcua(scada::BrowseDirection v) {
  return static_cast<opcua::BrowseDirection>(v);
}
inline scada::BrowseDirection ToScada(opcua::BrowseDirection v) {
  return static_cast<scada::BrowseDirection>(v);
}

// --- Duration (scada::Duration vs opcua::Duration) ----------------
inline opcua::Duration ToOpcua(scada::Duration d) {
  if (d == scada::Duration::max())
    return opcua::Duration::Max();
  if (d == scada::Duration::min())
    return opcua::Duration::Min();
  return opcua::Duration::FromMillisecondsD(
      std::chrono::duration<double, std::milli>(d).count());
}
inline scada::Duration ToScada(opcua::Duration d) {
  if (d.is_max())
    return scada::Duration::max();
  if (d.is_min())
    return scada::Duration::min();
  return std::chrono::microseconds{d.InMicroseconds()};
}

// --- WriteFlags ---------------------------------------------------------
inline opcua::WriteFlags ToOpcua(scada::WriteFlags v) {
  return opcua::WriteFlags{v.raw()};
}
inline scada::WriteFlags ToScada(opcua::WriteFlags v) {
  return scada::WriteFlags{v.raw()};
}

// --- optional<T> helper -------------------------------------------------
template <class T>
auto ToOpcua(const std::optional<T>& v)
    -> std::optional<std::decay_t<decltype(ToOpcua(*v))>> {
  if (!v)
    return std::nullopt;
  return ToOpcua(*v);
}
template <class T>
auto ToScada(const std::optional<T>& v)
    -> std::optional<std::decay_t<decltype(ToScada(*v))>> {
  if (!v)
    return std::nullopt;
  return ToScada(*v);
}

// --- service structs ----------------------------------------------------
opcua::ServiceContext ToOpcua(const scada::ServiceContext&);
scada::ServiceContext ToScada(const opcua::ServiceContext&);

opcua::ReadValueId ToOpcua(const scada::ReadValueId&);
scada::ReadValueId ToScada(const opcua::ReadValueId&);

opcua::WriteValue ToOpcua(const scada::WriteValue&);
scada::WriteValue ToScada(const opcua::WriteValue&);

opcua::CallResult ToOpcua(const scada::CallResult&);
scada::CallResult ToScada(const opcua::CallResult&);

opcua::BrowseDescription ToOpcua(const scada::BrowseDescription&);
scada::BrowseDescription ToScada(const opcua::BrowseDescription&);

opcua::ReferenceDescription ToOpcua(const scada::ReferenceDescription&);
scada::ReferenceDescription ToScada(const opcua::ReferenceDescription&);

opcua::BrowseResult ToOpcua(const scada::BrowseResult&);
scada::BrowseResult ToScada(const opcua::BrowseResult&);

opcua::RelativePathElement ToOpcua(const scada::RelativePathElement&);
scada::RelativePathElement ToScada(const opcua::RelativePathElement&);

opcua::BrowsePath ToOpcua(const scada::BrowsePath&);
scada::BrowsePath ToScada(const opcua::BrowsePath&);

opcua::BrowsePathTarget ToOpcua(const scada::BrowsePathTarget&);
scada::BrowsePathTarget ToScada(const opcua::BrowsePathTarget&);

opcua::BrowsePathResult ToOpcua(const scada::BrowsePathResult&);
scada::BrowsePathResult ToScada(const opcua::BrowsePathResult&);

opcua::NodeAttributes ToOpcua(const scada::NodeAttributes&);
scada::NodeAttributes ToScada(const opcua::NodeAttributes&);

opcua::AddNodesItem ToOpcua(const scada::AddNodesItem&);
scada::AddNodesItem ToScada(const opcua::AddNodesItem&);

opcua::AddNodesResult ToOpcua(const scada::AddNodesResult&);
scada::AddNodesResult ToScada(const opcua::AddNodesResult&);

opcua::DeleteNodesItem ToOpcua(const scada::DeleteNodesItem&);
scada::DeleteNodesItem ToScada(const opcua::DeleteNodesItem&);

opcua::AddReferencesItem ToOpcua(const scada::AddReferencesItem&);
scada::AddReferencesItem ToScada(const opcua::AddReferencesItem&);

opcua::DeleteReferencesItem ToOpcua(const scada::DeleteReferencesItem&);
scada::DeleteReferencesItem ToScada(const opcua::DeleteReferencesItem&);

opcua::DataChangeFilter ToOpcua(const scada::DataChangeFilter&);
scada::DataChangeFilter ToScada(const opcua::DataChangeFilter&);

opcua::AggregateFilter ToOpcua(const scada::AggregateFilter&);
scada::AggregateFilter ToScada(const opcua::AggregateFilter&);

opcua::EventFilter ToOpcua(const scada::EventFilter&);
scada::EventFilter ToScada(const opcua::EventFilter&);

opcua::MonitoringParameters ToOpcua(const scada::MonitoringParameters&);
scada::MonitoringParameters ToScada(const opcua::MonitoringParameters&);

// Whether an event's SourceName crosses this projection resolved to one
// language or still packed. It is a parameter rather than something the
// conversion works out for itself because the answer lives in the SESSION: Part
// 5 §6.4.2 types SourceName as a `String`, so the field it lands in has nowhere
// to carry the "mul" marker, and only the peer that asked for
// `kTierMultiLanguageLocale` can be relied on to unpack it again.
//
// `kResolved` is the default deliberately. Every call site that has not thought
// about it flattens, which is the safe direction: the failure of packing for a
// session that cannot unpack is raw JSON in a journal column (50cd12402,
// reverted), while the failure of flattening is one language instead of
// several. Backlog 819.
enum class SourceNamePacking {
  kResolved,  // one language, already chosen for this session
  kPacked,    // the packed "mul" payload, verbatim
};

opcua::Event ToOpcua(const scada::Event&,
                     SourceNamePacking = SourceNamePacking::kResolved);
scada::Event ToScada(const opcua::Event&,
                     SourceNamePacking = SourceNamePacking::kResolved);

// --- monitored item -----------------------------------------------------
opcua::MonitoredItemSubscriptionOptions ToOpcua(
    const scada::MonitoredItemSubscriptionOptions&);
scada::MonitoredItemSubscriptionOptions ToScada(
    const opcua::MonitoredItemSubscriptionOptions&);

opcua::MonitoredItemCreateRequest ToOpcua(
    const scada::MonitoredItemCreateRequest&);
scada::MonitoredItemCreateRequest ToScada(
    const opcua::MonitoredItemCreateRequest&);

opcua::MonitoredItemCreateResult ToOpcua(
    const scada::MonitoredItemCreateResult&);
scada::MonitoredItemCreateResult ToScada(
    const opcua::MonitoredItemCreateResult&);

// Maps a wire notification (data-change or projected event) back to a core
// notification. A wire MonitoredItemNotification becomes a core
// DataChangeNotification; a wire EventFieldList becomes a core
// EventNotification whose std::any payload is reassembled from the event
// fields. Consumers correlate by client_handle.
//
// `packing` must be `kPacked` only when the session the notification arrived
// on asked its server for `scada::kTierMultiLanguageLocale`; see
// `SourceNamePacking`.
scada::MonitoredItemNotification ToScada(
    const opcua::ItemNotification&,
    SourceNamePacking = SourceNamePacking::kResolved);

opcua::HistoryReadRawDetails ToOpcua(const scada::HistoryReadRawDetails&);
scada::HistoryReadRawDetails ToScada(const opcua::HistoryReadRawDetails&);

opcua::HistoryReadEventsDetails ToOpcua(const scada::HistoryReadEventsDetails&);
scada::HistoryReadEventsDetails ToScada(const opcua::HistoryReadEventsDetails&);

// Each present value goes out with its quality in its StatusCode, as a live one
// does (scada::ReportedStatusCode). The same holds for UpdateDataDetails.
opcua::HistoryReadRawResult ToOpcua(const scada::HistoryReadRawResult&);
scada::HistoryReadRawResult ToScada(const opcua::HistoryReadRawResult&);

opcua::HistoryReadEventsResult ToOpcua(
    const scada::HistoryReadEventsResult&,
    SourceNamePacking = SourceNamePacking::kResolved);
scada::HistoryReadEventsResult ToScada(
    const opcua::HistoryReadEventsResult&,
    SourceNamePacking = SourceNamePacking::kResolved);

opcua::UpdateDataDetails ToOpcua(const scada::UpdateDataDetails&);
scada::UpdateDataDetails ToScada(const opcua::UpdateDataDetails&);

opcua::UpdateEventDetails ToOpcua(const scada::UpdateEventDetails&);
scada::UpdateEventDetails ToScada(const opcua::UpdateEventDetails&);

// --- session ------------------------------------------------------------
opcua::SessionSecuritySettings ToOpcua(const scada::SessionSecuritySettings&);
scada::SessionSecuritySettings ToScada(const opcua::SessionSecuritySettings&);

opcua::SessionConnectParams ToOpcua(const scada::SessionConnectParams&);
scada::SessionConnectParams ToScada(const opcua::SessionConnectParams&);

// --- authentication -----------------------------------------------------
// The one name opcuapp keeps for what a session is limited to
// (opcua::AuthenticationResult::session_scope): a hosted configuration, or an
// assistant with its key. A session is never limited to both; given both, it is
// the assistant's, which has the fewer rights. So an assistant does not take
// the place of its user's own session, who may be allowed only one.
std::string ToSessionScope(const std::string& configuration,
                           const std::string& assistant_key);
// What ToSessionScope() was given: one of the two is empty.
std::string ConfigurationOfScope(const std::string& session_scope);
std::string AssistantKeyOfScope(const std::string& session_scope);

inline opcua::AuthenticationResult ToOpcua(
    const scada::AuthenticationResult& v) {
  return {.user_id = ToOpcua(v.user_id),
          .user_rights = v.user_rights,
          .multi_sessions = v.multi_sessions,
          .session_scope = ToSessionScope(v.configuration, v.assistant_key)};
}
inline scada::AuthenticationResult ToScada(
    const opcua::AuthenticationResult& v) {
  return {.user_id = ToScada(v.user_id),
          .user_rights = v.user_rights,
          .multi_sessions = v.multi_sessions,
          .configuration = ConfigurationOfScope(v.session_scope),
          .assistant_key = AssistantKeyOfScope(v.session_scope)};
}

}  // namespace scada::opcua_bridge
