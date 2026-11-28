#include "common/routing_data_services.h"

#include "base/test/awaitable_test.h"
#include "base/test/test_executor.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

constexpr std::string_view kOpcUa = "http://opcfoundation.org/UA/";
constexpr std::string_view kTs =
    "http://telecontrol.ru/opcua/data_items/DiscreteItemType";
constexpr scada::ConnectionId kSecond = 1;

// One connection's attribute, view and method services. Each answers with
// its own name, so a test can see which connection served an item, and
// records the batches it was sent.
class FakeServer final : public scada::AttributeService,
                         public scada::ViewService,
                         public scada::MethodService {
 public:
  explicit FakeServer(std::string name) : name_{std::move(name)} {}

  scada::services services() {
    return {.attribute_service = this,
            .method_service = this,
            .view_service = this};
  }

  // Makes every call fail as a whole with `status`.
  void FailWith(scada::StatusCode status) { failure_ = status; }

  const std::vector<std::vector<scada::NodeId>>& batches() const {
    return batches_;
  }

  scada::CoStatusOr<std::vector<scada::DataValue>> Read(
      scada::ServiceContext,
      std::vector<scada::ReadValueId> inputs) override {
    std::vector<scada::NodeId> batch;
    std::vector<scada::DataValue> results;
    for (const scada::ReadValueId& input : inputs) {
      batch.push_back(input.node_id);
      results.push_back(scada::MakeReadResult(
          scada::String{name_ + ":" + input.node_id.ToString()}));
    }
    batches_.push_back(std::move(batch));
    if (failure_)
      co_return scada::Status{*failure_};
    co_return results;
  }

  scada::CoStatusOr<std::vector<scada::StatusCode>> Write(
      scada::ServiceContext,
      std::vector<scada::WriteValue> inputs) override {
    std::vector<scada::NodeId> batch;
    for (const scada::WriteValue& input : inputs)
      batch.push_back(input.node_id);
    batches_.push_back(std::move(batch));
    if (failure_)
      co_return scada::Status{*failure_};
    co_return std::vector<scada::StatusCode>(inputs.size(),
                                             scada::StatusCode::Good);
  }

  scada::CoStatusOr<std::vector<scada::BrowseResult>> Browse(
      scada::ServiceContext,
      std::vector<scada::BrowseDescription> inputs) override {
    std::vector<scada::NodeId> batch;
    std::vector<scada::BrowseResult> results;
    for (const scada::BrowseDescription& input : inputs) {
      batch.push_back(input.node_id);
      results.push_back(
          scada::BrowseResult{.references = {{.node_id = input.node_id}}});
    }
    batches_.push_back(std::move(batch));
    co_return results;
  }

  scada::CoStatusOr<std::vector<scada::BrowsePathResult>> TranslateBrowsePaths(
      scada::ServiceContext,
      std::vector<scada::BrowsePath> inputs) override {
    co_return std::vector<scada::BrowsePathResult>(inputs.size());
  }

  scada::CoStatusOr<scada::CallResult> Call(scada::NodeId node_id,
                                            scada::NodeId,
                                            std::vector<scada::Variant>,
                                            scada::ServiceContext) override {
    batches_.push_back({node_id});
    co_return scada::CallResult{};
  }

 private:
  const std::string name_;
  std::optional<scada::StatusCode> failure_;
  std::vector<std::vector<scada::NodeId>> batches_;
};

class RoutingDataServicesTest : public testing::Test {
 protected:
  RoutingDataServicesTest() {
    second_ts_ = table_->GetOrAdd(kSecond, kTs);
    routing_.AddConnection(scada::kPrimaryConnection, primary_.services());
  }

  scada::String ValueOf(const scada::DataValue& value) {
    return value.value.get_or(scada::String{});
  }

  TestExecutor executor_;
  std::shared_ptr<scada::ConnectionNamespaceTable> table_ =
      std::make_shared<scada::ConnectionNamespaceTable>(
          std::vector<std::string>{std::string{kOpcUa}, std::string{kTs}});
  scada::NamespaceIndex second_ts_ = 0;
  FakeServer primary_{"A"};
  FakeServer second_{"B"};
  RoutingDataServices routing_{executor_, table_};
};

TEST_F(RoutingDataServicesTest, WithOneConnectionABatchGoesWhole) {
  const auto values = WaitAwaitable(
      executor_,
      routing_.Read({}, {{.node_id = {1379u, 1}}, {.node_id = {2258u, 0}}}));
  ASSERT_TRUE(values.ok());
  ASSERT_EQ(values->size(), 2u);
  EXPECT_EQ(ValueOf((*values)[0]), "A:ns=1;i=1379");
  ASSERT_EQ(primary_.batches().size(), 1u);
  EXPECT_EQ(primary_.batches()[0].size(), 2u);
}

TEST_F(RoutingDataServicesTest, WithOneConnectionAFailureIsReturnedAsItIs) {
  primary_.FailWith(scada::StatusCode::Bad_Timeout);
  const auto values =
      WaitAwaitable(executor_, routing_.Read({}, {{.node_id = {1u, 1}}}));
  ASSERT_FALSE(values.ok());
  EXPECT_EQ(values.status().code(), scada::StatusCode::Bad_Timeout);
}

TEST_F(RoutingDataServicesTest, ABatchIsSplitByOwnerAndKeepsItsOrder) {
  routing_.AddConnection(kSecond, second_.services());
  const auto values = WaitAwaitable(
      executor_, routing_.Read({}, {{.node_id = {1u, second_ts_}},
                                    {.node_id = {1379u, 1}},
                                    {.node_id = {2u, second_ts_}}}));
  ASSERT_TRUE(values.ok());
  ASSERT_EQ(values->size(), 3u);
  EXPECT_EQ(ValueOf((*values)[0]),
            "B:" + (scada::NodeId{1u, second_ts_}.ToString()));
  EXPECT_EQ(ValueOf((*values)[1]), "A:ns=1;i=1379");
  EXPECT_EQ(ValueOf((*values)[2]),
            "B:" + (scada::NodeId{2u, second_ts_}.ToString()));
  ASSERT_EQ(second_.batches().size(), 1u);
  EXPECT_EQ(second_.batches()[0].size(), 2u);
  ASSERT_EQ(primary_.batches().size(), 1u);
  EXPECT_EQ(primary_.batches()[0].size(), 1u);
}

TEST_F(RoutingDataServicesTest, TheSameUriOnTwoServersReachesEachServer) {
  // TS.1379 on the primary and the second server's TS 1379 are two nodes.
  routing_.AddConnection(kSecond, second_.services());
  const auto values = WaitAwaitable(
      executor_, routing_.Read({}, {{.node_id = {1379u, 1}},
                                    {.node_id = {1379u, second_ts_}}}));
  ASSERT_TRUE(values.ok());
  EXPECT_TRUE(ValueOf((*values)[0]).starts_with("A:"));
  EXPECT_TRUE(ValueOf((*values)[1]).starts_with("B:"));
}

TEST_F(RoutingDataServicesTest, AnUnregisteredOwnerFailsOnlyItsItems) {
  const auto values = WaitAwaitable(
      executor_, routing_.Read({}, {{.node_id = {1379u, 1}},
                                    {.node_id = {1u, second_ts_}}}));
  ASSERT_TRUE(values.ok());
  EXPECT_EQ(ValueOf((*values)[0]), "A:ns=1;i=1379");
  EXPECT_EQ((*values)[1].status_code, scada::StatusCode::Bad_Disconnected);
}

TEST_F(RoutingDataServicesTest, OnlyAnUnregisteredOwnerFailsTheCall) {
  const auto statuses = WaitAwaitable(
      executor_, routing_.Write({}, {{.node_id = {1u, second_ts_}}}));
  ASSERT_FALSE(statuses.ok());
  EXPECT_EQ(statuses.status().code(), scada::StatusCode::Bad_Disconnected);
}

TEST_F(RoutingDataServicesTest, AConnectionsFailureFailsOnlyItsPart) {
  routing_.AddConnection(kSecond, second_.services());
  second_.FailWith(scada::StatusCode::Bad_Timeout);
  const auto statuses = WaitAwaitable(
      executor_, routing_.Write({}, {{.node_id = {1u, second_ts_}},
                                     {.node_id = {1379u, 1}}}));
  ASSERT_TRUE(statuses.ok());
  EXPECT_EQ((*statuses)[0], scada::StatusCode::Bad_Timeout);
  EXPECT_EQ((*statuses)[1], scada::StatusCode::Good);
}

TEST_F(RoutingDataServicesTest, TheSharedAndUnownedNamespacesGoToThePrimary) {
  routing_.AddConnection(kSecond, second_.services());
  const auto results = WaitAwaitable(
      executor_,
      routing_.Browse({}, {{.node_id = {85u, 0}}, {.node_id = {7u, 900}}}));
  ASSERT_TRUE(results.ok());
  EXPECT_TRUE(second_.batches().empty());
  ASSERT_EQ(primary_.batches().size(), 1u);
  EXPECT_EQ(primary_.batches()[0].size(), 2u);
}

TEST_F(RoutingDataServicesTest, ACallGoesToTheNodesOwner) {
  routing_.AddConnection(kSecond, second_.services());
  const auto result = WaitAwaitable(
      executor_, routing_.Call({5u, second_ts_}, {6u, second_ts_}, {}, {}));
  ASSERT_TRUE(result.ok());
  EXPECT_TRUE(primary_.batches().empty());
  EXPECT_EQ(second_.batches().size(), 1u);
}

TEST_F(RoutingDataServicesTest, RemovingAConnectionDisconnectsItsNodes) {
  routing_.AddConnection(kSecond, second_.services());
  routing_.RemoveConnection(kSecond);
  const auto result = WaitAwaitable(
      executor_, routing_.Call({5u, second_ts_}, {6u, second_ts_}, {}, {}));
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.status().code(), scada::StatusCode::Bad_Disconnected);
}

TEST_F(RoutingDataServicesTest, AsServicesHandsOutThePrimarysSession) {
  const scada::services services = routing_.as_services();
  EXPECT_EQ(services.attribute_service, &routing_);
  EXPECT_EQ(services.session_service, nullptr);  // the fake has none
}

}  // namespace
