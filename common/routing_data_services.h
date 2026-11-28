#pragma once

#include "base/any_executor.h"
#include "scada/attribute_service.h"
#include "scada/connection_namespace_table.h"
#include "scada/history_service.h"
#include "scada/legacy_monitored_item_adapter.h"
#include "scada/method_service.h"
#include "scada/monitored_item_service.h"
#include "scada/services.h"
#include "scada/view_service.h"

#include <map>
#include <memory>

// The client's data services when it holds sessions to several servers at
// once. Each request goes to the connection that owns its node, found by the
// node's namespace index in the shared scada::ConnectionNamespaceTable; a
// batch is split by owner and its results put back in the caller's order.
//
// It routes; it does not translate. Each connection's services already speak
// the client's own index space (CreateRemappingClientDataServices with the
// shared table), so a NodeId reaches its connection unchanged.
//
// - A node in the shared OPC UA namespace, or in an index no connection owns,
//   goes to the primary connection, as it did when there was only one.
// - A node whose owner is known but not connected gets Bad_Disconnected.
// - Sessions and node management are the primary's: as_services() hands out
//   the primary's own SessionService and NodeManagementService.
//
// With only the primary connection every request is forwarded whole, so a
// single-server client behaves exactly as before.
class RoutingDataServices final : public scada::AttributeService,
                                  public scada::ViewService,
                                  public scada::MonitoredItemService,
                                  public scada::MethodService,
                                  public scada::HistoryService {
 public:
  RoutingDataServices(
      AnyExecutor executor,
      std::shared_ptr<const scada::ConnectionNamespaceTable> namespace_table);
  ~RoutingDataServices();

  RoutingDataServices(const RoutingDataServices&) = delete;
  RoutingDataServices& operator=(const RoutingDataServices&) = delete;

  // Registers `connection`'s services, replacing any it had. They must stay
  // valid until RemoveConnection or this object's destruction.
  void AddConnection(scada::ConnectionId connection, scada::services services);

  // Forgets `connection`; its nodes then get Bad_Disconnected. Monitored
  // items already created on it keep the items its adapter made.
  void RemoveConnection(scada::ConnectionId connection);

  // These services as a `scada::services`, with the primary's session and node
  // management services. Call after the primary is added.
  scada::services as_services();

  // scada::AttributeService
  scada::CoStatusOr<std::vector<scada::DataValue>> Read(
      scada::ServiceContext context,
      std::vector<scada::ReadValueId> inputs) override;
  scada::CoStatusOr<std::vector<scada::StatusCode>> Write(
      scada::ServiceContext context,
      std::vector<scada::WriteValue> inputs) override;

  // scada::ViewService
  scada::CoStatusOr<std::vector<scada::BrowseResult>> Browse(
      scada::ServiceContext context,
      std::vector<scada::BrowseDescription> inputs) override;
  scada::CoStatusOr<std::vector<scada::BrowsePathResult>> TranslateBrowsePaths(
      scada::ServiceContext context,
      std::vector<scada::BrowsePath> inputs) override;

  // scada::MonitoredItemService
  scada::StatusOr<std::unique_ptr<scada::MonitoredItemSubscription>>
  CreateSubscription(scada::ServiceContext context,
                     scada::MonitoredItemSubscriptionOptions options) override;

  // scada::MethodService
  scada::CoStatusOr<scada::CallResult> Call(
      scada::NodeId node_id,
      scada::NodeId method_id,
      std::vector<scada::Variant> arguments,
      scada::ServiceContext context) override;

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

 private:
  struct Connection {
    scada::services services;
    // Creates this connection's single monitored items for the subscriptions
    // this object hands out.
    std::unique_ptr<scada::LegacyMonitoredItemAdapter> items;
  };

  // The connection that owns `node_id`, or nullptr when that connection is not
  // registered (see the class comment for the shared and unowned cases).
  Connection* ConnectionFor(const scada::NodeId& node_id);

  // The connection id ConnectionFor would pick.
  scada::ConnectionId OwnerOf(const scada::NodeId& node_id) const;

  std::shared_ptr<scada::MonitoredItem> CreateItem(
      const scada::ReadValueId& value_id,
      const scada::MonitoringParameters& params);

  const AnyExecutor executor_;
  const std::shared_ptr<const scada::ConnectionNamespaceTable> namespace_table_;
  std::map<scada::ConnectionId, Connection> connections_;
};
