#include "common/routing_data_services.h"

#include "base/utf_convert.h"
#include "scada/co_result.h"
#include "scada/item_factory_subscription.h"
#include "scada/session_service.h"
#include "scada/standard_node_ids.h"

#include <charconv>
#include <functional>
#include <map>
#include <string>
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
    std::shared_ptr<scada::ConnectionNamespaceTable> namespace_table)
    : executor_{std::move(executor)},
      namespace_table_{std::move(namespace_table)},
      server_roots_namespace_{
          namespace_table_->GetOrAdd(kServerRootsOwner,
                                     kServerRootsNamespaceUri)} {}

RoutingDataServices::~RoutingDataServices() = default;

void RoutingDataServices::AddConnection(scada::ConnectionId connection,
                                        scada::services services,
                                        scada::LocalizedText display_name) {
  Connection& entry = connections_[connection];
  entry.services = services;
  entry.display_name = std::move(display_name);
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

scada::NodeId RoutingDataServices::ServerRootOf(
    scada::ConnectionId connection) const {
  return scada::NodeId{scada::String{std::to_string(connection)},
                       server_roots_namespace_};
}

std::optional<scada::ConnectionId> RoutingDataServices::ServerRootConnection(
    const scada::NodeId& node_id) const {
  if (node_id.namespace_index() != server_roots_namespace_ ||
      !node_id.is_string()) {
    return std::nullopt;
  }
  const std::string& text = node_id.string_id();
  scada::ConnectionId connection = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), connection);
  if (error != std::errc{} || end != text.data() + text.size() ||
      connection == scada::kPrimaryConnection) {
    return std::nullopt;
  }
  return connection;
}

scada::ConnectionId RoutingDataServices::OwnerOf(
    const scada::NodeId& node_id) const {
  return namespace_table_->OwnerOf(node_id.namespace_index())
      .value_or(scada::kPrimaryConnection);
}

bool RoutingDataServices::Reachable(scada::ConnectionId connection) const {
  const auto it = connections_.find(connection);
  if (it == connections_.end())
    return false;
  // The primary's own requests are held back by its consumers until it is
  // connected, as with one server. Another connection's session answers a
  // request sent before it signs in with whatever its stack says; the router
  // answers Bad_Disconnected for it, which a consumer can wait out
  // (NodeService::RetryDisconnectedFetches).
  if (connection == scada::kPrimaryConnection)
    return true;
  const scada::SessionService* session = it->second.services.session_service;
  return !session || session->IsConnected();
}

RoutingDataServices::Connection* RoutingDataServices::ConnectionFor(
    const scada::NodeId& node_id) {
  const scada::ConnectionId owner = OwnerOf(node_id);
  if (!Reachable(owner))
    return nullptr;
  return &connections_.find(owner)->second;
}

scada::CoStatusOr<std::vector<scada::DataValue>> RoutingDataServices::Read(
    scada::ServiceContext context,
    std::vector<scada::ReadValueId> inputs) {
  co_return co_await RouteBatch<scada::ReadValueId, scada::DataValue>(
      std::move(inputs),
      [this](const scada::ReadValueId& input) {
        return OwnerOf(input.node_id);
      },
      [this](scada::ConnectionId id) {
        return id == kServerRootsOwner || Reachable(id);
      },
      [this, context](scada::ConnectionId id,
                      std::vector<scada::ReadValueId> part) {
        if (id == kServerRootsOwner)
          return ReadServerRoots(context, std::move(part));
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
      [this](scada::ConnectionId id) { return Reachable(id); },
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
  const std::vector<scada::BrowseDescription> requested = inputs;
  scada::StatusOr<std::vector<scada::BrowseResult>> results =
      co_await RouteBatch<scada::BrowseDescription, scada::BrowseResult>(
          std::move(inputs),
          [this](const scada::BrowseDescription& input) {
            return OwnerOf(input.node_id);
          },
          [this](scada::ConnectionId id) {
            return id == kServerRootsOwner || Reachable(id);
          },
          [this, context](scada::ConnectionId id,
                          std::vector<scada::BrowseDescription> part) {
            if (id == kServerRootsOwner)
              return BrowseServerRoots(context, std::move(part));
            return connections_.at(id).services.view_service->Browse(
                context, std::move(part));
          },
          [](scada::StatusCode code) {
            return scada::BrowseResult{.status_code = code};
          });
  if (results.ok() && results->size() == requested.size())
    AddServerRoots(requested, *results);
  co_return results;
}

scada::CoStatusOr<std::vector<scada::DataValue>>
RoutingDataServices::ReadServerRoots(scada::ServiceContext context,
                                     std::vector<scada::ReadValueId> inputs) {
  std::vector<scada::DataValue> results;
  results.reserve(inputs.size());
  for (const scada::ReadValueId& input : inputs) {
    const std::optional<scada::ConnectionId> id =
        ServerRootConnection(input.node_id);
    const auto connection = id ? connections_.find(*id) : connections_.end();
    if (connection == connections_.end()) {
      results.push_back(
          scada::DataValue{id ? scada::StatusCode::Bad_Disconnected
                              : scada::StatusCode::Bad_WrongNodeId,
                           scada::Now()});
      continue;
    }
    const scada::LocalizedText& name = connection->second.display_name;
    switch (input.attribute_id) {
      case scada::AttributeId::NodeId:
        results.push_back(scada::MakeReadResult(input.node_id));
        break;
      case scada::AttributeId::NodeClass:
        results.push_back(scada::MakeReadResult(scada::NodeClass::Object));
        break;
      case scada::AttributeId::BrowseName:
        results.push_back(scada::MakeReadResult(scada::QualifiedName{
            UtfConvert<char>(ToString16(name)), server_roots_namespace_}));
        break;
      case scada::AttributeId::DisplayName:
        results.push_back(scada::MakeReadResult(name));
        break;
      default: {
        // Everything else is the server's ObjectsFolder's.
        scada::StatusOr<std::vector<scada::DataValue>> forwarded =
            co_await connection->second.services.attribute_service->Read(
                context, {{.node_id = scada::NodeId{scada::id::ObjectsFolder},
                           .attribute_id = input.attribute_id}});
        if (forwarded.ok() && forwarded->size() == 1) {
          results.push_back(std::move(forwarded->front()));
        } else {
          results.push_back(
              scada::DataValue{forwarded.ok() ? scada::StatusCode::Bad
                                              : FailureOf(forwarded.status()),
                               scada::Now()});
        }
        break;
      }
    }
  }
  co_return results;
}

scada::CoStatusOr<std::vector<scada::BrowseResult>>
RoutingDataServices::BrowseServerRoots(
    scada::ServiceContext context,
    std::vector<scada::BrowseDescription> inputs) {
  std::vector<scada::BrowseResult> results;
  results.reserve(inputs.size());
  for (scada::BrowseDescription& input : inputs) {
    const std::optional<scada::ConnectionId> id =
        ServerRootConnection(input.node_id);
    const auto connection = id ? connections_.find(*id) : connections_.end();
    if (connection == connections_.end()) {
      results.push_back(scada::BrowseResult{
          .status_code = id ? scada::StatusCode::Bad_Disconnected
                            : scada::StatusCode::Bad_WrongNodeId});
      continue;
    }
    input.node_id = scada::NodeId{scada::id::ObjectsFolder};
    scada::StatusOr<std::vector<scada::BrowseResult>> browsed =
        co_await connection->second.services.view_service->Browse(
            context, {std::move(input)});
    if (!browsed.ok() || browsed->size() != 1) {
      results.push_back(scada::BrowseResult{
          .status_code = browsed.ok() ? scada::StatusCode::Bad
                                      : FailureOf(browsed.status())});
      continue;
    }
    scada::BrowseResult result = std::move(browsed->front());
    // A namespace-0 target is one of this server's standard instances, whose
    // NodeId would reach the primary; its types are the same everywhere.
    const scada::NodeId has_type_definition{scada::id::HasTypeDefinition};
    std::erase_if(result.references,
                  [&](const scada::ReferenceDescription& reference) {
                    return reference.node_id.namespace_index() == 0 &&
                           reference.reference_type_id != has_type_definition;
                  });
    results.push_back(std::move(result));
  }
  co_return results;
}

void RoutingDataServices::AddServerRoots(
    const std::vector<scada::BrowseDescription>& inputs,
    std::vector<scada::BrowseResult>& results) const {
  const scada::NodeId root_folder{scada::id::RootFolder};
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    const scada::BrowseDescription& input = inputs[i];
    if (input.node_id != root_folder ||
        input.direction == scada::BrowseDirection::Inverse ||
        scada::IsBad(results[i].status_code)) {
      continue;
    }
    // The roots are Organizes references: asked for by no type, by
    // References, HierarchicalReferences or Organizes itself.
    const scada::NodeId& type = input.reference_type_id;
    if (!type.is_null() && type != scada::NodeId{scada::id::Organizes} &&
        !(input.include_subtypes &&
          (type == scada::NodeId{scada::id::References} ||
           type == scada::NodeId{scada::id::HierarchicalReferences}))) {
      continue;
    }
    for (const auto& [id, connection] : connections_) {
      if (id == scada::kPrimaryConnection)
        continue;
      results[i].references.push_back(scada::ReferenceDescription{
          .reference_type_id = scada::NodeId{scada::id::Organizes},
          .forward = true,
          .node_id = ServerRootOf(id),
          .node_class = scada::NodeClass::Object,
          .browse_name = scada::QualifiedName{UtfConvert<char>(ToString16(
                                                  connection.display_name)),
                                              server_roots_namespace_},
          .display_name = connection.display_name,
          .type_definition = scada::NodeId{scada::id::FolderType}});
    }
  }
}

scada::CoStatusOr<std::vector<scada::BrowsePathResult>>
RoutingDataServices::TranslateBrowsePaths(
    scada::ServiceContext context,
    std::vector<scada::BrowsePath> inputs) {
  co_return co_await RouteBatch<scada::BrowsePath, scada::BrowsePathResult>(
      std::move(inputs),
      [this](const scada::BrowsePath& input) { return OwnerOf(input.node_id); },
      [this](scada::ConnectionId id) { return Reachable(id); },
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
  // Registered is enough: a connection's MasterDataServices keeps an item made
  // while it is down and subscribes it when it connects.
  const auto it = connections_.find(OwnerOf(value_id.node_id));
  if (it == connections_.end() || !it->second.items)
    return nullptr;
  return it->second.items->CreateMonitoredItem(value_id, params);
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
