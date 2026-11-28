#include "common/routing_data_services.h"

#include "scada/co_result.h"
#include "scada/item_factory_subscription.h"

#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace {

// The status a part of a batch gets when its connection's call failed as a
// whole: that call's status when it is bad, otherwise plain Bad (a result of
// the wrong length).
scada::StatusCode FailureOf(const scada::Status& status) {
  return status.bad() ? status.code() : scada::StatusCode::Bad;
}

// Splits `inputs` by the connection `owner_of` gives each, sends each part
// with `send`, and puts the results back in the order of `inputs`. One owner,
// or none (an empty batch, which goes to the primary), is sent whole and its
// result returned as it is, failure included. With several, a part whose
// connection is not registered, or whose call failed, gets `failed(status)`
// for each of its items, and the others are unaffected.
template <class Input, class Result>
scada::CoStatusOr<std::vector<Result>> RouteBatch(
    std::vector<Input> inputs,
    std::function<scada::ConnectionId(const Input&)> owner_of,
    std::function<bool(scada::ConnectionId)> registered,
    std::function<scada::CoStatusOr<std::vector<Result>>(scada::ConnectionId,
                                                         std::vector<Input>)>
        send,
    std::function<Result(scada::StatusCode)> failed) {
  std::map<scada::ConnectionId, std::vector<std::size_t>> parts;
  for (std::size_t i = 0; i < inputs.size(); ++i)
    parts[owner_of(inputs[i])].push_back(i);

  if (parts.size() <= 1) {
    const scada::ConnectionId owner =
        parts.empty() ? scada::kPrimaryConnection : parts.begin()->first;
    if (!registered(owner))
      co_return scada::Status{scada::StatusCode::Bad_Disconnected};
    co_return co_await send(owner, std::move(inputs));
  }

  std::vector<Result> results(inputs.size());
  for (auto& [owner, indexes] : parts) {
    if (!registered(owner)) {
      for (const std::size_t i : indexes)
        results[i] = failed(scada::StatusCode::Bad_Disconnected);
      continue;
    }
    std::vector<Input> part;
    part.reserve(indexes.size());
    for (const std::size_t i : indexes)
      part.push_back(std::move(inputs[i]));
    scada::StatusOr<std::vector<Result>> part_results =
        co_await send(owner, std::move(part));
    if (!part_results.ok() || part_results->size() != indexes.size()) {
      const scada::StatusCode code = part_results.ok()
                                         ? scada::StatusCode::Bad
                                         : FailureOf(part_results.status());
      for (const std::size_t i : indexes)
        results[i] = failed(code);
      continue;
    }
    for (std::size_t k = 0; k < indexes.size(); ++k)
      results[indexes[k]] = std::move((*part_results)[k]);
  }
  co_return results;
}

}  // namespace

RoutingDataServices::RoutingDataServices(
    AnyExecutor executor,
    std::shared_ptr<const scada::ConnectionNamespaceTable> namespace_table)
    : executor_{std::move(executor)},
      namespace_table_{std::move(namespace_table)} {}

RoutingDataServices::~RoutingDataServices() = default;

void RoutingDataServices::AddConnection(scada::ConnectionId connection,
                                        scada::services services) {
  Connection& entry = connections_[connection];
  entry.services = services;
  entry.items.reset();
  if (services.monitored_item_service) {
    entry.items = std::make_unique<scada::LegacyMonitoredItemAdapter>(
        executor_, *services.monitored_item_service);
  }
}

void RoutingDataServices::RemoveConnection(scada::ConnectionId connection) {
  connections_.erase(connection);
}

scada::services RoutingDataServices::as_services() {
  scada::services services;
  services.attribute_service = this;
  services.view_service = this;
  services.monitored_item_service = this;
  services.method_service = this;
  services.history_service = this;
  services.monitored_item_executor = executor_;
  if (const auto primary = connections_.find(scada::kPrimaryConnection);
      primary != connections_.end()) {
    services.session_service = primary->second.services.session_service;
    services.node_management_service =
        primary->second.services.node_management_service;
  }
  return services;
}

scada::ConnectionId RoutingDataServices::OwnerOf(
    const scada::NodeId& node_id) const {
  return namespace_table_->OwnerOf(node_id.namespace_index())
      .value_or(scada::kPrimaryConnection);
}

RoutingDataServices::Connection* RoutingDataServices::ConnectionFor(
    const scada::NodeId& node_id) {
  const auto it = connections_.find(OwnerOf(node_id));
  return it == connections_.end() ? nullptr : &it->second;
}

scada::CoStatusOr<std::vector<scada::DataValue>> RoutingDataServices::Read(
    scada::ServiceContext context,
    std::vector<scada::ReadValueId> inputs) {
  co_return co_await RouteBatch<scada::ReadValueId, scada::DataValue>(
      std::move(inputs),
      [this](const scada::ReadValueId& input) {
        return OwnerOf(input.node_id);
      },
      [this](scada::ConnectionId id) { return connections_.contains(id); },
      [this, context](scada::ConnectionId id,
                      std::vector<scada::ReadValueId> part) {
        return connections_.at(id).services.attribute_service->Read(
            context, std::move(part));
      },
      [](scada::StatusCode code) {
        return scada::DataValue{code, scada::Now()};
      });
}

scada::CoStatusOr<std::vector<scada::StatusCode>> RoutingDataServices::Write(
    scada::ServiceContext context,
    std::vector<scada::WriteValue> inputs) {
  co_return co_await RouteBatch<scada::WriteValue, scada::StatusCode>(
      std::move(inputs),
      [this](const scada::WriteValue& input) { return OwnerOf(input.node_id); },
      [this](scada::ConnectionId id) { return connections_.contains(id); },
      [this, context](scada::ConnectionId id,
                      std::vector<scada::WriteValue> part) {
        return connections_.at(id).services.attribute_service->Write(
            context, std::move(part));
      },
      [](scada::StatusCode code) { return code; });
}

scada::CoStatusOr<std::vector<scada::BrowseResult>> RoutingDataServices::Browse(
    scada::ServiceContext context,
    std::vector<scada::BrowseDescription> inputs) {
  co_return co_await RouteBatch<scada::BrowseDescription, scada::BrowseResult>(
      std::move(inputs),
      [this](const scada::BrowseDescription& input) {
        return OwnerOf(input.node_id);
      },
      [this](scada::ConnectionId id) { return connections_.contains(id); },
      [this, context](scada::ConnectionId id,
                      std::vector<scada::BrowseDescription> part) {
        return connections_.at(id).services.view_service->Browse(
            context, std::move(part));
      },
      [](scada::StatusCode code) {
        return scada::BrowseResult{.status_code = code};
      });
}

scada::CoStatusOr<std::vector<scada::BrowsePathResult>>
RoutingDataServices::TranslateBrowsePaths(
    scada::ServiceContext context,
    std::vector<scada::BrowsePath> inputs) {
  co_return co_await RouteBatch<scada::BrowsePath, scada::BrowsePathResult>(
      std::move(inputs),
      [this](const scada::BrowsePath& input) { return OwnerOf(input.node_id); },
      [this](scada::ConnectionId id) { return connections_.contains(id); },
      [this, context](scada::ConnectionId id,
                      std::vector<scada::BrowsePath> part) {
        return connections_.at(id).services.view_service->TranslateBrowsePaths(
            context, std::move(part));
      },
      [](scada::StatusCode code) {
        return scada::BrowsePathResult{.status_code = code};
      });
}

scada::StatusOr<std::unique_ptr<scada::MonitoredItemSubscription>>
RoutingDataServices::CreateSubscription(
    scada::ServiceContext /*context*/,
    scada::MonitoredItemSubscriptionOptions options) {
  return scada::MakeItemFactorySubscription(
      [this](const scada::ReadValueId& value_id,
             const scada::MonitoringParameters& params) {
        return CreateItem(value_id, params);
      },
      options);
}

std::shared_ptr<scada::MonitoredItem> RoutingDataServices::CreateItem(
    const scada::ReadValueId& value_id,
    const scada::MonitoringParameters& params) {
  Connection* connection = ConnectionFor(value_id.node_id);
  if (!connection || !connection->items)
    return nullptr;
  return connection->items->CreateMonitoredItem(value_id, params);
}

scada::CoStatusOr<scada::CallResult> RoutingDataServices::Call(
    scada::NodeId node_id,
    scada::NodeId method_id,
    std::vector<scada::Variant> arguments,
    scada::ServiceContext context) {
  Connection* connection = ConnectionFor(node_id);
  if (!connection || !connection->services.method_service)
    co_return scada::Status{scada::StatusCode::Bad_Disconnected};
  co_return co_await connection->services.method_service->Call(
      std::move(node_id), std::move(method_id), std::move(arguments),
      std::move(context));
}

scada::CoStatusOr<scada::HistoryReadRawResult>
RoutingDataServices::HistoryReadRaw(scada::ServiceContext context,
                                    scada::HistoryReadRawDetails details) {
  Connection* connection = ConnectionFor(details.node_id);
  if (!connection || !connection->services.history_service)
    co_return scada::Status{scada::StatusCode::Bad_Disconnected};
  co_return co_await connection->services.history_service->HistoryReadRaw(
      std::move(context), std::move(details));
}

scada::CoStatusOr<scada::HistoryReadEventsResult>
RoutingDataServices::HistoryReadEvents(scada::ServiceContext context,
                                       scada::NodeId node_id,
                                       scada::Time from,
                                       scada::Time to,
                                       scada::EventFilter filter) {
  Connection* connection = ConnectionFor(node_id);
  if (!connection || !connection->services.history_service)
    co_return scada::Status{scada::StatusCode::Bad_Disconnected};
  co_return co_await connection->services.history_service->HistoryReadEvents(
      std::move(context), std::move(node_id), from, to, std::move(filter));
}
