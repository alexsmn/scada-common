#pragma once

#include "base/awaitable.h"
#include "scada/co_result.h"
#include "scada/status.h"

#include <chrono>

namespace scada {
class NodeId;
}

class NodeRef;
class NodeService;

// How long a node whose read failed is left alone before it is read again.
inline constexpr std::chrono::milliseconds kNodeRereadPause =
    std::chrono::seconds{5};

// Whether a read that ended in the bad `status` may do better later. A
// refusal, a missing node and data that makes no sense are answers.
bool MayReadLater(const scada::Status& status);

// For a view that asks for a failed node again by itself: nobody tells it that
// the node may be read now.
Awaitable<void> WaitToReread(AnyExecutor executor,
                             std::chrono::milliseconds pause);

Awaitable<void> FetchNode(const NodeRef& node);
Awaitable<void> FetchChildren(const NodeRef& node);
Awaitable<void> WaitForPendingNodes(NodeService& node_service);
scada::CoStatus FetchNodeStatus(const NodeRef& node);
scada::CoStatus FetchChildrenStatus(const NodeRef& node);

// Fetches a type definition and its whole supertype chain, children included.
// Node fetches are per node: a fetched instance only records its
// type-definition and supertype ids, and a type's HasProperty / HasSubtype
// targets only become visible once that type's children are fetched — so any
// synchronous walk over a type hierarchy (property declarations, subtype
// checks, aggregate lookups) must be preceded by this fetch.
scada::CoStatus FetchTypeChainStatus(NodeRef type_definition);

// TODO: Combine with `FetchTree`.
Awaitable<void> FetchRecursive(const NodeRef& node,
                               const scada::NodeId& ref_type_id);
scada::CoStatus FetchRecursiveStatus(const NodeRef& node,
                                     const scada::NodeId& ref_type_id);

Awaitable<void> FetchTypeSystem(NodeService& node_service);
scada::CoStatus FetchTypeSystemStatus(NodeService& node_service);
