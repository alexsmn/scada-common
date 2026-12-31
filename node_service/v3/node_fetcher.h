#pragma once

#include "base/awaitable.h"
#include "common/node_state.h"
#include "scada/co_result.h"
#include "scada/status_or.h"

#include <optional>
#include <vector>

namespace v3 {

struct NodeFetcherContext {};

// Coroutine fetch facade used by v3::NodeServiceImpl.
//
// v3 depends on this small abstraction rather than on a concrete fetcher,
// keeping remote loading policy outside the service. ServiceNodeFetcher is the
// production implementation.
class NodeFetcher : private NodeFetcherContext {
 public:
  virtual ~NodeFetcher() = default;

  virtual scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id);

  virtual scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id);

  // Read a node, or its children, again. |previous| is the node as last read;
  // what cannot be read now stays as it is there, and children that cannot be
  // read are an error, so that a passing failure does not replace good data
  // with nothing. These defaults fetch as for the first time.
  virtual scada::CoStatusOr<scada::NodeState> RefetchNode(
      scada::NodeState previous);
  virtual scada::CoStatusOr<scada::ReferenceDescriptions> RefetchChildren(
      scada::NodeId node_id);

  // Reads only the Value of each node: one result per input, empty where the
  // value could not be read. The service reads the properties of a changed node
  // again by it. This default reads each node whole.
  virtual scada::CoStatusOr<std::vector<std::optional<scada::Variant>>>
  FetchValues(std::vector<scada::NodeId> node_ids);
};

}  // namespace v3
