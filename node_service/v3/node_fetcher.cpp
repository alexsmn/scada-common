#include "node_service/v3/node_fetcher.h"
#include "scada/co_result.h"

namespace v3 {

scada::CoStatusOr<scada::NodeState> NodeFetcher::FetchNode(
    const scada::NodeId& node_id) {
  co_return scada::NodeState{};
}

scada::CoStatusOr<scada::ReferenceDescriptions> NodeFetcher::FetchChildren(
    const scada::NodeId& node_id) {
  co_return scada::ReferenceDescriptions{};
}

scada::CoStatusOr<scada::NodeState> NodeFetcher::RefetchNode(
    scada::NodeState previous) {
  co_return co_await FetchNode(previous.node_id);
}

scada::CoStatusOr<scada::ReferenceDescriptions> NodeFetcher::RefetchChildren(
    scada::NodeId node_id) {
  co_return co_await FetchChildren(node_id);
}

scada::CoStatusOr<std::vector<std::optional<scada::Variant>>>
NodeFetcher::FetchValues(std::vector<scada::NodeId> node_ids) {
  std::vector<std::optional<scada::Variant>> values;
  values.reserve(node_ids.size());
  for (const scada::NodeId& node_id : node_ids) {
    auto node_state = co_await FetchNode(node_id);
    values.push_back(node_state.ok() ? std::move(node_state->attributes.value)
                                     : std::nullopt);
  }
  co_return values;
}

}  // namespace v3
