#include "base/async_completion.h"
#include "base/check.h"
#include "node_service/static/static_node_service.h"
#include "node_service/v3/node_service_impl.h"

#include "address_space/node_utils.h"
#include "address_space/test/test_address_space.h"
#include "address_space/test/test_matchers.h"
#include "base/test/awaitable_test.h"
#include "base/test/test_executor.h"
#include "node_service/node_awaitable.h"
#include "node_service/test/recording_node_observer.h"
#include "node_service/v3/node_fetcher.h"
#include "scada/attribute_service.h"
#include "scada/attribute_service_mock.h"
#include "scada/monitored_item_service_mock.h"
#include "scada/view_service.h"

#include <gmock/gmock.h>

#include <chrono>
#include <cstring>
#include <optional>
#include <unordered_map>

#include "base/debug_util.h"
#include "scada/co_result.h"

using namespace testing;

struct BaseNodeServiceTestEnvironment {
  TestExecutor executor;
  const std::shared_ptr<TestAddressSpace> server_address_space;
  const ViewEventsProvider view_events_provider;
};

namespace v3 {

class TestNodeFetcher final : public NodeFetcher {
 public:
  explicit TestNodeFetcher(TestAddressSpace& address_space)
      : address_space_{address_space} {}

  scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id) override {
    const auto* node = address_space_.GetNode(node_id);
    if (!node) {
      co_return scada::StatusCode::Bad_WrongNodeId;
    }
    co_return scada::MakeNodeState(*node);
  }

  scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id) override {
    const auto* node = address_space_.GetNode(node_id);
    if (!node) {
      co_return scada::StatusCode::Bad_WrongNodeId;
    }

    scada::ReferenceDescriptions references;
    for (const auto& reference : node->forward_references()) {
      if (scada::IsSubtypeOf(*reference.type,
                             scada::id::HierarchicalReferences)) {
        // Fill the browse-result fields like the production fetcher's Browse
        // does: children dedup must work against full descriptions, not just
        // the identity triple.
        references.push_back(
            {.reference_type_id = reference.type->id(),
             .forward = true,
             .node_id = reference.node->id(),
             .node_class = reference.node->GetNodeClass(),
             .browse_name = reference.node->GetBrowseName(),
             .display_name = reference.node->GetDisplayName()});
      }
    }
    co_return references;
  }

 private:
  TestAddressSpace& address_space_;
};

struct NodeServiceTestContext {
  BaseNodeServiceTestEnvironment& base_env;

  // Large by default so ordinary read-after-fetch tests keep the fetched
  // entry resident (NodeRefs no longer pin under the cursor model). Residency
  // and eviction tests build their own context with a small/zero capacity and
  // pin the node under test with a subscription.
  size_t keep_alive_capacity = 1024;

  NiceMock<scada::MockMonitoredItemService> monitored_item_service;
  std::shared_ptr<TestNodeFetcher> node_fetcher{
      std::make_shared<TestNodeFetcher>(*base_env.server_address_space)};

  NodeServiceImpl node_service{NodeServiceImplContext{
      .executor_ = base_env.executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = node_fetcher,
      .view_events_provider_ = base_env.view_events_provider,
      .keep_alive_capacity_ = keep_alive_capacity}};
};

}  // namespace v3

struct StaticNodeServiceTestContext {
  BaseNodeServiceTestEnvironment& base_env;

  StaticNodeService node_service{};
};

TEST(StaticNodeServiceTest, ScadaNodeUsesDataServicesAttributeService) {
  TestExecutor executor;
  StrictMock<scada::MockAttributeService> attribute_service;
  DataServices data_services;
  data_services.attribute_service_ = std::shared_ptr<scada::AttributeService>{
      std::shared_ptr<void>{}, &attribute_service};
  StaticNodeService node_service{std::move(data_services)};
  const scada::NodeId node_id{1, 2};
  const scada::Variant expected_value{scada::Int32{42}};

  node_service.Add({.node_id = node_id,
                    .node_class = scada::NodeClass::Variable,
                    .type_definition_id = scada::id::BaseVariableType});

  EXPECT_CALL(attribute_service, Read(_, _))
      .WillOnce(
          [&](scada::ServiceContext, std::vector<scada::ReadValueId> inputs)
              -> scada::CoStatusOr<std::vector<scada::DataValue>> {
            EXPECT_EQ(inputs.size(), 1u);
            if (inputs.empty()) {
              co_return scada::StatusCode::Bad;
            }
            EXPECT_EQ(inputs[0].node_id, node_id);
            EXPECT_EQ(inputs[0].attribute_id, scada::AttributeId::Value);
            co_return std::vector{scada::DataValue{expected_value, {}, {}, {}}};
          });

  auto result = WaitAwaitable(
      executor, node_service.GetNode(node_id).scada_node().read_value());

  EXPECT_EQ(result.value().value, expected_value);
}

// Regression: GetReference passed a predicate-shaped projection to
// std::ranges::find, so the "find the edge to this target" lookup compared a
// bool against the node id. It compiled only because NodeId's numeric ctor is
// non-explicit, and never matched a real target — every targeted reference
// lookup came back empty.
TEST(StaticNodeServiceTest, GetReferenceFindsTheEdgeToTheRequestedTarget) {
  StaticNodeService node_service;
  const scada::NodeId parent_id{1, 2};
  const scada::NodeId first_id{2, 2};
  const scada::NodeId second_id{3, 2};

  node_service.Add({.node_id = parent_id,
                    .node_class = scada::NodeClass::Object,
                    .type_definition_id = scada::id::BaseObjectType});
  for (const scada::NodeId& child_id : {first_id, second_id}) {
    node_service.Add({.node_id = child_id,
                      .node_class = scada::NodeClass::Variable,
                      .type_definition_id = scada::id::BaseVariableType,
                      .parent_id = parent_id,
                      .reference_type_id = scada::id::Organizes});
  }

  // Both children are reachable, and asking for one picks that one.
  EXPECT_EQ(
      node_service.GetTargets(parent_id, scada::id::Organizes, true).size(),
      2u);

  const NodeRef::Reference second = node_service.GetReference(
      parent_id, scada::id::Organizes, /*forward=*/true, second_id);
  ASSERT_TRUE(second.target);
  EXPECT_EQ(second.target.node_id(), second_id);

  // A target that is not on the other end of such an edge finds nothing.
  EXPECT_FALSE(node_service
                   .GetReference(parent_id, scada::id::Organizes,
                                 /*forward=*/true, scada::NodeId{99, 2})
                   .target);
}

// Backlog 335: a server's own reference type was matched by its exact id only,
// so asking for its supertype silently found nothing.
TEST(StaticNodeServiceTest, FindsReferencesOfACustomSubtype) {
  StaticNodeService node_service;
  const scada::NodeId base_type_id{10, 2};
  const scada::NodeId type_id{11, 2};
  const scada::NodeId source_id{1, 2};
  const scada::NodeId target_id{2, 2};

  node_service.Add({.node_id = base_type_id,
                    .node_class = scada::NodeClass::ReferenceType,
                    .supertype_id = scada::id::NonHierarchicalReferences});
  node_service.Add({.node_id = type_id,
                    .node_class = scada::NodeClass::ReferenceType,
                    .supertype_id = base_type_id});
  node_service.Add({.node_id = target_id,
                    .node_class = scada::NodeClass::Object,
                    .type_definition_id = scada::id::BaseObjectType});
  node_service.Add({.node_id = source_id,
                    .node_class = scada::NodeClass::Object,
                    .type_definition_id = scada::id::BaseObjectType,
                    .references = {{.reference_type_id = type_id,
                                    .forward = true,
                                    .node_id = target_id}}});

  const NodeRef source = node_service.GetNode(source_id);
  EXPECT_EQ(source.target(type_id).node_id(), target_id);
  EXPECT_EQ(source.target(base_type_id).node_id(), target_id);
  EXPECT_THAT(source.targets(scada::id::NonHierarchicalReferences),
              Contains(Property(&NodeRef::node_id, target_id)));
  EXPECT_THAT(source.targets(scada::id::HierarchicalReferences), IsEmpty());
}

// Regression: v3 used to answer GetScadaNode from the node model, which
// returned an empty (service-less) scada::node — every read/subscribe through
// NodeRef::scada_node() completed with Bad_Disconnected. The service must
// build the node from the context's scada::client instead, independent of
// model residency.
TEST(V3NodeServiceScadaNodeTest, UsesContextClientServices) {
  TestExecutor executor;
  auto address_space = std::make_shared<TestAddressSpace>();
  NiceMock<scada::MockMonitoredItemService> monitored_item_service;
  StrictMock<scada::MockAttributeService> attribute_service;
  scada::services client_services;
  client_services.attribute_service = &attribute_service;

  v3::NodeServiceImpl node_service{v3::NodeServiceImplContext{
      .executor_ = executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = std::make_shared<v3::TestNodeFetcher>(*address_space),
      .view_events_provider_ =
          [](scada::ViewEvents&) {
            return std::make_unique<IViewEventsSubscription>();
          },
      .scada_client_ = scada::client{client_services}}};

  const scada::NodeId node_id = address_space->kTestNode1Id;
  const scada::Variant expected_value{scada::Int32{42}};

  EXPECT_CALL(attribute_service, Read(_, _))
      .WillOnce(
          [&](scada::ServiceContext, std::vector<scada::ReadValueId> inputs)
              -> scada::CoStatusOr<std::vector<scada::DataValue>> {
            EXPECT_EQ(inputs.size(), 1u);
            if (inputs.empty()) {
              co_return scada::StatusCode::Bad;
            }
            EXPECT_EQ(inputs[0].node_id, node_id);
            EXPECT_EQ(inputs[0].attribute_id, scada::AttributeId::Value);
            co_return std::vector{scada::DataValue{expected_value, {}, {}, {}}};
          });

  auto result = WaitAwaitable(
      executor, node_service.GetNode(node_id).scada_node().read_value());

  EXPECT_EQ(result.value().value, expected_value);
}

// A fetch completes on the executor after its request returns, which can be
// after the owner dropped the service: ClientApplication resets its node
// service on sign-out while views may still have fetches in flight. The
// coroutine must then touch nothing of the service. The storage is scribbled
// over after destruction so that touching it fails here rather than by luck;
// the client's foreign display E2E crashed exactly so in
// NodeServiceImpl::ProcessFetchError before the fix.
namespace v3 {

// A server that is down until told otherwise: every fetch answers
// Bad_Disconnected, as the client's router does for a connection not up yet.
class SwitchableNodeFetcher final : public NodeFetcher {
 public:
  explicit SwitchableNodeFetcher(TestAddressSpace& address_space)
      : up_{address_space} {}

  void SetUp(bool up) { is_up_ = up; }

  scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id) override {
    if (!is_up_)
      co_return scada::StatusCode::Bad_Disconnected;
    co_return co_await up_.FetchNode(node_id);
  }

  scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id) override {
    if (!is_up_)
      co_return scada::StatusCode::Bad_Disconnected;
    co_return co_await up_.FetchChildren(node_id);
  }

 private:
  TestNodeFetcher up_;
  bool is_up_ = false;
};

}  // namespace v3

// A node of a server that was down when it was first asked for is not failed:
// it loads once the server is up and RetryDisconnectedFetches runs
// (docs/product/qt-client-multi-server.md, phase 3).
TEST(V3NodeServiceRetryTest, ADisconnectedFetchLoadsOnRetry) {
  TestExecutor executor;
  auto address_space = std::make_shared<TestAddressSpace>();
  NiceMock<scada::MockMonitoredItemService> monitored_item_service;
  auto fetcher = std::make_shared<v3::SwitchableNodeFetcher>(*address_space);
  v3::NodeServiceImpl node_service{v3::NodeServiceImplContext{
      .executor_ = executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = fetcher,
      .view_events_provider_ = [](scada::ViewEvents&) {
        return std::make_unique<IViewEventsSubscription>();
      }}};
  node_service.OnChannelOpened();
  const auto drain = [&] {
    for (size_t i = 0; i < 100 && executor.GetTaskCount() != 0; ++i)
      executor.Poll();
  };
  drain();

  NodeRef node = node_service.GetNode(address_space->kTestNode1Id);
  node.StartFetch(NodeFetchStatus::NodeOnly);
  drain();
  // Not failed: still waiting.
  EXPECT_FALSE(node.fetched());

  node_service.RetryDisconnectedFetches();  // still down: parked again
  drain();
  EXPECT_FALSE(node.fetched());

  fetcher->SetUp(true);
  node_service.RetryDisconnectedFetches();
  drain();
  EXPECT_TRUE(node.fetched());
  EXPECT_TRUE(node.status());
}

// A node the server does not have still fails at once.
TEST(V3NodeServiceRetryTest, AMissingNodeStillFails) {
  TestExecutor executor;
  auto address_space = std::make_shared<TestAddressSpace>();
  NiceMock<scada::MockMonitoredItemService> monitored_item_service;
  auto fetcher = std::make_shared<v3::SwitchableNodeFetcher>(*address_space);
  fetcher->SetUp(true);
  v3::NodeServiceImpl node_service{v3::NodeServiceImplContext{
      .executor_ = executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = fetcher,
      .view_events_provider_ = [](scada::ViewEvents&) {
        return std::make_unique<IViewEventsSubscription>();
      }}};
  node_service.OnChannelOpened();
  NodeRef node = node_service.GetNode(scada::NodeId{987654, 1});
  node.StartFetch(NodeFetchStatus::NodeOnly);
  for (size_t i = 0; i < 100 && executor.GetTaskCount() != 0; ++i)
    executor.Poll();
  EXPECT_TRUE(node.fetched());
  EXPECT_FALSE(node.status());
}

namespace v3 {

// Answers `node_status` and `children_status` while they are bad, and counts
// what it is asked for.
class FailingNodeFetcher final : public NodeFetcher {
 public:
  explicit FailingNodeFetcher(TestAddressSpace& address_space)
      : up_{address_space} {}

  scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id) override {
    if (node_id == failing_id)
      ++node_reads;
    if (node_id == disconnected_id)
      co_return scada::StatusCode::Bad_Disconnected;
    if (node_id == failing_id && node_status.bad())
      co_return node_status;
    scada::StatusOr<scada::NodeState> state = co_await up_.FetchNode(node_id);
    if (node_id == failing_id && state.ok() && !display_name.empty())
      state->attributes.display_name = display_name;
    if (node_id == failing_id && held_read) {
      const std::shared_ptr<scada::base::AsyncCompletion> held =
          std::exchange(held_read, nullptr);
      co_await held->Wait();
    }
    co_return state;
  }

  scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id) override {
    if (node_id == failing_id)
      ++children_reads;
    if (node_id == failing_id && children_status.bad())
      co_return children_status;
    co_return co_await up_.FetchChildren(node_id);
  }

  scada::NodeId failing_id;
  // A node of a server that is down.
  scada::NodeId disconnected_id;
  scada::Status node_status{scada::StatusCode::Good};
  scada::Status children_status{scada::StatusCode::Good};
  int node_reads = 0;
  int children_reads = 0;
  // What the node is named, if not as in the address space.
  std::u16string display_name;
  // Holds the answer to the next read of the node until it completes.
  std::shared_ptr<scada::base::AsyncCompletion> held_read;

 private:
  TestNodeFetcher up_;
};

}  // namespace v3

// A node whose read fails, and what comes of it when it is asked for again.
class V3NodeServiceRereadTest : public Test {
 protected:
  V3NodeServiceRereadTest() {
    fetcher_->failing_id = address_space_->kTestNode1Id;
    MakeService(std::chrono::milliseconds{0});
  }

  void MakeService(std::chrono::milliseconds pause) {
    node_service_.emplace(v3::NodeServiceImplContext{
        .executor_ = executor_,
        .monitored_item_service_ = monitored_item_service_,
        .node_fetcher_ = fetcher_,
        .view_events_provider_ =
            [this](scada::ViewEvents& events) {
              view_events_ = &events;
              return std::make_unique<IViewEventsSubscription>();
            },
        .reread_pause_ = pause});
    node_service_->OnChannelOpened();
    Drain(executor_);
  }

  scada::Status FetchNode() {
    return WaitAwaitable(executor_,
                         FetchNodeStatus(node_service_->GetNode(Id())));
  }

  scada::Status FetchNodeAndChildren() {
    return WaitAwaitable(executor_,
                         FetchChildrenStatus(node_service_->GetNode(Id())));
  }

  const scada::NodeId& Id() const { return fetcher_->failing_id; }

  TestExecutor executor_;
  const std::shared_ptr<TestAddressSpace> address_space_ =
      std::make_shared<TestAddressSpace>();
  NiceMock<scada::MockMonitoredItemService> monitored_item_service_;
  const std::shared_ptr<v3::FailingNodeFetcher> fetcher_ =
      std::make_shared<v3::FailingNodeFetcher>(*address_space_);
  scada::ViewEvents* view_events_ = nullptr;
  std::optional<v3::NodeServiceImpl> node_service_;
};

// One timeout used to stand until the operator signed in again (1322).
TEST_F(V3NodeServiceRereadTest, ANodeThatTimedOutIsReadAgain) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_EQ(FetchNode().code(), scada::StatusCode::Bad_Timeout);

  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNode());
  EXPECT_FALSE(node_service_->GetNode(Id()).browse_name().empty());
}

TEST_F(V3NodeServiceRereadTest, ChildrenThatTimedOutAreReadAgain) {
  fetcher_->children_status = scada::StatusCode::Bad_Timeout;
  EXPECT_EQ(FetchNodeAndChildren().code(), scada::StatusCode::Bad_Timeout);

  fetcher_->children_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNodeAndChildren());
  EXPECT_FALSE(node_service_->GetNode(Id())
                   .targets(scada::id::HierarchicalReferences)
                   .empty());
}

// What is known of the node is good, whatever became of its children.
TEST_F(V3NodeServiceRereadTest, ANodeIsGoodWithoutItsChildren) {
  fetcher_->children_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNodeAndChildren());
  EXPECT_TRUE(FetchNode());
  EXPECT_FALSE(node_service_->GetNode(Id()).browse_name().empty());
}

// A failed node was taken for one read whole, children and all: a folder
// expanded meanwhile stayed empty.
TEST_F(V3NodeServiceRereadTest, AFailedNodeDoesNotClaimItsChildren) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());
  EXPECT_FALSE(node_service_->GetNode(Id()).children_fetched());

  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNode());
  EXPECT_FALSE(node_service_->GetNode(Id()).children_fetched());
  EXPECT_TRUE(FetchNodeAndChildren());
  EXPECT_FALSE(node_service_->GetNode(Id())
                   .targets(scada::id::HierarchicalReferences)
                   .empty());
}

// The rest of the client reads synchronously what it has seen fetched, and
// checks that it is: the old answer stands until there is another.
TEST_F(V3NodeServiceRereadTest, ANodeStaysFetchedWhileItIsReadAgain) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());

  const NodeRef node = node_service_->GetNode(Id());
  EXPECT_NE(executor_.GetTaskCount(), 0u);
  EXPECT_TRUE(node.fetched());
  EXPECT_EQ(node.status().code(), scada::StatusCode::Bad_Timeout);
}

// A view that shows the failed node hears that it is there.
TEST_F(V3NodeServiceRereadTest, ObserversHearOfANodeReadAgain) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());

  int fetched = 0;
  int changed = 0;
  const boost::signals2::scoped_connection fetched_connection =
      node_service_->SubscribeNodeFetched(
          Id(), [&fetched](const NodeFetchedEvent&) { ++fetched; });
  const boost::signals2::scoped_connection changed_connection =
      node_service_->SubscribeNodeSemanticChanged(
          Id(), [&changed](const scada::NodeId&) { ++changed; });
  // Failing the same way again is no news, or a view that asks at every change
  // would ask without end.
  EXPECT_FALSE(FetchNode());
  EXPECT_EQ(fetched, 0);
  EXPECT_EQ(changed, 0);

  fetcher_->node_status = scada::StatusCode::Good;
  // It is enough to show the node.
  node_service_->GetNode(Id());
  Drain(executor_);
  EXPECT_EQ(fetched, 1);
  EXPECT_EQ(changed, 1);
}

// What is shown is asked for at every repaint.
TEST_F(V3NodeServiceRereadTest, ANodeIsNotReadAgainBeforeThePauseIsOver) {
  MakeService(std::chrono::hours{1});
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  for (int i = 0; i < 5; ++i)
    EXPECT_EQ(FetchNode().code(), scada::StatusCode::Bad_Timeout);
  EXPECT_EQ(fetcher_->node_reads, 1);
}

// Refused and missing are answers, and asking again brings the same.
TEST_F(V3NodeServiceRereadTest, AnAnswerIsNotAskedForAgain) {
  for (const scada::StatusCode code : {scada::StatusCode::Bad_UserAccessDenied,
                                       scada::StatusCode::Bad_WrongNodeId}) {
    MakeService(std::chrono::milliseconds{0});
    fetcher_->node_status = code;
    fetcher_->node_reads = 0;
    EXPECT_EQ(FetchNode().code(), code);
    EXPECT_EQ(FetchNode().code(), code);
    EXPECT_EQ(fetcher_->node_reads, 1);
  }
}

// The children of a refused node are read again without it seeming unread.
TEST_F(V3NodeServiceRereadTest, ARefusedNodeStaysRefusedAsItsChildrenLoad) {
  fetcher_->node_status = scada::StatusCode::Bad_UserAccessDenied;
  fetcher_->children_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNodeAndChildren());

  fetcher_->children_status = scada::StatusCode::Good;
  EXPECT_EQ(FetchNodeAndChildren().code(),
            scada::StatusCode::Bad_UserAccessDenied);
  EXPECT_TRUE(node_service_->GetNode(Id()).fetched());
}

// The server goes away before the node is read again: it is waited for, and
// read when it is back.
TEST_F(V3NodeServiceRereadTest, ANodeReadAgainWaitsForItsServer) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());

  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  const NodeRef node = node_service_->GetNode(Id());
  Drain(executor_);
  EXPECT_TRUE(node.fetched());
  EXPECT_FALSE(node.status());

  fetcher_->node_status = scada::StatusCode::Good;
  node_service_->RetryDisconnectedFetches();
  Drain(executor_);
  EXPECT_TRUE(node.status());
}

// A server behind a proxy goes and returns with this connection standing.
TEST_F(V3NodeServiceRereadTest, ANodeReadAgainDoesNotWaitForAProxiedServer) {
  for (const NodeFetchStatus part :
       {NodeFetchStatus::NodeOnly, NodeFetchStatus::ChildrenOnly}) {
    MakeService(std::chrono::milliseconds{0});
    scada::Status& status = part == NodeFetchStatus::NodeOnly
                                ? fetcher_->node_status
                                : fetcher_->children_status;
    status = scada::StatusCode::Bad_Timeout;
    EXPECT_FALSE(FetchNodeAndChildren());
    status = scada::StatusCode::Bad_Disconnected;
    EXPECT_FALSE(FetchNodeAndChildren());
    status = scada::StatusCode::Good;
    EXPECT_TRUE(FetchNodeAndChildren());
  }
}

// It is no longer waiting for a reconnect once it is read.
TEST_F(V3NodeServiceRereadTest, ANodeReadAgainIsNotReadOnReconnect) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());
  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  EXPECT_FALSE(FetchNode());
  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNode());

  const int node_reads = fetcher_->node_reads;
  node_service_->RetryDisconnectedFetches();
  Drain(executor_);
  EXPECT_EQ(fetcher_->node_reads, node_reads);
}

// Whoever asks for both parts is told that the node failed, though its children
// wait for their server.
TEST_F(V3NodeServiceRereadTest, AFailedNodeAnswersForItsWaitingChildren) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  fetcher_->children_status = scada::StatusCode::Bad_Disconnected;
  EXPECT_FALSE(FetchNodeAndChildren());
  // Both are read once the server is back, though nothing says that it is.
  fetcher_->node_status = scada::StatusCode::Good;
  fetcher_->children_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNodeAndChildren());

  // A refusal is not made again, and still is a failure.
  MakeService(std::chrono::milliseconds{0});
  fetcher_->node_status = scada::StatusCode::Bad_UserAccessDenied;
  fetcher_->children_status = scada::StatusCode::Bad_Disconnected;
  EXPECT_EQ(FetchNodeAndChildren().code(),
            scada::StatusCode::Bad_UserAccessDenied);
}

// The children are known, but one of them is of a server that is down.
TEST_F(V3NodeServiceRereadTest, AFailedNodeDoesNotWaitForAChildOfAnother) {
  fetcher_->disconnected_id = address_space_->kTestNode4Id;
  fetcher_->failing_id = address_space_->kTestNode3Id;
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  scada::Status status = scada::StatusCode::Uncertain;
  CoSpawn(executor_, [this, &status]() -> Awaitable<void> {
    status = co_await FetchChildrenStatus(node_service_->GetNode(Id()));
  });
  Drain(executor_);
  EXPECT_EQ(status.code(), scada::StatusCode::Bad_Timeout);
}

// A second server is not connected yet, and the views fill in once it is.
TEST_F(V3NodeServiceRereadTest, ANodeWaitsForItsServerWhateverItsChildren) {
  MakeService(std::chrono::hours{1});
  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  fetcher_->children_status = scada::StatusCode::Bad_Timeout;
  scada::Status node = scada::StatusCode::Uncertain;
  scada::Status both = scada::StatusCode::Uncertain;
  CoSpawn(executor_, [this, &node]() -> Awaitable<void> {
    node = co_await FetchNodeStatus(node_service_->GetNode(Id()));
  });
  CoSpawn(executor_, [this, &both]() -> Awaitable<void> {
    both = co_await FetchChildrenStatus(node_service_->GetNode(Id()));
  });
  Drain(executor_);
  EXPECT_EQ(node.code(), scada::StatusCode::Uncertain);
  EXPECT_EQ(both.code(), scada::StatusCode::Uncertain);

  fetcher_->node_status = scada::StatusCode::Good;
  fetcher_->children_status = scada::StatusCode::Good;
  node_service_->RetryDisconnectedFetches();
  Drain(executor_);
  EXPECT_EQ(node.code(), scada::StatusCode::Good);
  EXPECT_EQ(both.code(), scada::StatusCode::Good);
}

// It would be asked for as long as a view shows it.
TEST_F(V3NodeServiceRereadTest, AnErrorThatStaysIsNotAskedForAgain) {
  fetcher_->node_status = scada::StatusCode::Bad_WrongTypeId;
  EXPECT_FALSE(FetchNode());
  EXPECT_FALSE(FetchNode());
  EXPECT_EQ(fetcher_->node_reads, 1);
}

// Without a connection there is nobody to ask.
TEST_F(V3NodeServiceRereadTest, AFailureIsToldAtOnceWithoutAConnection) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());
  Drain(executor_);
  node_service_->OnChannelClosed();
  EXPECT_EQ(FetchNode().code(), scada::StatusCode::Bad_Timeout);
  // The children were never asked for, and cannot be now.
  EXPECT_EQ(FetchNodeAndChildren().code(), scada::StatusCode::Bad_Timeout);
}

TEST_F(V3NodeServiceRereadTest, ADeletedNodeIsNotBroughtBackByALateAnswer) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());
  Drain(executor_);

  fetcher_->node_status = scada::StatusCode::Good;
  // Observed on the model that is being read: a deleted one is not kept.
  std::vector<NodeFetchedEvent> fetched;
  const boost::signals2::scoped_connection connection =
      node_service_->SubscribeNodeFetched(
          Id(), [&fetched](const NodeFetchedEvent& event) {
            fetched.push_back(event);
          });
  node_service_->GetNode(Id());
  ASSERT_NE(executor_.GetTaskCount(), 0u);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  fetched.clear();
  Drain(executor_);
  EXPECT_TRUE(fetched.empty());
}

TEST_F(V3NodeServiceRereadTest, ANodeCreatedAgainIsRead) {
  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  node_service_->GetNode(Id()).StartFetch(NodeFetchStatus::NodeOnly);
  Drain(executor_);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeAdded});
  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNodeAndChildren());
  EXPECT_FALSE(node_service_->GetNode(Id()).browse_name().empty());
}

// Somebody asked for the node while it was not there.
TEST_F(V3NodeServiceRereadTest, ANodeMissingWhenReadIsReadOnceCreated) {
  fetcher_->node_status = scada::StatusCode::Bad_WrongNodeId;
  EXPECT_FALSE(FetchNode());
  fetcher_->node_status = scada::StatusCode::Good;
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeAdded});
  EXPECT_TRUE(FetchNode());

  // The answer comes after the event.
  MakeService(std::chrono::milliseconds{0});
  fetcher_->node_status = scada::StatusCode::Bad_WrongNodeId;
  node_service_->GetNode(Id()).StartFetch(NodeFetchStatus::NodeOnly);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeAdded});
  Drain(executor_);
  EXPECT_EQ(fetcher_->node_reads, 4);
}

// It was created again while this client was offline, so no event says so.
TEST_F(V3NodeServiceRereadTest, ADeletedNodeIsNotKept) {
  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  node_service_->GetNode(Id()).StartFetch(NodeFetchStatus::NodeOnly);
  Drain(executor_);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNode());
}

// Nor when its read ends without a connection after the deletion.
TEST_F(V3NodeServiceRereadTest, ANodeDeletedDuringAReadIsNotKept) {
  fetcher_->node_status = scada::StatusCode::Bad_Disconnected;
  node_service_->GetNode(Id()).StartFetch(NodeFetchStatus::NodeOnly);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  Drain(executor_);
  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNode());
}

// The answer to the read asked for before the deletion is not the new node's.
TEST_F(V3NodeServiceRereadTest, ANodeCreatedAgainDuringAReadIsReadAfterIt) {
  node_service_->GetNode(Id()).StartFetch(NodeFetchStatus::NodeAndChildren);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  EXPECT_EQ(node_service_->GetNode(Id()).children_status().code(),
            scada::StatusCode::Bad_WrongNodeId);
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeAdded});
  Drain(executor_);
  EXPECT_EQ(fetcher_->node_reads, 2);
  EXPECT_EQ(fetcher_->children_reads, 2);
  EXPECT_TRUE(FetchNodeAndChildren());
}

// Nor is the answer to a refresh that began before the deletion.
TEST_F(V3NodeServiceRereadTest, ANodeCreatedAgainIsNotRefreshedWithTheOldOne) {
  EXPECT_TRUE(FetchNodeAndChildren());
  Drain(executor_);
  fetcher_->display_name = u"Old";
  const auto held = std::make_shared<scada::base::AsyncCompletion>(executor_);
  fetcher_->held_read = held;
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::ReferenceAdded});
  Drain(executor_);
  ASSERT_EQ(fetcher_->held_read, nullptr);

  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeDeleted});
  fetcher_->display_name = u"New";
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::NodeAdded});
  EXPECT_TRUE(FetchNodeAndChildren());
  held->Complete();
  Drain(executor_);
  EXPECT_EQ(ToString16(node_service_->GetNode(Id()).display_name()), u"New");
}

// An import reports thousands of changes, and does not call for as many reads.
TEST_F(V3NodeServiceRereadTest, AChangeDoesNotShortenThePause) {
  MakeService(std::chrono::hours{1});
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNode());
  const int node_reads = fetcher_->node_reads;
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::ReferenceAdded});
  Drain(executor_);
  EXPECT_EQ(fetcher_->node_reads, node_reads);
}

// The children were read before the change, and the node after it.
TEST_F(V3NodeServiceRereadTest, AChangeOfAFailedNodeReachesItsChildren) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNodeAndChildren());
  view_events_->OnModelChanged(
      {.node_id = Id(), .verb = scada::ModelChangeEvent::ReferenceAdded});
  const int children_reads = fetcher_->children_reads;

  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNodeAndChildren());
  Drain(executor_);
  EXPECT_GT(fetcher_->children_reads, children_reads);
}

// Both parts can fail on their own, and the node is good with neither missing.
TEST_F(V3NodeServiceRereadTest, BothPartsAreReadAgain) {
  fetcher_->node_status = scada::StatusCode::Bad_Timeout;
  fetcher_->children_status = scada::StatusCode::Bad_Timeout;
  EXPECT_FALSE(FetchNodeAndChildren());

  fetcher_->node_status = scada::StatusCode::Good;
  EXPECT_FALSE(FetchNodeAndChildren());
  fetcher_->children_status = scada::StatusCode::Good;
  EXPECT_TRUE(FetchNodeAndChildren());
}

TEST(V3NodeServiceLifetimeTest, AFetchCompletingAfterDestructionDoesNothing) {
  TestExecutor executor;
  auto address_space = std::make_shared<TestAddressSpace>();
  NiceMock<scada::MockMonitoredItemService> monitored_item_service;

  alignas(
      v3::NodeServiceImpl) unsigned char storage[sizeof(v3::NodeServiceImpl)];
  auto* node_service = new (
      storage) v3::NodeServiceImpl{v3::NodeServiceImplContext{
      .executor_ = executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = std::make_shared<v3::TestNodeFetcher>(*address_space),
      .view_events_provider_ = [](scada::ViewEvents&) {
        return std::make_unique<IViewEventsSubscription>();
      }}};
  node_service->OnChannelOpened();
  for (size_t i = 0; i < 100 && executor.GetTaskCount() != 0; ++i)
    executor.Poll();

  // One fetch of a node the server has, one of a node it lacks: the success
  // and the error path both resume into the service.
  node_service->GetNode(address_space->kTestNode1Id)
      .StartFetch(NodeFetchStatus::NodeOnly);
  node_service->GetNode(scada::NodeId{987654, 1})
      .StartFetch(NodeFetchStatus::NodeOnly);
  ASSERT_NE(executor.GetTaskCount(), 0u);

  node_service->~NodeServiceImpl();
  std::memset(storage, 0xA5, sizeof(storage));

  for (size_t i = 0; i < 100 && executor.GetTaskCount() != 0; ++i)
    executor.Poll();
  EXPECT_EQ(executor.GetTaskCount(), 0u);
}

template <class NodeServiceImpl>
class NodeServiceTest : public Test {
 public:
  NodeServiceTest();
  ~NodeServiceTest();

 protected:
  std::shared_ptr<NodeServiceImpl> CreateNodeServiceImpl();
  ViewEventsProvider MakeViewEventsProvider();

  void OpenChannel();
  void DrainExecutor();

  void ExpectAnyUpdates();
  void ExpectNoUpdates();

  void ValidateFetchUnknownNode(const scada::NodeId& unknown_node_id);
  void ValidateNodeFetched(const NodeRef& node);

  RecordingNodeObserver node_service_observer_;

  scada::ViewEvents* view_events_ = nullptr;

  BaseNodeServiceTestEnvironment base_env_{
      .executor = TestExecutor{},
      .server_address_space = std::make_shared<TestAddressSpace>(),
      .view_events_provider = MakeViewEventsProvider()};

  const std::shared_ptr<NodeServiceImpl> node_service_ =
      CreateNodeServiceImpl();
};

template <class NodeServiceImpl>
class CommonNodeServiceTest : public NodeServiceTest<NodeServiceImpl> {};

using CommonNodeServiceImpls = Types<v3::NodeServiceImpl>;
TYPED_TEST_SUITE(CommonNodeServiceTest, CommonNodeServiceImpls);

template <class NodeServiceImpl>
NodeServiceTest<NodeServiceImpl>::NodeServiceTest() {
  node_service_observer_.Connect(*node_service_);
}

template <class NodeServiceImpl>
NodeServiceTest<NodeServiceImpl>::~NodeServiceTest() {
  node_service_observer_.Disconnect();
}

template <>
std::shared_ptr<v3::NodeServiceImpl>
NodeServiceTest<v3::NodeServiceImpl>::CreateNodeServiceImpl() {
  auto context = std::make_shared<v3::NodeServiceTestContext>(base_env_);
  return std::shared_ptr<v3::NodeServiceImpl>(context, &context->node_service);
}

template <class NodeServiceImpl>
ViewEventsProvider NodeServiceTest<NodeServiceImpl>::MakeViewEventsProvider() {
  return [this](scada::ViewEvents& events)
             -> std::unique_ptr<IViewEventsSubscription> {
    scada::base::Check(!view_events_);
    view_events_ = &events;
    return std::make_unique<IViewEventsSubscription>();
  };
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::OpenChannel() {
  node_service_->OnChannelOpened();
  DrainExecutor();
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::DrainExecutor() {
  for (size_t i = 0; i < 100 && base_env_.executor.GetTaskCount() != 0; ++i)
    base_env_.executor.Poll();
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::ValidateNodeFetched(
    const NodeRef& node) {
  DrainExecutor();

  auto& server_address_space = *this->base_env_.server_address_space;

  EXPECT_TRUE(node.fetched());
  EXPECT_TRUE(node.status());

  // Type definition.
  auto type_definition = node.type_definition();
  EXPECT_TRUE(type_definition);
  EXPECT_TRUE(type_definition.fetched());
  EXPECT_EQ(type_definition.node_id(), server_address_space.kTestTypeId);

  // Supertype.
  auto supertype = type_definition.supertype();
  EXPECT_TRUE(supertype);
  EXPECT_TRUE(supertype.fetched());
  EXPECT_EQ(supertype.node_id(), scada::id::BaseObjectType);

  // Attributes.
  EXPECT_EQ(node.node_class(), scada::NodeClass::Object);
  EXPECT_EQ(node.browse_name(), "TestNode2");
  EXPECT_EQ(node.display_name(), u"TestNode2DisplayName");

  // Properties.
  EXPECT_EQ(scada::Variant{"TestNode2.TestProp1.Value"},
            node[server_address_space.kTestProp1Id].value());
  EXPECT_EQ(scada::Variant{"TestNode2.TestProp2.Value"},
            node[server_address_space.kTestProp2Id].value());

  // References.
  EXPECT_EQ(node.target(server_address_space.kTestReferenceTypeId).node_id(),
            server_address_space.kTestNode3Id);
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::ValidateFetchUnknownNode(
    const scada::NodeId& unknown_node_id) {
  auto& server_address_space = *this->base_env_.server_address_space;

  EXPECT_CALL(server_address_space, Read(_, Each(NodeIs(unknown_node_id))))
      .Times(AtMost(1));

  EXPECT_CALL(server_address_space,
              Browse(/*context=*/_, /*inputs=*/Each(NodeIs(unknown_node_id))))
      .Times(AtMost(2));

  node_service_observer_.ClearEvents();

  auto node = this->node_service_->GetNode(unknown_node_id);

  node.StartFetch(NodeFetchStatus::NodeOnly);
  DrainExecutor();

  EXPECT_TRUE(node.fetched());
  EXPECT_TRUE(node.children_fetched());
  EXPECT_FALSE(node.status());

  // Only the fetch-error notifications for the unknown node are allowed.
  EXPECT_THAT(node_service_observer_.model_change_events, IsEmpty());
  EXPECT_THAT(node_service_observer_.state_changed_events, IsEmpty());
  EXPECT_LE(node_service_observer_.semantic_changed_node_ids.size(), 1u);
  EXPECT_THAT(node_service_observer_.semantic_changed_node_ids,
              Each(unknown_node_id));
  EXPECT_LE(node_service_observer_.node_fetched_events.size(), 1u);
  EXPECT_THAT(node_service_observer_.node_fetched_events,
              Each(FieldsAre(unknown_node_id, NodeFetchStatus::None)));
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::ExpectAnyUpdates() {
  auto& server_address_space = *this->base_env_.server_address_space;

  EXPECT_CALL(server_address_space, Read(_, _)).Times(AnyNumber());
  EXPECT_CALL(server_address_space, Browse(_, _)).Times(AnyNumber());
}

template <class NodeServiceImpl>
void NodeServiceTest<NodeServiceImpl>::ExpectNoUpdates() {
  DrainExecutor();

  auto& server_address_space = *this->base_env_.server_address_space;

  Mock::VerifyAndClearExpectations(&server_address_space);
  node_service_observer_.ClearEvents();
}

TYPED_TEST(CommonNodeServiceTest, FetchNode_NodeOnly_FetchesCoreAttributes) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto node_id = server_address_space.kTestNode2Id;

  this->OpenChannel();
  this->ExpectAnyUpdates();

  auto node = this->node_service_->GetNode(node_id);

  node.StartFetch(NodeFetchStatus::NodeOnly);
  this->DrainExecutor();

  EXPECT_TRUE(node.fetched());
  EXPECT_TRUE(node.status());
  EXPECT_EQ(node.node_class(), scada::NodeClass::Object);
  EXPECT_EQ(node.browse_name(), "TestNode2");
  EXPECT_EQ(node.display_name(), u"TestNode2DisplayName");
}
// v3-specific residency and snapshot tests. GetResidentNodeCount is only
// exposed by v3::NodeServiceImpl, so these are not part of the typed suites.
class V3NodeServiceTest : public NodeServiceTest<v3::NodeServiceImpl> {
 public:
  V3NodeServiceTest() {
    ExpectAnyUpdates();
    observer_.Connect(*node_service_);
  }

 protected:
  RecordingNodeObserver observer_;
};

TEST_F(V3NodeServiceTest, FetchDoesNotMaterializeReferenceNeighborhood) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto node_id = server_address_space.kTestNode2Id;

  this->OpenChannel();

  // GetNode starts a NodeOnly fetch; TestNode2 carries references to its
  // parent, type definition, properties and TestNode3.
  auto node = this->node_service_->GetNode(node_id);
  this->DrainExecutor();

  EXPECT_TRUE(node.fetched());

  // Fetching a node must not create models for its reference neighborhood.
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 1u);
}

// Regression: a children fetch also node-fetches every child, and each
// child's node fetch pushes a mirror of its parent reference back into the
// resident parent (OnFetched). The parent's own children-fetch result then
// reported the same edges again, so tables and trees saw every child twice.
TEST_F(V3NodeServiceTest, ChildrenReportedOnceAfterNodeAndChildrenFetch) {
  auto& server_address_space = *this->base_env_.server_address_space;

  this->OpenChannel();

  auto node = this->node_service_->GetNode(server_address_space.kTestNode3Id);
  node.StartFetch(NodeFetchStatus::NodeAndChildren);
  this->DrainExecutor();

  ASSERT_TRUE(node.fetched());
  ASSERT_TRUE(node.children_fetched());

  // targets(HierarchicalReferences) resolves each edge's reference type
  // against the *fetched* type hierarchy: an unfetched supertype chain
  // silently fails the subtype match (the production client fetches the
  // whole type system at login). Fetch the chain the assertion depends on —
  // HasComponent's match needs both hops (HasComponent → Aggregates →
  // HierarchicalReferences), while Organizes matches after one.
  for (const auto& reference_type_id :
       {scada::id::Organizes, scada::id::HasProperty, scada::id::HasComponent,
        scada::id::Aggregates}) {
    this->node_service_->GetNode(reference_type_id)
        .StartFetch(NodeFetchStatus::NodeOnly);
  }
  this->DrainExecutor();

  std::unordered_map<scada::NodeId, int> counts;
  for (const NodeRef& child : node.targets(scada::id::HierarchicalReferences)) {
    ++counts[child.node_id()];
  }

  // TestNode3 organizes TestNode4 and aggregates TestNode5 (plus its two
  // property declarations) — each must be reported exactly once.
  EXPECT_THAT(counts, Contains(Key(server_address_space.kTestNode4Id)));
  EXPECT_THAT(counts, Contains(Key(server_address_space.kTestNode5Id)));
  EXPECT_THAT(counts, Each(Pair(_, 1)));
}

// Regression: v3 never raised NodeFetched, so a consumer waiting for a node's
// children -- the client's alias table, NodeAwaitable -- waited forever unless
// the node happened to be loaded already when it subscribed.
TEST_F(V3NodeServiceTest, AFetchReportsWhenTheChildrenAreIn) {
  auto& server_address_space = *this->base_env_.server_address_space;
  this->OpenChannel();

  auto node = this->node_service_->GetNode(server_address_space.kTestNode3Id);
  bool children_in_when_told = false;
  boost::signals2::scoped_connection service_wide =
      this->node_service_->SubscribeNodeFetched(
          [&](const NodeFetchedEvent& event) {
            if (event.node_id == node.node_id() && node.children_fetched())
              children_in_when_told = true;
          });
  RecordingNodeObserver per_node;
  per_node.Connect(node);

  node.StartFetch(NodeFetchStatus::NodeAndChildren);
  this->DrainExecutor();

  ASSERT_TRUE(node.children_fetched());
  EXPECT_TRUE(children_in_when_told);
  EXPECT_THAT(per_node.node_fetched_events,
              Contains(Field(&NodeFetchedEvent::node_id, node.node_id())));
}

TEST_F(V3NodeServiceTest, ServiceObserverSeesEventsForNonResidentNodes) {
  this->OpenChannel();

  const scada::NodeId node_id{1, 100};
  const scada::ModelChangeEvent reference_changed_event{
      node_id, {}, scada::ModelChangeEvent::ReferenceAdded};
  const scada::ModelChangeEvent node_added_event{
      node_id, {}, scada::ModelChangeEvent::NodeAdded};

  this->view_events_->OnModelChanged(reference_changed_event);
  this->view_events_->OnModelChanged(node_added_event);
  this->view_events_->OnNodeSemanticsChanged(
      scada::SemanticChangeEvent{node_id});

  EXPECT_THAT(this->observer_.model_change_events,
              ElementsAre(reference_changed_event, node_added_event));
  EXPECT_THAT(this->observer_.semantic_changed_node_ids, ElementsAre(node_id));

  // Event routing must not create models either.
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 0u);
}

TEST_F(V3NodeServiceTest, PerNodeSubscriptionDoesNotPinResidency) {
  this->OpenChannel();

  // A node that is never fetched, so nothing else keeps it resident.
  const scada::NodeId node_id{1, 100};

  int model_changes = 0;
  int semantic_changes = 0;
  auto model_connection = this->node_service_->SubscribeModelChanged(
      node_id, [&](const scada::ModelChangeEvent&) { ++model_changes; });
  auto semantic_connection = this->node_service_->SubscribeNodeSemanticChanged(
      node_id, [&](const scada::NodeId&) { ++semantic_changes; });

  // Subscribing stores signals in the service's subscription table only; it
  // must not materialize (or pin) a model for the node.
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 0u);

  // Remote per-node changes still reach the subscriber even though the node is
  // not resident, and delivery still does not create a model.
  this->view_events_->OnModelChanged(scada::ModelChangeEvent{
      node_id, {}, scada::ModelChangeEvent::ReferenceAdded});
  this->view_events_->OnNodeSemanticsChanged(
      scada::SemanticChangeEvent{node_id});

  EXPECT_EQ(model_changes, 1);
  EXPECT_EQ(semantic_changes, 1);
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 0u);
}

TEST_F(V3NodeServiceTest, NodeDeletedNotifiesPerNodeObservers) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto node_id = server_address_space.kTestNode1Id;

  this->OpenChannel();

  auto node = this->node_service_->GetNode(node_id);
  this->DrainExecutor();
  ASSERT_TRUE(node.fetched());
  ASSERT_TRUE(node.status());

  RecordingNodeObserver node_observer;
  node_observer.Connect(node);

  const scada::ModelChangeEvent node_deleted_event{
      node_id, {}, scada::ModelChangeEvent::NodeDeleted};
  this->view_events_->OnModelChanged(node_deleted_event);

  // Per-node observers receive the deletion even though the subscription no
  // longer pins the model resident. Because the deletion also drops the
  // model's keep-alive pin and nothing else holds it (the subscription lives
  // in the service table, not on the model), the model is then evicted.
  EXPECT_THAT(node_observer.model_change_events,
              ElementsAre(node_deleted_event));
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 0u);
}

TEST_F(V3NodeServiceTest, FetchUnknownNodeReportsError) {
  const scada::NodeId unknown_node_id{1, 100};

  this->OpenChannel();

  auto node = this->node_service_->GetNode(unknown_node_id);
  this->DrainExecutor();

  // The error lands on the requesting (resident) model without creating any
  // other models as a side effect.
  EXPECT_TRUE(node.fetched());
  EXPECT_FALSE(node.status());
  EXPECT_EQ(this->node_service_->GetResidentNodeCount(), 1u);
}

TEST_F(V3NodeServiceTest, NeighborSnapshotRepublishedOnInverseReferencePush) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto neighbor_id = server_address_space.kTestNode3Id;
  const auto node_id = server_address_space.kTestNode2Id;

  this->OpenChannel();

  auto neighbor = this->node_service_->GetNode(neighbor_id);
  this->DrainExecutor();

  const scada::NodeStatePtr old_state = this->observer_.last_state(neighbor_id);
  ASSERT_NE(old_state, nullptr);

  // TestNode2 references TestNode3; fetching it pushes the inverse reference
  // into the resident neighbor, which republishes its snapshot.
  auto node = this->node_service_->GetNode(node_id);
  this->DrainExecutor();

  const scada::NodeStatePtr new_state = this->observer_.last_state(neighbor_id);
  ASSERT_NE(new_state, nullptr);
  EXPECT_NE(new_state, old_state);

  bool has_inverse_reference = false;
  for (const auto& reference : new_state->references) {
    if (!reference.forward && reference.node_id == node_id)
      has_inverse_reference = true;
  }
  EXPECT_TRUE(has_inverse_reference);
}

TEST_F(V3NodeServiceTest, PublishesImmutableSnapshotOnFetch) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto node_id = server_address_space.kTestNode2Id;

  this->OpenChannel();

  auto node = this->node_service_->GetNode(node_id);
  this->DrainExecutor();

  ASSERT_TRUE(node.fetched());

  // Exactly one snapshot is published per fetch batch, and it carries the
  // fetched node data.
  ASSERT_EQ(this->observer_.state_changed_events.size(), 1u);
  const auto& event = this->observer_.state_changed_events.front();
  EXPECT_EQ(event.node_id, node_id);
  EXPECT_TRUE(Includes(event.fetch_status, NodeFetchStatus::NodeOnly));
  ASSERT_NE(event.state, nullptr);
  EXPECT_EQ(event.state->node_id, node_id);
  EXPECT_EQ(event.state->attributes.browse_name, "TestNode2");
}

TEST_F(V3NodeServiceTest, SnapshotIsCopyOnWrite) {
  auto& server_address_space = *this->base_env_.server_address_space;
  const auto node_id = server_address_space.kTestNode2Id;

  this->OpenChannel();

  auto node = this->node_service_->GetNode(node_id);
  this->DrainExecutor();

  const scada::NodeStatePtr old_state = this->observer_.last_state(node_id);
  ASSERT_NE(old_state, nullptr);
  const size_t old_reference_count = old_state->references.size();

  // Children fetch publishes a new self-contained snapshot that includes the
  // child references; the previously published snapshot stays frozen.
  node.StartFetch(NodeFetchStatus::NodeAndChildren);
  this->DrainExecutor();

  const scada::NodeStatePtr new_state = this->observer_.last_state(node_id);
  ASSERT_NE(new_state, nullptr);
  EXPECT_NE(new_state, old_state);
  EXPECT_EQ(old_state->references.size(), old_reference_count);
  EXPECT_GT(new_state->references.size(), old_reference_count);
}

// Keep-alive tests need a non-zero capacity, so they build their own context
// instead of using the V3NodeServiceTest fixture.
class V3KeepAliveTest : public Test {
 protected:
  void DrainExecutor() {
    for (size_t i = 0; i < 100 && base_env_.executor.GetTaskCount() != 0; ++i)
      base_env_.executor.Poll();
  }

  scada::ViewEvents* view_events_ = nullptr;

  BaseNodeServiceTestEnvironment base_env_{
      .executor = TestExecutor{},
      .server_address_space = std::make_shared<TestAddressSpace>(),
      .view_events_provider = [this](scada::ViewEvents& events)
          -> std::unique_ptr<IViewEventsSubscription> {
        view_events_ = &events;
        return std::make_unique<IViewEventsSubscription>();
      }};

  v3::NodeServiceTestContext context_{base_env_, /*keep_alive_capacity=*/2};
};

TEST_F(V3KeepAliveTest, KeepAliveWindowRetainsRecentModels) {
  auto& server_address_space = *base_env_.server_address_space;
  auto& node_service = context_.node_service;

  node_service.OnChannelOpened();

  // All NodeRefs are dropped immediately; only the 2-slot keep-alive window
  // holds models after the fetches complete.
  node_service.GetNode(server_address_space.kTestNode1Id);
  node_service.GetNode(server_address_space.kTestNode2Id);
  node_service.GetNode(server_address_space.kTestNode3Id);
  DrainExecutor();

  EXPECT_EQ(node_service.GetResidentNodeCount(), 2u);
}

TEST_F(V3KeepAliveTest, NodeDeletedEvictsKeepAlivePin) {
  auto& server_address_space = *base_env_.server_address_space;
  auto& node_service = context_.node_service;
  const auto node_id = server_address_space.kTestNode1Id;

  node_service.OnChannelOpened();

  node_service.GetNode(node_id);
  DrainExecutor();
  ASSERT_EQ(node_service.GetResidentNodeCount(), 1u);

  view_events_->OnModelChanged(scada::ModelChangeEvent{
      node_id, {}, scada::ModelChangeEvent::NodeDeleted});

  EXPECT_EQ(node_service.GetResidentNodeCount(), 0u);
}

// Residency semantics under the cursor model: NodeRefs no longer pin, so a
// node stays resident only via keep-alive (disabled here), an in-flight fetch,
// a pending pre-channel fetch, or an active subscription. Uses a zero-capacity
// keep-alive so those pins are observed directly.
class V3ResidencyTest : public Test {
 protected:
  void DrainExecutor() {
    for (size_t i = 0; i < 100 && base_env_.executor.GetTaskCount() != 0; ++i)
      base_env_.executor.Poll();
  }

  scada::ViewEvents* view_events_ = nullptr;

  BaseNodeServiceTestEnvironment base_env_{
      .executor = TestExecutor{},
      .server_address_space = std::make_shared<TestAddressSpace>(),
      .view_events_provider = [this](scada::ViewEvents& events)
          -> std::unique_ptr<IViewEventsSubscription> {
        view_events_ = &events;
        return std::make_unique<IViewEventsSubscription>();
      }};

  v3::NodeServiceTestContext context_{base_env_, /*keep_alive_capacity=*/0};
  v3::NodeServiceImpl& node_service_ = context_.node_service;
};

// A cursor alone no longer pins its node: once the initiating fetch completes
// and nothing else holds the model, it is released.
TEST_F(V3ResidencyTest, CursorAloneDoesNotPinNode) {
  auto& server_address_space = *base_env_.server_address_space;

  node_service_.OnChannelOpened();

  auto node = node_service_.GetNode(server_address_space.kTestNode1Id);
  DrainExecutor();

  // The cursor `node` is still in scope, yet the model is gone.
  EXPECT_EQ(node_service_.GetResidentNodeCount(), 0u);
}

// A node-scoped subscription does NOT keep the node resident: subscription
// signals live in the service's NodeSubscriptionTable, decoupled from the
// model. (Subscribers still receive events for non-resident nodes; see
// V3NodeServiceTest.PerNodeSubscriptionDoesNotPinResidency.)
TEST_F(V3ResidencyTest, SubscriptionDoesNotPinNode) {
  auto& server_address_space = *base_env_.server_address_space;

  node_service_.OnChannelOpened();

  auto node = node_service_.GetNode(server_address_space.kTestNode1Id);
  RecordingNodeObserver observer;
  observer.Connect(node);  // node-scoped subscriptions no longer pin the model
  DrainExecutor();

  // With the in-flight fetch settled, keep-alive disabled in this fixture, and
  // the cursor not pinning, nothing keeps the model resident.
  EXPECT_EQ(node_service_.GetResidentNodeCount(), 0u);
}

// An in-flight fetch pins its target even if the caller drops the cursor.
TEST_F(V3ResidencyTest, InFlightFetchPinsModel) {
  auto& server_address_space = *base_env_.server_address_space;

  node_service_.OnChannelOpened();

  node_service_.GetNode(server_address_space.kTestNode2Id);  // cursor dropped

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 1u);

  DrainExecutor();

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 0u);
}

// A fetch queued before the channel opens pins its model until it can run.
TEST_F(V3ResidencyTest, PendingFetchPinsModel) {
  auto& server_address_space = *base_env_.server_address_space;

  node_service_.GetNode(server_address_space.kTestNode2Id);  // channel closed

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 1u);

  node_service_.OnChannelOpened();
  DrainExecutor();

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 0u);
}

// Reading through a cursor whose entry was evicted transparently re-fetches:
// the read re-creates the entry and kicks a NodeOnly fetch, which pins it.
TEST_F(V3ResidencyTest, ReadReFetchesEvictedNode) {
  auto& server_address_space = *base_env_.server_address_space;

  node_service_.OnChannelOpened();

  auto node = node_service_.GetNode(server_address_space.kTestNode1Id);
  DrainExecutor();
  ASSERT_EQ(node_service_.GetResidentNodeCount(), 0u);  // evicted

  node.display_name();  // a read on the evicted cursor

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 1u);  // re-fetch in flight

  DrainExecutor();

  EXPECT_EQ(node_service_.GetResidentNodeCount(), 0u);
}

// Regression for a use-after-free in v3::NodeModelImpl::OnChildrenFetched.
//
// The children-fetch tail runs SetFetchStatus -> NotifyCallbacks, which resumes
// other fetch coroutines that can, in turn, evict this very model from the
// keep-alive window and free it. The coroutine held `this` only as a raw
// pointer guarded by a one-shot `reference_request` check taken *before* the
// tail, so the model could be freed mid-tail and the remaining notifications
// touched freed memory (observed as a client SIGSEGV during object-tree
// expansion under real server latency). The fix pins `self` across the tail.
//
// Reproduction: a leaf node fetched NodeAndChildren has empty children, so its
// tail runs while it sits alone in the 1-slot keep-alive. A fetch-completion
// callback then touches another node, evicting (and, without the fix, freeing)
// the leaf while its tail is still executing. Most reliably fails under a
// sanitizer / libgmalloc; the pin makes it safe in every build.
class V3ChildrenFetchReentrancyTest : public Test {
 protected:
  void DrainExecutor() {
    for (size_t i = 0; i < 100 && base_env_.executor.GetTaskCount() != 0; ++i)
      base_env_.executor.Poll();
  }

  scada::ViewEvents* view_events_ = nullptr;

  BaseNodeServiceTestEnvironment base_env_{
      .executor = TestExecutor{},
      .server_address_space = std::make_shared<TestAddressSpace>(),
      .view_events_provider = [this](scada::ViewEvents& events)
          -> std::unique_ptr<IViewEventsSubscription> {
        view_events_ = &events;
        return std::make_unique<IViewEventsSubscription>();
      }};

  v3::NodeServiceTestContext context_{base_env_, /*keep_alive_capacity=*/1};
};

TEST_F(V3ChildrenFetchReentrancyTest,
       ChildrenFetchTailSurvivesKeepAliveEviction) {
  auto& server_address_space = *base_env_.server_address_space;
  auto& node_service = context_.node_service;

  node_service.OnChannelOpened();

  // A reference type has no hierarchical children, so FetchChildren returns
  // empty and the children-fetch tail runs with the node as the sole keep-alive
  // entry.
  const auto leaf = server_address_space.kTestReferenceTypeId;
  const auto other = server_address_space.kTestNode1Id;

  bool fetch_completed = false;
  CoSpawn(base_env_.executor, [&]() -> Awaitable<void> {
    co_await node_service.Fetch(leaf, NodeFetchStatus::NodeAndChildren);
    // Resumed from inside the leaf's OnChildrenFetched tail (SetFetchStatus ->
    // NotifyCallbacks). Touching another node evicts the sole keep-alive entry,
    // freeing the leaf while its tail is still running.
    node_service.GetNode(other);
    fetch_completed = true;
  });

  DrainExecutor();

  // Reaching here without a use-after-free is the regression: the tail must
  // have survived the re-entrant eviction of its own model.
  EXPECT_TRUE(fetch_completed);
}
