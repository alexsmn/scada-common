// A node that is already read follows the changes the server reports of it.

#include "base/test/test_executor.h"
#include "node_service/test/recording_node_observer.h"
#include "node_service/v3/node_fetcher.h"
#include "node_service/v3/node_service_impl.h"
#include "scada/co_result.h"
#include "scada/monitored_item_service_mock.h"
#include "scada/standard_node_ids.h"

#include "base/async_completion.h"

#include <gmock/gmock.h>

#include <map>
#include <set>

namespace v3 {
namespace {

using testing::ElementsAre;
using testing::IsEmpty;
using testing::NiceMock;

// A server whose nodes the test edits. It counts the reads, and can hold them.
class EditableNodeFetcher final : public NodeFetcher {
 public:
  explicit EditableNodeFetcher(AnyExecutor executor)
      : executor_{std::move(executor)} {}

  scada::CoStatusOr<scada::NodeState> FetchNode(
      const scada::NodeId& node_id) override {
    ++node_reads[node_id];
    ++open_;
    max_open = std::max(max_open, open_);
    // Read at once, answered later: a change made meanwhile is not in it.
    const auto i = nodes.find(node_id);
    scada::StatusOr<scada::NodeState> result =
        i != nodes.end() ? scada::StatusOr<scada::NodeState>{i->second}
                         : scada::StatusCode::Bad_WrongNodeId;
    if (status != scada::StatusCode::Good)
      result = status;
    if (down.contains(node_id))
      result = scada::StatusCode::Bad_Disconnected;
    if (hold || hold_only == node_id) {
      scada::base::AsyncCompletion& completion = held_.emplace_back(executor_);
      co_await completion.Wait();
    }
    --open_;
    co_return result;
  }

  scada::CoStatusOr<scada::ReferenceDescriptions> FetchChildren(
      const scada::NodeId& node_id) override {
    ++children_reads;
    co_return children[node_id];
  }

  // Answers the reads held right now.
  void Release() {
    const auto held = std::exchange(held_, {});
    for (const scada::base::AsyncCompletion& completion : held)
      completion.Complete();
  }

  std::map<scada::NodeId, scada::NodeState> nodes;
  std::map<scada::NodeId, scada::ReferenceDescriptions> children;
  std::map<scada::NodeId, int> node_reads;
  int children_reads = 0;
  int max_open = 0;
  bool hold = false;
  // Holds the reads of this node alone.
  scada::NodeId hold_only;
  // Nodes of a server that is down.
  std::set<scada::NodeId> down;
  scada::StatusCode status = scada::StatusCode::Good;

 private:
  AnyExecutor executor_;
  int open_ = 0;
  std::vector<scada::base::AsyncCompletion> held_;
};

class NodeRefreshTest : public testing::Test {
 protected:
  static constexpr scada::NodeId kNode{1, 7};
  static constexpr scada::NodeId kOther{2, 7};
  static constexpr scada::NodeId kThird{3, 7};
  static constexpr scada::NodeId kProperty{4, 7};
  static constexpr scada::NodeId kNewChild{5, 7};

  NodeRefreshTest() {
    for (const scada::NodeId& id : {kNode, kOther, kThird, kNewChild})
      AddNode(id, u"Before");
    AddNode(scada::id::HasProperty, u"HasProperty");
    AddNode(scada::id::Organizes, u"Organizes");
    AddNode(scada::id::HasModellingRule, u"HasModellingRule");
    AddNode(kProperty, u"Property");
    fetcher_->nodes[kProperty].attributes.value = scada::Variant{1};
    fetcher_->children[kNode] = {{scada::id::HasProperty, true, kProperty}};

    node_service_.OnChannelOpened();
    observer_.Connect(node_service_);
  }

  void AddNode(const scada::NodeId& node_id, std::u16string display_name) {
    fetcher_->nodes[node_id] = {
        .node_id = node_id,
        .attributes = {.browse_name = "Node",
                       .display_name = std::move(display_name)}};
  }

  void Rename(const scada::NodeId& node_id, std::u16string display_name) {
    fetcher_->nodes[node_id].attributes.display_name = std::move(display_name);
  }

  void Drain() {
    for (int i = 0; i < 10000 && executor_.GetTaskCount() != 0; ++i)
      executor_.Poll();
    ASSERT_EQ(executor_.GetTaskCount(), 0u);
  }

  NodeRef Load(const scada::NodeId& node_id, NodeFetchStatus status) {
    NodeRef node = node_service_.GetNode(node_id);
    node.StartFetch(status);
    Drain();
    return node;
  }

  void ReportSemanticChange(const scada::NodeId& node_id) {
    view_events_->OnNodeSemanticsChanged({node_id});
  }

  void ReportReferenceChange(const scada::NodeId& node_id) {
    view_events_->OnModelChanged(
        {node_id, {}, scada::ModelChangeEvent::ReferenceAdded});
  }

  std::vector<scada::NodeId> Inverse(const NodeRef& node) {
    std::vector<scada::NodeId> ids;
    for (const NodeRef& source :
         node.inverse_targets(scada::id::HasModellingRule)) {
      ids.push_back(source.node_id());
    }
    return ids;
  }

  TestExecutor executor_;
  scada::ViewEvents* view_events_ = nullptr;
  std::shared_ptr<EditableNodeFetcher> fetcher_{
      std::make_shared<EditableNodeFetcher>(executor_)};
  NiceMock<scada::MockMonitoredItemService> monitored_item_service_;
  NodeServiceImpl node_service_{NodeServiceImplContext{
      .executor_ = executor_,
      .monitored_item_service_ = monitored_item_service_,
      .node_fetcher_ = fetcher_,
      .view_events_provider_ = [this](scada::ViewEvents& events) {
        view_events_ = &events;
        return std::make_unique<IViewEventsSubscription>();
      }}};
  RecordingNodeObserver observer_;
};

TEST_F(NodeRefreshTest, ASemanticChangeBringsTheNewAttributes) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  Rename(kNode, u"After");

  std::vector<std::u16string> names_when_told;
  const auto connection =
      node.SubscribeNodeSemanticChanged([&](const scada::NodeId&) {
        names_when_told.push_back(node.display_name().text);
      });
  ReportSemanticChange(kNode);
  Drain();

  EXPECT_EQ(node.display_name(), u"After");
  // Told last when the new state can be read.
  ASSERT_FALSE(names_when_told.empty());
  EXPECT_EQ(names_when_told.back(), u"After");
}

// The server reports a changed property for the node that has it, as when the
// number of decimals of a shared format is edited (backlog 1301).
TEST_F(NodeRefreshTest, ASemanticChangeBringsTheNewPropertyValues) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeAndChildren);
  const NodeRef property = node_service_.GetNode(kProperty);
  ASSERT_EQ(property.value(), scada::Variant{1});
  fetcher_->nodes[kProperty].attributes.value = scada::Variant{3};

  scada::Variant value_when_told;
  const auto connection = node.SubscribeNodeSemanticChanged(
      [&](const scada::NodeId&) { value_when_told = property.value(); });
  ReportSemanticChange(kNode);
  Drain();

  EXPECT_EQ(property.value(), scada::Variant{3});
  EXPECT_EQ(value_when_told, scada::Variant{3});
}

TEST_F(NodeRefreshTest, AReferenceChangeBringsTheNewReferencesAndChildren) {
  fetcher_->nodes[kNode].references = {
      {scada::id::HasModellingRule, true, kOther}};
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeAndChildren);
  ASSERT_EQ(node.target(scada::id::HasModellingRule).node_id(), kOther);

  fetcher_->nodes[kNode].references = {
      {scada::id::HasModellingRule, true, kThird}};
  fetcher_->children[kNode].push_back({scada::id::Organizes, true, kNewChild});
  bool child_readable_when_told = false;
  const auto connection =
      node.SubscribeModelChanged([&](const scada::ModelChangeEvent&) {
        const std::vector<NodeRef> children =
            node.targets(scada::id::Organizes);
        child_readable_when_told =
            children.size() == 1 && children[0].fetched();
      });
  ReportReferenceChange(kNode);
  Drain();

  EXPECT_EQ(node.target(scada::id::HasModellingRule).node_id(), kThird);
  EXPECT_TRUE(child_readable_when_told);
}

// The other end of a reference shows it too. It moves with the reference, and
// reading the other end again does not lose it.
TEST_F(NodeRefreshTest, TheInverseReferenceMovesWithTheReference) {
  const NodeRef other = Load(kOther, NodeFetchStatus::NodeOnly);
  const NodeRef third = Load(kThird, NodeFetchStatus::NodeOnly);
  fetcher_->nodes[kNode].references = {
      {scada::id::HasModellingRule, true, kOther}};
  Load(kNode, NodeFetchStatus::NodeOnly);
  ASSERT_THAT(Inverse(other), ElementsAre(kNode));

  Rename(kOther, u"After");
  ReportSemanticChange(kOther);
  Drain();
  EXPECT_EQ(other.display_name(), u"After");
  EXPECT_THAT(Inverse(other), ElementsAre(kNode));

  fetcher_->nodes[kNode].references = {
      {scada::id::HasModellingRule, true, kThird}};
  ReportReferenceChange(kNode);
  Drain();
  EXPECT_THAT(Inverse(other), IsEmpty());
  EXPECT_THAT(Inverse(third), ElementsAre(kNode));
}

TEST_F(NodeRefreshTest, WhatDidNotChangeIsNotReportedAgain) {
  Load(kNode, NodeFetchStatus::NodeAndChildren);
  observer_.ClearEvents();

  ReportSemanticChange(kNode);
  Drain();

  // The server's own report, and no other.
  EXPECT_THAT(observer_.semantic_changed_node_ids, ElementsAre(kNode));
  EXPECT_THAT(observer_.model_change_events, IsEmpty());
  EXPECT_THAT(observer_.state_changed_events, IsEmpty());
}

TEST_F(NodeRefreshTest, ANodeNobodyReadIsNotReadOnAChange) {
  ReportSemanticChange(kNode);
  ReportReferenceChange(kNode);
  Drain();

  EXPECT_THAT(fetcher_->node_reads, IsEmpty());
}

// The first read may have been answered from before the change.
TEST_F(NodeRefreshTest, AChangeDuringTheFirstReadIsNotLost) {
  fetcher_->hold = true;
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  Rename(kNode, u"After");
  ReportSemanticChange(kNode);
  fetcher_->hold = false;
  fetcher_->Release();
  Drain();

  EXPECT_EQ(node.display_name(), u"After");
}

TEST_F(NodeRefreshTest, AFailedReadKeepsTheOldState) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  Rename(kNode, u"After");

  fetcher_->status = scada::StatusCode::Bad_Timeout;
  ReportSemanticChange(kNode);
  Drain();
  EXPECT_TRUE(node.status());
  EXPECT_EQ(node.display_name(), u"Before");

  // A server that is down is asked again once it is back.
  fetcher_->status = scada::StatusCode::Bad_Disconnected;
  ReportSemanticChange(kNode);
  Drain();
  EXPECT_EQ(node.display_name(), u"Before");
  fetcher_->status = scada::StatusCode::Good;
  node_service_.RetryDisconnectedFetches();
  Drain();
  EXPECT_EQ(node.display_name(), u"After");
}

TEST_F(NodeRefreshTest, ANodeDeletedWhileReadAgainStaysDeleted) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  Rename(kNode, u"After");
  fetcher_->hold = true;
  ReportSemanticChange(kNode);
  Drain();
  view_events_->OnModelChanged(
      {kNode, {}, scada::ModelChangeEvent::NodeDeleted});
  observer_.ClearEvents();
  fetcher_->hold = false;
  fetcher_->Release();
  Drain();

  EXPECT_THAT(observer_.state_changed_events, IsEmpty());
  EXPECT_THAT(observer_.semantic_changed_node_ids, IsEmpty());
}

// The connection goes while a change is read, and comes back.
TEST_F(NodeRefreshTest, AReconnectReadsWhatFailedAsTheConnectionWent) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  Rename(kNode, u"After");
  fetcher_->status = scada::StatusCode::Bad_Disconnected;
  ReportSemanticChange(kNode);
  Drain();
  node_service_.OnChannelClosed();
  ASSERT_EQ(node.display_name(), u"Before");

  fetcher_->status = scada::StatusCode::Good;
  node_service_.OnChannelOpened();
  Drain();
  EXPECT_EQ(node.display_name(), u"After");
}

// More folders than may be read at once each gain a child of a server that is
// down. Later changes, of a folder and of another node, still arrive.
TEST_F(NodeRefreshTest, NewChildrenOfAServerThatIsDownDoNotStopRefreshes) {
  std::vector<NodeRef> folders;
  for (unsigned i = 0; i < 40; ++i) {
    const scada::NodeId folder{1000 + i, 7};
    const scada::NodeId child{2000 + i, 7};
    AddNode(folder, u"Before");
    AddNode(child, u"Child");
    fetcher_->down.insert(child);
    folders.push_back(Load(folder, NodeFetchStatus::NodeAndChildren));
    fetcher_->children[folder] = {{scada::id::Organizes, true, child}};
  }
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);

  for (const NodeRef& folder : folders)
    ReportReferenceChange(folder.node_id());
  Drain();
  Rename(kNode, u"After");
  Rename(folders[0].node_id(), u"After");
  ReportSemanticChange(kNode);
  ReportSemanticChange(folders[0].node_id());
  Drain();
  EXPECT_EQ(node.display_name(), u"After");
  EXPECT_EQ(folders[0].display_name(), u"After");

  fetcher_->down.clear();
  node_service_.RetryDisconnectedFetches();
  Drain();
  const std::vector<NodeRef> children =
      folders[0].targets(scada::id::Organizes);
  ASSERT_EQ(children.size(), 1u);
  EXPECT_EQ(children[0].display_name(), u"Child");
}

// The first load of a folder's children waits for a server that is down. The
// folder itself is loaded, and follows its changes meanwhile.
TEST_F(NodeRefreshTest, AFolderWhoseChildrenStillLoadFollowsItsChanges) {
  fetcher_->children[kNode] = {{scada::id::Organizes, true, kNewChild}};
  fetcher_->down.insert(kNewChild);
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeAndChildren);
  ASSERT_TRUE(node.fetched());
  ASSERT_FALSE(node.children_fetched());

  Rename(kNode, u"After");
  ReportSemanticChange(kNode);
  Drain();
  EXPECT_EQ(node.display_name(), u"After");
}

// The owner's read of a property is answered late, after a later read of the
// property itself.
TEST_F(NodeRefreshTest, ASlowerReadDoesNotBringBackAnOlderPropertyValue) {
  Load(kNode, NodeFetchStatus::NodeAndChildren);
  const NodeRef property = node_service_.GetNode(kProperty);

  fetcher_->hold_only = kProperty;
  fetcher_->nodes[kProperty].attributes.value = scada::Variant{2};
  ReportSemanticChange(kNode);
  Drain();
  fetcher_->hold_only = {};
  fetcher_->nodes[kProperty].attributes.value = scada::Variant{3};
  ReportSemanticChange(kProperty);
  Drain();
  ASSERT_EQ(property.value(), scada::Variant{3});

  fetcher_->Release();
  Drain();
  EXPECT_EQ(property.value(), scada::Variant{3});
}

// A sign-out while a refresh waits for a new child.
TEST(NodeRefreshLifetimeTest, ARefreshOutlivingTheServiceDoesNothing) {
  TestExecutor executor;
  const auto fetcher = std::make_shared<EditableNodeFetcher>(executor);
  NiceMock<scada::MockMonitoredItemService> monitored_item_service;
  scada::ViewEvents* view_events = nullptr;
  const scada::NodeId folder{1, 7};
  const scada::NodeId child{2, 7};
  for (const scada::NodeId& id : {folder, child}) {
    fetcher->nodes[id] = {.node_id = id, .attributes = {.browse_name = "Node"}};
  }
  const auto drain = [&] {
    for (int i = 0; i < 1000 && executor.GetTaskCount() != 0; ++i)
      executor.Poll();
  };

  auto node_service = std::make_unique<NodeServiceImpl>(NodeServiceImplContext{
      .executor_ = executor,
      .monitored_item_service_ = monitored_item_service,
      .node_fetcher_ = fetcher,
      .view_events_provider_ = [&](scada::ViewEvents& events) {
        view_events = &events;
        return std::make_unique<IViewEventsSubscription>();
      }});
  node_service->OnChannelOpened();
  node_service->StartFetch(folder, NodeFetchStatus::NodeAndChildren);
  drain();

  fetcher->children[folder] = {{scada::id::Organizes, true, child}};
  view_events->OnModelChanged(
      {folder, {}, scada::ModelChangeEvent::ReferenceAdded});
  fetcher->hold_only = child;
  drain();
  ASSERT_EQ(fetcher->node_reads[child], 1);

  node_service.reset();
  drain();
  fetcher->Release();
  drain();
  EXPECT_EQ(executor.GetTaskCount(), 0u);
  // Nothing of the service is left behind.
  EXPECT_EQ(fetcher.use_count(), 1);
}

// A thousand changes of one node in a row cost two reads: the one running, and
// one more for all that came meanwhile.
TEST_F(NodeRefreshTest, ABurstOnOneNodeSharesOneFurtherRead) {
  const NodeRef node = Load(kNode, NodeFetchStatus::NodeOnly);
  fetcher_->node_reads.clear();
  observer_.ClearEvents();
  fetcher_->hold = true;

  for (int i = 0; i < 1000; ++i) {
    Rename(kNode, u"Name " + std::u16string(1, u'A' + i % 26));
    ReportSemanticChange(kNode);
    if (i == 0)
      Drain();
  }
  Rename(kNode, u"Last");
  fetcher_->hold = false;
  fetcher_->Release();
  Drain();

  EXPECT_EQ(fetcher_->node_reads[kNode], 2);
  EXPECT_EQ(node.display_name(), u"Last");
  // One notification per event, and one per read.
  EXPECT_EQ(observer_.semantic_changed_node_ids.size(), 1002u);
}

// A mass edit of many nodes reads each once, a bounded number at a time, and
// ends with all of them up to date.
TEST_F(NodeRefreshTest, ABurstOnManyNodesIsReadABoundedNumberAtOnce) {
  constexpr unsigned kCount = 1000;
  std::vector<NodeRef> nodes;
  for (unsigned i = 0; i < kCount; ++i) {
    const scada::NodeId id{1000 + i, 7};
    AddNode(id, u"Before");
    nodes.push_back(node_service_.GetNode(id));
  }
  Drain();
  fetcher_->node_reads.clear();
  fetcher_->max_open = 0;
  fetcher_->hold = true;

  // Each is reported twice, as an edit of attributes and references is.
  for (const NodeRef& node : nodes) {
    Rename(node.node_id(), u"After");
    ReportSemanticChange(node.node_id());
    ReportReferenceChange(node.node_id());
  }
  for (unsigned i = 0;
       i < 2 * kCount && nodes.back().display_name() != u"After"; ++i) {
    Drain();
    fetcher_->Release();
  }
  fetcher_->hold = false;
  fetcher_->Release();
  Drain();

  EXPECT_LE(fetcher_->max_open, 16);
  EXPECT_GT(fetcher_->max_open, 1);
  int reads = 0;
  for (const auto& [node_id, count] : fetcher_->node_reads)
    reads += count;
  // The first ones may be running already when their second report comes.
  EXPECT_LE(reads, static_cast<int>(kCount) + 16);
  for (const NodeRef& node : nodes)
    EXPECT_EQ(node.display_name(), u"After");
}

// The slots are given back: a burst that failed does not stop later refreshes.
TEST_F(NodeRefreshTest, FailedReadsDoNotUseUpTheSlots) {
  std::vector<NodeRef> nodes;
  for (unsigned i = 0; i < 40; ++i) {
    const scada::NodeId id{1000 + i, 7};
    AddNode(id, u"Before");
    nodes.push_back(node_service_.GetNode(id));
  }
  Drain();
  fetcher_->status = scada::StatusCode::Bad_Timeout;
  for (const NodeRef& node : nodes)
    ReportSemanticChange(node.node_id());
  Drain();

  fetcher_->status = scada::StatusCode::Good;
  Rename(nodes[0].node_id(), u"After");
  ReportSemanticChange(nodes[0].node_id());
  Drain();
  EXPECT_EQ(nodes[0].display_name(), u"After");
}

}  // namespace
}  // namespace v3
