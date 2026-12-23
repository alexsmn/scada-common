#include "events/event_fetcher_builder.h"

#include "base/boost_log.h"
#include "common/coroutine_service_resolver.h"
#include "common/data_services_util.h"
#include "common/session_proxy_notifier.h"
#include "events/event_ack_queue.h"
#include "events/event_fetcher.h"
#include "events/event_storage.h"
#include "scada/history_service.h"
#include "scada/method_service.h"
#include "scada/monitored_item_service.h"
#include "scada/session_service.h"

namespace internal {

struct EventFetcherHolderBase {
  EventFetcherHolderBase(AnyExecutor executor,
                         std::shared_ptr<BoostLogger> /*logger*/)
      : executor_{std::move(executor)},
        nested_logger_{
            std::make_shared<BoostLogger>(LOG_NAME("EventFetcher"))} {}

  AnyExecutor executor_;
  std::shared_ptr<BoostLogger> nested_logger_;
  EventStorage event_storage_;
};

void NormalizeLegacyServices(EventFetcherBuilder& builder) {
  if (scada::data_services::HasServices(builder.data_services_))
    return;

  builder.data_services_ =
      scada::data_services::FromUnownedServices(builder.services_);
}

bool HasRequiredServices(const DataServices& data_services) {
  return data_services.monitored_item_service_ &&
         data_services.history_service_ && data_services.method_service_ &&
         data_services.session_service_;
}

DataServices MakeDataServices(CoroutineEventFetcherBuilder& builder) {
  return DataServices{
      .session_service_ =
          scada::data_services::Unowned(builder.session_service_),
      .history_service_ =
          scada::data_services::Unowned(builder.history_service_),
      .method_service_ = scada::data_services::Unowned(builder.method_service_),
      .monitored_item_service_ =
          scada::data_services::Unowned(builder.monitored_item_service_)};
}

struct EventFetcherServices {
  EventFetcherServices(AnyExecutor executor, EventFetcherBuilder& builder)
      : data_services_{std::move(builder.data_services_)} {
    monitored_item_service_ = &scada::service_resolver::RequireSharedService(
        data_services_.monitored_item_service_);

    history_service_ = &scada::service_resolver::RequireSharedService(
        data_services_.history_service_);
    method_service_ = &scada::service_resolver::RequireSharedService(
        data_services_.method_service_);
    session_service_ = &scada::service_resolver::RequireSharedService(
        data_services_.session_service_);
  }

  DataServices data_services_;
  scada::MonitoredItemService* monitored_item_service_ = nullptr;
  scada::HistoryService* history_service_ = nullptr;
  scada::MethodService* method_service_ = nullptr;
  scada::SessionService* session_service_ = nullptr;
};

struct EventFetcherHolder : EventFetcherHolderBase {
  explicit EventFetcherHolder(EventFetcherBuilder&& builder)
      : EventFetcherHolderBase{std::move(builder.executor_),
                               std::move(builder.logger_)},
        services_{executor_, builder},
        ack_failed_handler_{std::move(builder.ack_failed_handler_)},
        event_id_tag_{builder.event_id_tag_},
        namespace_uri_for_index_{std::move(builder.namespace_uri_for_index_)} {}

  EventFetcherServices services_;
  EventAckFailedHandler ack_failed_handler_;
  scada::EventId event_id_tag_ = 0;
  scada::NamespaceUriForIndex namespace_uri_for_index_;

  EventAckQueue event_ack_queue_{EventAckQueueContext{
      .logger_ = nested_logger_,
      .executor_ = executor_,
      .method_service_ = *services_.method_service_,
      .ack_failed_handler_ = std::move(ack_failed_handler_),
      .event_id_tag_ = event_id_tag_}};

  EventFetcher event_fetcher_{EventFetcherContext{
      .executor_ = executor_,
      .monitored_item_service_ = *services_.monitored_item_service_,
      .history_service_ = *services_.history_service_,
      .logger_ = nested_logger_,
      .event_storage_ = event_storage_,
      .event_ack_queue_ = event_ack_queue_,
      // Decided at sign-in (backlog 1054); in the Qt client the session is a
      // ServerKindSessionService, which says "ours" until told otherwise.
      .foreign_server_ = !services_.session_service_->IsScada(),
      .event_id_tag_ = event_id_tag_,
      .namespace_uri_for_index_ = std::move(namespace_uri_for_index_)}};

  SessionProxyNotifier<EventFetcher> event_fetcher_notifier_{
      event_fetcher_, *services_.session_service_};
};

}  // namespace internal

std::shared_ptr<EventFetcher> EventFetcherBuilder::Build() {
  internal::NormalizeLegacyServices(*this);
  if (!internal::HasRequiredServices(data_services_))
    return nullptr;

  auto event_fetcher_holder =
      std::make_shared<internal::EventFetcherHolder>(std::move(*this));

  return std::shared_ptr<EventFetcher>{event_fetcher_holder,
                                       &event_fetcher_holder->event_fetcher_};
}

std::shared_ptr<EventFetcher> CoroutineEventFetcherBuilder::Build() {
  return EventFetcherBuilder{
      .executor_ = std::move(executor_),
      .logger_ = std::move(logger_),
      .data_services_ = internal::MakeDataServices(*this),
      .ack_failed_handler_ = std::move(ack_failed_handler_),
      .namespace_uri_for_index_ = std::move(namespace_uri_for_index_)}
      .Build();
}
