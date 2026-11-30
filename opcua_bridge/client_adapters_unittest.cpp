#include "opcua_bridge/client_adapters.h"

#include "scada/event_filter.h"
#include "scada/monitoring_parameters.h"

#include <gtest/gtest.h>

#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace scada::opcua_bridge {
namespace {

// An opcua subscription that answers every AddItems with Good and sequential
// ids, and records which items it was asked to refresh.
class RecordingOpcuaSubscription : public opcua::MonitoredItemSubscription {
 public:
  explicit RecordingOpcuaSubscription(
      std::vector<opcua::MonitoredItemId>& refreshed)
      : refreshed_{refreshed} {}

  opcua::Awaitable<std::vector<opcua::MonitoredItemCreateResult>> AddItems(
      std::vector<opcua::MonitoredItemCreateRequest> requests) override {
    std::vector<opcua::MonitoredItemCreateResult> results;
    for (size_t i = 0; i < requests.size(); ++i) {
      results.push_back({.monitored_item_id = next_id_++});
    }
    co_return results;
  }

  opcua::Awaitable<std::vector<opcua::Status>> RemoveItems(
      std::span<const opcua::MonitoredItemId> item_ids) override {
    co_return std::vector<opcua::Status>(item_ids.size());
  }

  opcua::CoStatusOr<std::vector<opcua::ItemNotification>> ReadNext(
      std::size_t) override {
    co_return std::vector<opcua::ItemNotification>{};
  }

  void Close(opcua::Status) override {}

  void RequestConditionRefresh(opcua::MonitoredItemId item_id) override {
    refreshed_.push_back(item_id);
  }

 private:
  std::vector<opcua::MonitoredItemId>& refreshed_;
  opcua::MonitoredItemId next_id_ = 1;
};

scada::MonitoredItemCreateRequest MakeEventRequest(bool refresh_conditions) {
  return scada::MonitoredItemCreateRequest{
      .item_to_monitor = {scada::id::Server, scada::AttributeId::EventNotifier},
      .parameters = {.filter = scada::EventFilter{
                         .fields = EventFilter::Fields::kStandardWithAlarms,
                         .refresh_conditions = refresh_conditions}}};
}

// An event item that asks for a ConditionRefresh2 gets one, on its own id;
// one that does not, and a data item, do not (OPC UA Part 9 §5.5.8).
TEST(ClientMonitoredItemSubscriptionAdapterTest,
     OnlyItemsAskingForARefreshAreRefreshed) {
  std::vector<opcua::MonitoredItemId> refreshed;
  ClientMonitoredItemSubscriptionAdapter adapter{
      std::make_unique<RecordingOpcuaSubscription>(refreshed),
      scada::ServiceContext{}, Tracer::None()};

  std::vector<scada::MonitoredItemCreateRequest> requests{
      MakeEventRequest(/*refresh_conditions=*/false),
      MakeEventRequest(/*refresh_conditions=*/true),
      scada::MonitoredItemCreateRequest{
          .item_to_monitor = {scada::NodeId{84u}, scada::AttributeId::Value}},
  };

  boost::asio::io_context io;
  std::optional<std::vector<scada::MonitoredItemCreateResult>> results;
  boost::asio::co_spawn(
      io,
      [&]() -> Awaitable<void> {
        results = co_await adapter.AddItems(requests);
      },
      boost::asio::detached);
  io.run();

  ASSERT_TRUE(results.has_value());
  ASSERT_EQ(results->size(), 3u);
  EXPECT_EQ(refreshed, std::vector<opcua::MonitoredItemId>{2});
}

}  // namespace
}  // namespace scada::opcua_bridge
