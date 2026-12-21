#pragma once

// Server-side service adapters: present SCADA `core` services as an opcuapp
// callback bundle. Each method converts its arguments core<-opcua, calls the
// inner core service, and converts the result opcua<-core. The Awaitable type
// is the same boost::asio::awaitable on both sides, so a core coroutine can be
// co_awaited directly inside an opcua one.

#include "base/lifetime.h"
#include "metrics/tracer.h"
#include "opcua_bridge/service_conversion.h"

#include "scada/attribute_service.h"
#include "scada/authentication.h"
#include "scada/event.h"
#include "scada/event_filter.h"
#include "scada/history_service.h"
#include "scada/history_update_service.h"
#include "scada/locale_negotiation.h"
#include "scada/method_service.h"
#include "scada/monitored_item_service.h"
#include "scada/node_management_service.h"
#include "scada/view_service.h"

#include "opcua/services/attribute_types.h"
#include "opcua/services/history_update_types.h"
#include "opcua/services/method_types.h"
#include "opcua/services/node_management_types.h"
#include "opcua/services/service_callbacks.h"
#include "opcua/services/view_types.h"
#include "opcua/session/authentication.h"
#include "opcua/types/co_result.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace scada::opcua_bridge {

class AttributeServiceAdapter {
 public:
  explicit AttributeServiceAdapter(scada::AttributeService& inner
                                       SCADA_LIFETIME_BOUND,
                                   Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<std::vector<opcua::DataValue>> Read(
      opcua::ServiceContext context,
      std::shared_ptr<const std::vector<opcua::ReadValueId>> inputs);

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> Write(
      opcua::ServiceContext context,
      std::shared_ptr<const std::vector<opcua::WriteValue>> inputs);

 private:
  scada::AttributeService& inner_;
  Tracer& tracer_;
};

class ViewServiceAdapter {
 public:
  explicit ViewServiceAdapter(scada::ViewService& inner SCADA_LIFETIME_BOUND,
                              Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<std::vector<opcua::BrowseResult>> Browse(
      opcua::ServiceContext context,
      std::vector<opcua::BrowseDescription> inputs);

  opcua::CoStatusOr<std::vector<opcua::BrowsePathResult>> TranslateBrowsePaths(
      opcua::ServiceContext context,
      std::vector<opcua::BrowsePath> inputs);

 private:
  scada::ViewService& inner_;
  Tracer& tracer_;
};

class MethodServiceAdapter {
 public:
  explicit MethodServiceAdapter(scada::MethodService& inner
                                    SCADA_LIFETIME_BOUND,
                                Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<opcua::CallResult> Call(
      opcua::NodeId node_id,
      opcua::NodeId method_id,
      std::vector<opcua::Variant> arguments,
      opcua::ServiceContext context);

 private:
  scada::MethodService& inner_;
  Tracer& tracer_;
};

class NodeManagementServiceAdapter {
 public:
  explicit NodeManagementServiceAdapter(scada::NodeManagementService& inner
                                            SCADA_LIFETIME_BOUND,
                                        Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<std::vector<opcua::AddNodesResult>> AddNodes(
      opcua::ServiceContext context,
      std::vector<opcua::AddNodesItem> inputs);

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> DeleteNodes(
      opcua::ServiceContext context,
      std::vector<opcua::DeleteNodesItem> inputs);

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> AddReferences(
      opcua::ServiceContext context,
      std::vector<opcua::AddReferencesItem> inputs);

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> DeleteReferences(
      opcua::ServiceContext context,
      std::vector<opcua::DeleteReferencesItem> inputs);

 private:
  scada::NodeManagementService& inner_;
  Tracer& tracer_;
};

class HistoryServiceAdapter {
 public:
  explicit HistoryServiceAdapter(scada::HistoryService& inner
                                     SCADA_LIFETIME_BOUND,
                                 Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<opcua::HistoryReadRawResult> HistoryReadRaw(
      opcua::ServiceContext context,
      opcua::HistoryReadRawDetails details);

  // Takes the session's context so a stored event Message comes back in that
  // session's language (OPC UA Part 5 §6.4.2, Part 4 §5.4). `scada::
  // HistoryService` carries no context, so this endpoint resolves rather than
  // the service interface widening.
  opcua::CoStatusOr<opcua::HistoryReadEventsResult> HistoryReadEvents(
      opcua::ServiceContext context,
      opcua::NodeId node_id,
      opcua::DateTime from,
      opcua::DateTime to,
      opcua::EventFilter filter);

 private:
  scada::HistoryService& inner_;
  Tracer& tracer_;
};

// Adapts a core scada::HistoryUpdateService to the opcua HistoryUpdate wire
// result, converting the StatusOr<per-value StatusCodes> into the wire
// per-value StatusCode vector. OPC UA Part 4 §5.11.5 HistoryUpdate.
class HistoryUpdateServiceAdapter {
 public:
  explicit HistoryUpdateServiceAdapter(scada::HistoryUpdateService& inner
                                           SCADA_LIFETIME_BOUND,
                                       Tracer& tracer = Tracer::None())
      : inner_{inner}, tracer_{tracer} {}

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> HistoryUpdateData(
      opcua::ServiceContext context,
      opcua::UpdateDataDetails details);

  opcua::CoStatusOr<std::vector<opcua::StatusCode>> HistoryUpdateEvent(
      opcua::ServiceContext context,
      opcua::UpdateEventDetails details);

 private:
  scada::HistoryUpdateService& inner_;
  Tracer& tracer_;
};

// Translates a message this bridge produces itself — today only the
// EventQueueOverflowEventType notification — from its English source text
// into every language the server can say it in, packed as one LocalizedText
// (Part 3 §8.5.2.2 "mul"). The bridge resolves the result to each
// subscription's own LocaleIds, exactly as `LocalizingMonitoredItemService`
// resolves every other event message before it reaches the bridge.
//
// It is a seam rather than a call because the catalog lives in the server
// framework (`scada::server::TranslateMessage`), which consumes `common` and so
// cannot be reached from here. An empty translator leaves the English source.
using MessageTranslator =
    std::function<scada::LocalizedText(std::string_view english)>;

// Wraps an inner core MonitoredItemSubscription as the opcua interface. Event
// notifications cross the boundary as the standard wire `EventFieldList`; this
// adapter projects each core event onto the monitored item's EventFilter select
// clauses, so it stores the parsed field paths per client_handle as items are
// added.
class MonitoredItemSubscriptionAdapter
    : public opcua::MonitoredItemSubscription {
 public:
  // `context` is the one the subscription was created with (its trace id is
  // the client's), and `tracer` lets AddItems record where each item was
  // created. Item creation is where a monitored item's destination is decided,
  // so this span — not the subscription's — is the one that attributes an item
  // to the tier that serves it. `translate_message` localizes the overflow
  // event's Message; see `MessageTranslator`.
  MonitoredItemSubscriptionAdapter(
      std::unique_ptr<scada::MonitoredItemSubscription> inner,
      opcua::ServiceContext context,
      Tracer& tracer,
      MessageTranslator translate_message = {})
      : inner_{std::move(inner)},
        context_{std::move(context)},
        source_name_packing_{scada::RequestsPackedStrings(context_.locale_ids())
                                 ? SourceNamePacking::kPacked
                                 : SourceNamePacking::kResolved},
        tracer_{tracer},
        translate_message_{std::move(translate_message)} {}

  opcua::Awaitable<std::vector<opcua::MonitoredItemCreateResult>> AddItems(
      std::vector<opcua::MonitoredItemCreateRequest> requests) override;

  opcua::Awaitable<std::vector<opcua::Status>> RemoveItems(
      std::span<const opcua::MonitoredItemId> item_ids) override;

  opcua::CoStatusOr<std::vector<opcua::ItemNotification>> ReadNext(
      std::size_t max_count) override;

  void Close(opcua::Status status) override;

 private:
  // Converts a single core notification to its standard wire form, projecting
  // core events onto the per-item EventFilter select clauses stored in
  // `field_paths_by_handle_`.
  opcua::ItemNotification ToItemNotification(
      const scada::MonitoredItemNotification& notification) const;

  std::unique_ptr<scada::MonitoredItemSubscription> inner_;
  const opcua::ServiceContext context_;
  // Whether event SourceNames go out packed: only for a subscriber whose
  // session asked for `scada::kTierMultiLanguageLocale`, i.e. one of our own
  // tiers. Decided once, from the locale ids the subscription was created
  // with. See `SourceNamePacking`.
  const SourceNamePacking source_name_packing_;
  Tracer& tracer_;
  const MessageTranslator translate_message_;
  // Event-field select-clause paths parsed from each item's wire filter, keyed
  // by client_handle. Populated in AddItems; consumed in ReadNext to project
  // events into EventFieldList.
  std::unordered_map<std::uint32_t, std::vector<std::vector<std::string>>>
      field_paths_by_handle_;
  // The first event item's (EventNotifier attribute) client handle. When set,
  // a queue overflow surfaces as an EventQueueOverflowEventType notification
  // on this handle (OPC UA Part 4 §7.22); data-only subscriptions keep the
  // status-only degradation.
  std::optional<std::uint32_t> event_item_handle_;
};

class MonitoredItemServiceAdapter {
 public:
  // `translate_message` is handed to every subscription this creates; see
  // `MessageTranslator`.
  explicit MonitoredItemServiceAdapter(scada::MonitoredItemService& inner
                                           SCADA_LIFETIME_BOUND,
                                       Tracer& tracer = Tracer::None(),
                                       MessageTranslator translate_message = {})
      : inner_{inner},
        tracer_{tracer},
        translate_message_{std::move(translate_message)} {}

  opcua::StatusOr<std::unique_ptr<opcua::MonitoredItemSubscription>>
  CreateSubscription(opcua::ServiceContext context,
                     opcua::MonitoredItemSubscriptionOptions options);

 private:
  scada::MonitoredItemService& inner_;
  Tracer& tracer_;
  const MessageTranslator translate_message_;
};

// The core side of `opcua::ConditionRefreshSource`: the retained Conditions a
// server answers ConditionType's ConditionRefresh and ConditionRefresh2 from
// (OPC UA Part 9 §5.5.7 ConditionRefresh Method,
// https://reference.opcfoundation.org/Core/Part9/v105/docs/5.5.7), in core
// types. The session runtime does the rest: the argument and ownership
// checks, the brackets, and the projection onto each item's select clauses.
class RetainedConditionSource {
 public:
  virtual ~RetainedConditionSource() = default;

  // Whether the server answers the refresh methods itself. While false they
  // go to the method service like any other Call.
  [[nodiscard]] virtual bool IsEnabled() const = 0;

  // The latest notification of every retained Condition an event item
  // monitoring `notifier` with `filter` would receive, for `context`'s caller.
  [[nodiscard]] virtual Awaitable<std::vector<scada::Event>>
  GetRetainedConditions(scada::ServiceContext context,
                        scada::NodeId notifier,
                        scada::EventFilter filter) = 0;

  // Calls `handler`, on any thread, while the returned handle lives, when the
  // retained state a client holds can no longer be trusted (OPC UA Part 9 §4.5
  // Condition state synchronization,
  // https://reference.opcfoundation.org/Core/Part9/v105/docs/4.5).
  [[nodiscard]] virtual std::shared_ptr<void> SubscribeRefreshRequired(
      std::function<void()> handler) = 0;
};

// Presents a RetainedConditionSource as the opcua interface. Each Condition
// leaves in the asking session's language: its Message resolved to the
// session's LocaleIds (OPC UA Part 4 §5.4 Locale Negotiation,
// https://reference.opcfoundation.org/Core/Part4/v105/docs/5.4) and its
// SourceName packed only for one of our own tiers, as a live event is by
// `MonitoredItemSubscriptionAdapter`.
class ConditionRefreshSourceAdapter final
    : public opcua::ConditionRefreshSource {
 public:
  explicit ConditionRefreshSourceAdapter(
      std::shared_ptr<RetainedConditionSource> inner)
      : inner_{std::move(inner)} {}

  bool IsEnabled() const override { return inner_->IsEnabled(); }

  opcua::Awaitable<std::vector<opcua::Event>> GetRetainedConditions(
      opcua::ServiceContext context,
      opcua::ReadValueId item_to_monitor,
      std::optional<opcua::MonitoringFilter> filter) override;

  std::shared_ptr<void> SubscribeRefreshRequired(
      std::function<void()> handler) override {
    return inner_->SubscribeRefreshRequired(std::move(handler));
  }

 private:
  const std::shared_ptr<RetainedConditionSource> inner_;
};

// Presents a core authenticator as the opcua interface the server session
// manager consumes.
class AuthenticatorAdapter : public opcua::CoroutineAuthenticator {
 public:
  explicit AuthenticatorAdapter(
      std::shared_ptr<scada::CoroutineAuthenticator> inner)
      : inner_{std::move(inner)} {}

  opcua::CoStatusOr<opcua::AuthenticationResult> Authenticate(
      opcua::LocalizedText user_name,
      opcua::LocalizedText password) override;

 private:
  std::shared_ptr<scada::CoroutineAuthenticator> inner_;
};

// Owns the adapters wrapping a set of core services for opcuapp's server
// runtime. The returned callback bundle captures this object and must not
// outlive it.
struct ServerServiceAdapters {
  // `tracer` (typically the core module's) makes every context-carrying
  // service call emit a SERVER span, continuing the caller's trace from the
  // request header traceparent that opcuapp placed in the ServiceContext.
  // `translate_message` localizes the messages the bridge synthesises itself;
  // see `MessageTranslator`.
  ServerServiceAdapters(
      scada::AttributeService& attribute SCADA_LIFETIME_BOUND,
      scada::ViewService& view SCADA_LIFETIME_BOUND,
      scada::MethodService& method SCADA_LIFETIME_BOUND,
      scada::NodeManagementService& node_management SCADA_LIFETIME_BOUND,
      scada::HistoryService& history SCADA_LIFETIME_BOUND,
      scada::HistoryUpdateService& history_update SCADA_LIFETIME_BOUND,
      scada::MonitoredItemService& monitored_item SCADA_LIFETIME_BOUND,
      Tracer& tracer = Tracer::None(),
      MessageTranslator translate_message = {})
      : attribute{attribute, tracer},
        view{view, tracer},
        method{method, tracer},
        node_management{node_management, tracer},
        history{history, tracer},
        history_update{history_update, tracer},
        monitored_item{monitored_item, tracer, std::move(translate_message)},
        callbacks_{MakeCallbacks()} {}

  const opcua::ServiceCallbacks& callbacks() const SCADA_LIFETIME_BOUND {
    return callbacks_;
  }

  AttributeServiceAdapter attribute;
  ViewServiceAdapter view;
  MethodServiceAdapter method;
  NodeManagementServiceAdapter node_management;
  HistoryServiceAdapter history;
  HistoryUpdateServiceAdapter history_update;
  MonitoredItemServiceAdapter monitored_item;

 private:
  opcua::ServiceCallbacks MakeCallbacks() SCADA_LIFETIME_BOUND;

  opcua::ServiceCallbacks callbacks_;
};

}  // namespace scada::opcua_bridge
