#include "events/event_fetcher.h"

#include "base/awaitable.h"
#include "base/boost_log.h"
#include "base/check.h"
#include "base/range_util.h"
#include "events/event_ack_queue.h"
#include "events/event_observer.h"
#include "events/event_storage.h"
#include "model/devices_node_ids.h"
#include "model/namespace_uris.h"
#include "model/namespaces.h"
#include "scada/event_filter.h"
#include "scada/event_id_codec.h"
#include "scada/history_service.h"
#include "scada/monitored_item.h"
#include "scada/monitored_item_service.h"
#include "scada/monitoring_parameters.h"
#include "scada/read_value_id.h"
#include "scada/standard_node_ids.h"

#include <optional>
#include <ranges>
#include <string>
#include <string_view>

#include "base/debug_util.h"

namespace {

// True for the device protocol-trace events, which the operator's event
// journal must not show.
//
// The subscription below asks for SystemEventType, and DeviceWatchEventType
// subtypes it (common/model/nodesets/devices.xml) — OPC UA event filters match
// subtypes (Part 4 §7.7.3,
// https://reference.opcfoundation.org/Core/Part4/v105/docs/7.7.3), so every
// IEC-104 APDU an edge traces arrives here by design. There is no `OfType` an
// operator feed could ask for instead that would exclude them, so the exclusion
// has to happen on this side.
//
// The two surfaces are deliberately separate: the frame trace belongs to the
// device watch (the `deviceWatch` row in docs/parity/qt-web-parity.json), the
// journal to UC-5 process events. Left unfiltered, a link that is merely alive
// pushes every genuine event off the journal within seconds — measured
// 2026-08-22 against a standalone scada-iec104, where a single idle
// IEC-104 loopback link raised a few hundred trace events per minute, several
// of them 300-byte hex dumps.
//
// DeviceFrameEventType subtypes DeviceWatchEventType, so both are named: a
// frame is raised as scada::DeviceFrameEvent and so does not survive the
// any_cast in the subscription below today, but the history path assembles
// plain scada::Events, and a check that knew only one of the pair would let the
// other through.
//
// The ids are the canonical ones. That is correct on this side of the wire:
// a client session's services are wrapped by
// opcua_bridge::CreateRemappingClientDataServices, which translates the
// server's published namespace indexes back to canonical ones (ADR 0003
// phase 3a) before an event reaches here.
bool IsDeviceTraceEvent(const scada::Event& event) {
  return event.event_type_id == scada::devices::id::DeviceWatchEventType ||
         event.event_type_id == scada::devices::id::DeviceFrameEventType;
}

}  // namespace

EventFetcher::EventFetcher(EventFetcherContext&& context)
    : EventFetcherContext{std::move(context)} {
  event_ack_queue_.SetAckingChangedHandler(
      [this] { event_storage_.NotifyAckingChanged(); });

  event_ack_queue_.SetForeignAcknowledge(
      [this](scada::EventId event_id) {
        return ResolveForeignAckTarget(event_id);
      },
      [this](scada::EventId event_id) { OnForeignAcked(event_id); });

  // Our server is asked for its SCADA field list plus its Condition fields by
  // name (backlog 1117); a server built before them projects those as null,
  // which reads back as plain events. A third-party server is asked for the
  // standard fields and the alarm fields by name; one that does not know
  // AlarmConditionType, or AcknowledgeableConditionType, may reject that whole
  // filter, and is then asked for one list less (OnEventNotification).
  Subscribe(foreign_server_ ? scada::kForeignServerEventFields
                            : scada::EventFilter::Fields::kScadaWithConditions);
}

void EventFetcher::Subscribe(scada::EventFilter::Fields fields) {
  subscribed_fields_ = fields;
  received_event_ = false;
  // Our server raises every journal event as a SystemEventType subtype. A
  // third-party server's alarms are ConditionType subtypes, which an OfType
  // SystemEventType where clause would hide, so it is asked for every event,
  // and for the Conditions that already stand (ForeignServerEventFilter).
  // A proxy of ours forwards the alarms of a third-party server behind it as
  // that server raised them, so ours is asked for ConditionType as well, and
  // for the refresh the proxy answers from the Conditions it retains
  // (docs/product/web-any-server.md, section 4). A tier without such a server
  // refuses the refresh, which changes nothing: its own initial state is the
  // history read (Update).
  monitored_item_ = monitored_item_adapter_.CreateMonitoredItem(
      scada::ReadValueId{scada::id::Server, scada::AttributeId::EventNotifier},
      scada::MonitoringParameters{
          .filter =
              foreign_server_
                  ? scada::ForeignServerEventFilter(fields)
                  : scada::EventFilter{.of_type = {scada::id::SystemEventType,
                                                   scada::id::ConditionType},
                                       .fields = fields,
                                       .refresh_conditions = true}});
  scada::base::Check(monitored_item_);

  monitored_item_->Subscribe(static_cast<scada::EventHandler>(
      [executor = executor_, cancelation = cancelation_.weak_ptr(),
       item = std::weak_ptr<scada::MonitoredItem>{monitored_item_},
       this](scada::Status status, std::any event) mutable {
        CoSpawn(executor, cancelation,
                [this, item, status = std::move(status),
                 event = std::move(event)]() mutable -> Awaitable<void> {
                  // A notification of an item already replaced by a fallback.
                  if (item.lock() != monitored_item_)
                    co_return;
                  OnEventNotification(std::move(status), std::move(event));
                  co_return;
                });
      }));
}

void EventFetcher::OnEventNotification(scada::Status status, std::any event) {
  if (!status) {
    // A server without A&C has no AcknowledgeableConditionType; one may also
    // know Conditions but not alarms. Each refusal asks again with one list
    // less (scada::FewerEventFields).
    if (!received_event_) {
      if (auto fewer = scada::FewerEventFields(subscribed_fields_)) {
        LOG_WARNING(*logger_) << std::format(
            "Event subscription with {} refused ({}); subscribing to {}",
            scada::EventFieldsName(subscribed_fields_), ToString(status),
            scada::EventFieldsName(*fewer));
        Subscribe(*fewer);
      }
    }
    return;
  }

  if (!event.has_value())
    return;

  // Events arrive from a (possibly remote) server; payloads of an unexpected
  // type are ignored.
  if (auto* system_event = std::any_cast<scada::Event>(&event)) {
    received_event_ = true;
    // The brackets of a ConditionRefresh carry no Condition (OPC UA Part 9
    // §5.11.2 RefreshStartEventType and §5.11.3 RefreshEndEventType,
    // https://reference.opcfoundation.org/Core/Part9/v105/docs/5.11.2). The
    // refreshed notifications between them are ordinary ones, which the
    // ConditionFolder folds into the rows they already have.
    if (scada::IsConditionRefreshBracket(*system_event))
      return;
    // The wire id goes into foreign_event_id before the tag is applied.
    scada::Event local = PrepareForeignCondition(std::move(*system_event));
    local.event_id ^= event_id_tag_;
    OnSystemEvents({&local, 1});
  }
}

bool EventFetcher::IsForeignCondition(const scada::Event& event) const {
  if (event.condition_id.is_null())
    return false;
  if (foreign_server_)
    return true;
  const scada::NamespaceIndex index = event.condition_id.namespace_index();
  if (index < scada::NamespaceIndexes::END)
    return false;
  const std::optional<std::string> uri =
      namespace_uri_for_index_ ? namespace_uri_for_index_(index) : std::nullopt;
  return !uri || !uri->starts_with(scada::model::kOwnNamespaceUriPrefix);
}

scada::Event EventFetcher::PrepareForeignCondition(scada::Event event) {
  if (!IsForeignCondition(event))
    return event;

  // The Acknowledge needs the EventId as it came off the wire. An id in our
  // own 8-byte layout was decoded rather than kept; put its bytes back before
  // the folder gives the row its local id.
  if (event.foreign_event_id.empty())
    event.foreign_event_id = scada::EncodeEventIdByteString(event.event_id);

  // A server that refused ActiveState/Id (OPC UA Part 9 §5.8.2
  // AlarmConditionType,
  // https://reference.opcfoundation.org/Core/Part9/v105/docs/5.8.2) leaves its
  // alarm state unknown. It is then taken as standing until acknowledged —
  // what the alarm list did for every event before backlog 1117 — so an
  // acknowledged Condition leaves the list rather than staying forever as
  // "active, acknowledged". Otherwise the server's own ActiveState stands: a
  // Condition that is not an alarm projects it as null, which reads as not
  // active, so it is retained only until acknowledged, as before.
  if (!KnowsActiveState())
    event.active = !event.acked;
  return event;
}

std::optional<ForeignAckTarget> EventFetcher::ResolveForeignAckTarget(
    scada::EventId event_id) const {
  const auto& events = event_storage_.events();
  auto i = events.find(event_id);
  // An event a third-party server's list no longer holds has nothing to call,
  // as a plain one; on our server the ids are its notifications', which the
  // list does not key its rows by.
  if (i == events.end() || !IsForeignCondition(i->second))
    return foreign_server_ ? std::optional{ForeignAckTarget{}} : std::nullopt;
  return ForeignAckTarget{.condition_id = i->second.condition_id,
                          .event_id = i->second.foreign_event_id};
}

void EventFetcher::OnForeignAcked(scada::EventId event_id) {
  const auto& events = event_storage_.events();
  auto i = events.find(event_id);
  if (i == events.end())
    return;
  if (auto current =
          condition_folder_.AcknowledgeLocally(event_id, scada::Now())) {
    // Known only as standing-until-acknowledged (PrepareForeignCondition)
    // where the server refused ActiveState; otherwise an alarm still active
    // stays on the list, acknowledged, until the server says it cleared.
    if (!KnowsActiveState())
      current->active = false;
    StoreCurrentEvents({&*current, 1});
    return;
  }
  scada::Event acked = i->second;
  acked.acked = true;
  acked.acknowledged_time = scada::Now();
  StoreCurrentEvents({&acked, 1});
}

EventFetcher::~EventFetcher() {
  event_ack_queue_.SetAckingChangedHandler(nullptr);
  cancelation_.Cancel();
}

const EventFetcher::EventContainer& EventFetcher::current_events() const {
  return event_storage_.events();
}

void EventFetcher::AddObserver(EventObserver& observer) {
  event_storage_.AddObserver(observer);
}

void EventFetcher::RemoveObserver(EventObserver& observer) {
  event_storage_.RemoveObserver(observer);
}

void EventFetcher::AddItemObserver(const scada::NodeId& node_id,
                                   EventObserver& observer) {
  event_storage_.AddNodeObserver(node_id, observer);
}

void EventFetcher::RemoveItemObserver(const scada::NodeId& node_id,
                                      EventObserver& observer) {
  event_storage_.RemoveNodeObserver(node_id, observer);
}

const EventSet* EventFetcher::GetItemUnackedEvents(
    const scada::NodeId& node_id) const {
  return event_storage_.GetNodeEvents(node_id);
}

bool EventFetcher::IsAlerting(const scada::NodeId& node_id) const {
  const EventSet* events = GetItemUnackedEvents(node_id);
  return events && !events->empty();
}

void EventFetcher::SetSeverityMin(scada::EventSeverity severity) {
  if (severity < scada::kSeverityMin || severity > scada::kSeverityMax)
    return;

  if (severity_min_ == severity)
    return;

  severity_min_ = severity;

  event_ack_queue_.Reset();

  event_storage_.Clear();
  condition_folder_.Clear();

  // A third-party server's standing Conditions come only with the refresh a new
  // event item asks for; the history read returns ours.
  Subscribe(subscribed_fields_);
  Update();
}

void EventFetcher::OnSystemEvents(std::span<const scada::Event> events) {
  std::vector<scada::Event> current_events;
  current_events.reserve(events.size());
  for (const auto& event : events) {
    // The ack queue tracks the wire ids it sent, so it hears of each
    // notification before the folder renames a Condition's to its row id.
    if (event.acked) {
      event_ack_queue_.OnAcked(event.event_id);
    }
    current_events.push_back(condition_folder_.Fold(
        event, IsForeignCondition(event)
                   ? ConditionFolder::AckScope::kCondition
                   : ConditionFolder::AckScope::kNotification));
  }
  StoreCurrentEvents(current_events);
}

void EventFetcher::StoreCurrentEvents(std::span<const scada::Event> events) {
  auto filtered_events =
      events |
      std::views::filter(
          [severity_min = severity_min_](const scada::Event& event) {
            return event.severity >= severity_min && !IsDeviceTraceEvent(event);
          }) |
      to_vector;

  if (!filtered_events.empty()) {
    event_storage_.Update(filtered_events);
  }
}

bool EventFetcher::IsAcking() const {
  return event_ack_queue_.IsAcking();
}

void EventFetcher::AcknowledgeItemEvents(const scada::NodeId& node_id) {
  const EventSet* events = GetItemUnackedEvents(node_id);
  if (!events)
    return;

  // Copied: an acknowledgement may change the set while it is walked.
  std::vector<scada::EventId> event_ids;
  for (auto* event : *events)
    event_ids.push_back(event->event_id);
  for (scada::EventId event_id : event_ids)
    AcknowledgeEvent(event_id);
}

void EventFetcher::AcknowledgeEvent(scada::EventId ack_id) {
  // A third-party server acknowledges a Condition by its row (its latest
  // EventId and ConditionId, ResolveForeignAckTarget). Our server acknowledges
  // notifications, so a Condition's row acknowledges every one of its
  // notifications still unacknowledged — a return to normal does not
  // acknowledge the activation that came before it.
  const auto& events = event_storage_.events();
  auto i = events.find(ack_id);
  if (foreign_server_ || (i != events.end() && IsForeignCondition(i->second))) {
    event_ack_queue_.Ack(ack_id);
    return;
  }
  for (scada::EventId event_id : condition_folder_.UnackedNotifications(ack_id))
    event_ack_queue_.Ack(event_id);
}

void EventFetcher::AcknowledgeAllEvents() {
  std::vector<scada::EventId> event_ids;
  for (const auto& event : event_storage_.events() | std::views::values) {
    // An acknowledged Condition still standing has nothing left to acknowledge.
    if (!event.acked)
      event_ids.push_back(event.event_id);
  }
  for (scada::EventId event_id : event_ids)
    AcknowledgeEvent(event_id);
}

void EventFetcher::Update() {
  // The retained-events read is our server's: the filter it sends names SCADA
  // fields and an ACKED where clause no third-party server answers. RETAINED
  // adds every Condition still active although acknowledged (backlog 1117);
  // UNACKED rides with it so a server built before it answers the
  // unacknowledged set it always did. A
  // third-party server's initial Condition state arrives on the subscription
  // instead, through the ConditionRefresh2 its event item asks for (OPC UA
  // Part 9 §5.5.8 ConditionRefresh2 Method,
  // https://reference.opcfoundation.org/Core/Part9/v105/docs/5.5.8).
  if (foreign_server_)
    return;

  // Not given the token: CoSpawn would hold it until the coroutine ends, and
  // canceled() below would never be true.
  CoSpawn(
      executor_,
      [this, cancelation = cancelation_.ref()]() mutable -> Awaitable<void> {
        if (cancelation.canceled())
          co_return;
        auto result = co_await history_service_.HistoryReadEvents(
            scada::ServiceContext{}, scada::id::Server, {}, {},
            scada::EventFilter{scada::EventFilter::UNACKED |
                               scada::EventFilter::RETAINED});
        if (cancelation.canceled())
          co_return;
        OnHistoryReadEventsComplete(std::move(result));
      });
}

void EventFetcher::OnChannelOpened(const scada::ServiceContext& context) {
  connected_ = true;
  event_ack_queue_.OnChannelOpened(context);
  Update();
}

void EventFetcher::OnChannelClosed() {
  connected_ = false;
}

void EventFetcher::OnHistoryReadEventsComplete(
    scada::StatusOr<scada::HistoryReadEventsResult>&& result) {
  // A failed read is indistinguishable from an empty one here, as before: the
  // fetcher has no error surface and simply leaves the view unchanged.
  if (!result.ok())
    return;
  for (scada::Event& event : result->events)
    event.event_id ^= event_id_tag_;
  OnSystemEvents(std::move(result->events));
}
