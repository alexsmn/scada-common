#pragma once

#include "common/node_state.h"
#include "node_service/v3/node_fetcher.h"
#include "scada/co_result.h"
#include "scada/service_context.h"

namespace scada {
class AttributeService;
class ViewService;
}  // namespace scada

namespace v3 {

// Services a ServiceNodeFetcher fetches from.
struct ServiceNodeFetcherContext {
  scada::ViewService& view_service_;
  scada::AttributeService& attribute_service_;
  scada::ServiceContext service_context_;
};

// Production v3::NodeFetcher: loads node data straight from the OPC UA
// attribute and view services.
//
// It answers one node or one node's children per call as a straight-line
// coroutine and returns the assembled NodeState / ReferenceDescriptions to the
// service, which owns residency and schedules follow-up fetches. There is no
// batching, queueing or dependency tracking here; this is the only production
// fetcher.
class ServiceNodeFetcher : private ServiceNodeFetcherContext,
                           public NodeFetcher {
 public:
  explicit ServiceNodeFetcher(ServiceNodeFetcherContext&& context);

  // NodeFetcher
  scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id) override;
  scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id) override;
  scada::CoStatusOr<scada::NodeState> RefetchNode(
      scada::NodeState previous) override;
  scada::CoStatusOr<scada::ReferenceDescriptions> RefetchChildren(
      scada::NodeId node_id) override;
  scada::CoStatusOr<std::vector<std::optional<scada::Variant>>> FetchValues(
      std::vector<scada::NodeId> node_ids) override;

 private:
  // Reads over |node_state|, which keeps what could not be read.
  scada::CoStatusOr<scada::NodeState> ReadNode(scada::NodeState node_state);

  // The children, and the status of the browse of this one node.
  struct Children {
    scada::ReferenceDescriptions references;
    scada::StatusCode status_code = scada::StatusCode::Good;
  };
  scada::CoStatusOr<Children> BrowseChildren(scada::NodeId node_id);
};

}  // namespace v3
