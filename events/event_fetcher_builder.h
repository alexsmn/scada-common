#pragma once

#include "base/any_executor.h"
#include "base/boost_log.h"
#include "events/event_ack_queue.h"
#include "model/node_id_util.h"
#include "scada/data_services.h"
#include "scada/services.h"

#include <memory>

class EventFetcher;

namespace scada {
class HistoryService;
class MethodService;
class SessionService;
}  // namespace scada

struct EventFetcherBuilder {
  std::shared_ptr<EventFetcher> Build();

  AnyExecutor executor_;
  std::shared_ptr<BoostLogger> logger_;

  DataServices data_services_;

  // TODO: Switch to `scada::client`.
  scada::services services_;

  // Optional: told when the Server refuses an acknowledgement.
  EventAckFailedHandler ack_failed_handler_ = {};
  // EventFetcherContext::event_id_tag_: nonzero for every server but one of
  // a client that merges several servers' alarms.
  scada::EventId event_id_tag_ = 0;
  // EventFetcherContext::namespace_uri_for_index_.
  scada::NamespaceUriForIndex namespace_uri_for_index_ = {};
};

struct CoroutineEventFetcherBuilder {
  std::shared_ptr<EventFetcher> Build();

  AnyExecutor executor_;
  std::shared_ptr<BoostLogger> logger_;

  // TODO: Switch to `scada::client`.
  scada::MonitoredItemService& monitored_item_service_;
  scada::HistoryService& history_service_;
  scada::MethodService& method_service_;
  scada::SessionService& session_service_;

  // Optional: told when the Server refuses an acknowledgement.
  EventAckFailedHandler ack_failed_handler_ = {};
  // EventFetcherContext::namespace_uri_for_index_.
  scada::NamespaceUriForIndex namespace_uri_for_index_ = {};
};
