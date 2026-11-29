#include "common/master_data_services.h"

#include "base/async_completion.h"
#include "base/test/awaitable_test.h"
#include "base/test/test_executor.h"
#include "common/data_services_util.h"
#include "scada/attribute_service_mock.h"
#include "scada/co_result.h"
#include "scada/node_management_service_mock.h"
#include "scada/session_service_mock.h"
#include "scada/test/status_matchers.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <vector>

namespace {

using namespace std::chrono_literals;
using testing::_;
using testing::StrictMock;

class TestCoroutineDataServices final : public scada::SessionService,
                                        public scada::AttributeService,
                                        public scada::ViewService,
                                        public scada::MethodService,
                                        public scada::HistoryService,
                                        public scada::NodeManagementService {
 public:
  Awaitable<void> Connect(scada::SessionConnectParams params) override {
    ++connect_count;
    last_host = std::move(params.host);
    co_return;
  }

  Awaitable<void> Reconnect() override {
    ++reconnect_count;
    co_return;
  }

  Awaitable<void> Disconnect() override {
    ++disconnect_count;
    co_return;
  }

  bool IsConnected(scada::Duration* ping_delay = nullptr) const override {
    if (ping_delay)
      *ping_delay = scada::Duration::zero();
    return connected;
  }

  scada::NodeId GetUserId() const override { return user_id; }

  std::uint32_t GetAccessRights() const override {
    return scada::AccessRightBit(scada::AccessRight::kConfigure);
  }

  std::string GetHostName() const override { return host_name; }

  bool IsScada() const override { return is_scada; }

  boost::signals2::scoped_connection SubscribeSessionStateChanged(
      const SessionStateChangedCallback& callback) override {
    ++session_subscription_count;
    return session_state_changed.connect(callback);
  }

  scada::SessionDebugger* GetSessionDebugger() override { return nullptr; }

  scada::CoStatusOr<std::vector<scada::DataValue>> Read(
      scada::ServiceContext context,
      std::vector<scada::ReadValueId> inputs) override {
    ++read_count;
    last_read_context = std::move(context);
    last_read_inputs = std::move(inputs);
    co_return std::vector<scada::DataValue>{read_value};
  }

  scada::CoStatusOr<std::vector<scada::StatusCode>> Write(
      scada::ServiceContext /*context*/,
      std::vector<scada::WriteValue> inputs) override {
    ++write_count;
    co_return std::vector<scada::StatusCode>(inputs.size(),
                                             scada::StatusCode::Good);
  }

  scada::CoStatusOr<std::vector<scada::BrowseResult>> Browse(
      scada::ServiceContext /*context*/,
      std::vector<scada::BrowseDescription> inputs) override {
    ++browse_count;
    last_browse_inputs = std::move(inputs);
    co_return std::vector<scada::BrowseResult>{
        {.references = {browse_reference}}};
  }

  scada::CoStatusOr<std::vector<scada::BrowsePathResult>> TranslateBrowsePaths(
      scada::ServiceContext context,
      std::vector<scada::BrowsePath> inputs) override {
    ++translate_count;
    co_return std::vector<scada::BrowsePathResult>(inputs.size());
  }

  scada::CoStatusOr<scada::CallResult> Call(
      scada::NodeId node_id,
      scada::NodeId method_id,
      std::vector<scada::Variant> /*arguments*/,
      scada::ServiceContext context) override {
    ++call_count;
    last_call_node_id = std::move(node_id);
    last_call_method_id = std::move(method_id);
    last_call_user_id = context.user_id();
    co_return scada::CallResult{};
  }

  scada::CoStatusOr<scada::HistoryReadRawResult> HistoryReadRaw(
      scada::ServiceContext context,
      scada::HistoryReadRawDetails details) override {
    ++history_raw_count;
    last_history_raw_details = std::move(details);
    co_return scada::HistoryReadRawResult{.values = {read_value}};
  }

  scada::CoStatusOr<scada::HistoryReadEventsResult> HistoryReadEvents(
      scada::ServiceContext /*context*/,
      scada::NodeId node_id,
      scada::Time /*from*/,
      scada::Time /*to*/,
      scada::EventFilter /*filter*/) override {
    ++history_events_count;
    last_history_events_node_id = std::move(node_id);
    co_return scada::HistoryReadEventsResult{};
  }

  scada::CoStatusOr<std::vector<scada::AddNodesResult>> AddNodes(
      scada::ServiceContext /*context*/,
      std::vector<scada::AddNodesItem> inputs) override {
    ++add_nodes_count;
    last_add_nodes_inputs = std::move(inputs);
    co_return std::vector<scada::AddNodesResult>{
        {.added_node_id = scada::NodeId{700, 7}}};
  }

  scada::CoStatusOr<std::vector<scada::StatusCode>> DeleteNodes(
      scada::ServiceContext /*context*/,
      std::vector<scada::DeleteNodesItem> inputs) override {
    ++delete_nodes_count;
    co_return std::vector<scada::StatusCode>(inputs.size(),
                                             scada::StatusCode::Good);
  }

  scada::CoStatusOr<std::vector<scada::StatusCode>> AddReferences(
      scada::ServiceContext /*context*/,
      std::vector<scada::AddReferencesItem> inputs) override {
    ++add_references_count;
    co_return std::vector<scada::StatusCode>(inputs.size(),
                                             scada::StatusCode::Good);
  }

  scada::CoStatusOr<std::vector<scada::StatusCode>> DeleteReferences(
      scada::ServiceContext /*context*/,
      std::vector<scada::DeleteReferencesItem> inputs) override {
    ++delete_references_count;
    co_return std::vector<scada::StatusCode>(inputs.size(),
                                             scada::StatusCode::Good);
  }

  bool connected = true;
  bool is_scada = true;
  std::string host_name = "direct-host";
  scada::NodeId user_id{55, 5};
  scada::DataValue read_value;
  scada::ReferenceDescription browse_reference{.node_id = scada::NodeId{900}};
  boost::signals2::signal<void(bool, const scada::Status&)>
      session_state_changed;

  int connect_count = 0;
  int reconnect_count = 0;
  int disconnect_count = 0;
  int session_subscription_count = 0;
  int read_count = 0;
  int write_count = 0;
  int browse_count = 0;
  int translate_count = 0;
  int call_count = 0;
  int history_raw_count = 0;
  int history_events_count = 0;
  int add_nodes_count = 0;
  int delete_nodes_count = 0;
  int add_references_count = 0;
  int delete_references_count = 0;

  std::string last_host;
  scada::ServiceContext last_read_context;
  std::vector<scada::ReadValueId> last_read_inputs;
  std::vector<scada::BrowseDescription> last_browse_inputs;
  scada::NodeId last_call_node_id;
  scada::NodeId last_call_method_id;
  scada::NodeId last_call_user_id;
  scada::HistoryReadRawDetails last_history_raw_details;
  scada::NodeId last_history_events_node_id;
  std::vector<scada::AddNodesItem> last_add_nodes_inputs;
};

TEST(DataServicesUtilTest, HasServicesDetectsServiceSlots) {
  EXPECT_FALSE(scada::data_services::HasServices(DataServices{}));

  StrictMock<scada::MockAttributeService> attribute_service;
  DataServices callback_services;
  callback_services.attribute_service_ =
      std::shared_ptr<scada::AttributeService>{&attribute_service,
                                               [](scada::AttributeService*) {}};
  EXPECT_TRUE(scada::data_services::HasServices(callback_services));

  DataServices coroutine_services;
  coroutine_services.method_service_ =
      std::make_shared<TestCoroutineDataServices>();
  EXPECT_TRUE(scada::data_services::HasServices(coroutine_services));
}

TEST(DataServicesUtilTest, FromUnownedServicesAliasesSlots) {
  StrictMock<scada::MockAttributeService> attribute_service;
  StrictMock<scada::MockSessionService> session_service;

  auto data_services = scada::data_services::FromUnownedServices(
      scada::services{.attribute_service = &attribute_service,
                      .session_service = &session_service});

  EXPECT_TRUE(scada::data_services::HasServices(data_services));
  EXPECT_EQ(data_services.attribute_service_.get(), &attribute_service);
  EXPECT_EQ(data_services.session_service_.get(), &session_service);
}

TEST(DataServicesUtilTest, UnownedAliasesServiceWithoutOwningIt) {
  StrictMock<scada::MockAttributeService> attribute_service;

  auto service = scada::data_services::Unowned(attribute_service);

  EXPECT_EQ(service.get(), &attribute_service);
  EXPECT_FALSE(service.owner_before(std::shared_ptr<void>{}));
  EXPECT_FALSE(std::shared_ptr<void>{}.owner_before(service));
}

TEST(MasterDataServicesTest, ReadDispatchesThroughCoroutineService) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto attribute_service =
      std::make_shared<StrictMock<scada::MockAttributeService>>();

  DataServices data_services;
  data_services.attribute_service_ = attribute_service;
  services.SetServices(std::move(data_services));

  EXPECT_CALL(*attribute_service, Read(_, _))
      .WillOnce([](scada::ServiceContext, std::vector<scada::ReadValueId>)
                    -> scada::CoStatusOr<std::vector<scada::DataValue>> {
        co_return std::vector<scada::DataValue>{scada::DataValue{}};
      });

  auto result = WaitAwaitable(
      executor, services.Read({}, std::vector<scada::ReadValueId>{}));

  ASSERT_THAT(result, scada::test::IsOkAndHolds(testing::SizeIs(1)));
}

TEST(MasterDataServicesTest, CoroutineNodeManagementForwardsDelayedCompletion) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto node_management_service =
      std::make_shared<StrictMock<scada::MockNodeManagementService>>();

  DataServices data_services;
  data_services.node_management_service_ = node_management_service;
  services.SetServices(std::move(data_services));

  scada::base::AsyncCompletion pending_add_nodes{executor};
  EXPECT_CALL(*node_management_service, AddNodes(_, _))
      .WillOnce([&](scada::ServiceContext, std::vector<scada::AddNodesItem>)
                    -> Awaitable<
                        scada::StatusOr<std::vector<scada::AddNodesResult>>> {
        co_await pending_add_nodes.Wait();
        co_return std::vector{
            scada::AddNodesResult{.added_node_id = scada::NodeId{1}}};
      });

  auto result = StartAwaitable(
      executor, static_cast<scada::NodeManagementService&>(services).AddNodes(
                    scada::ServiceContext{},
                    {scada::AddNodesItem{.requested_id = scada::NodeId{1}}}));
  Drain(executor);

  EXPECT_FALSE(result->done);
  EXPECT_FALSE(pending_add_nodes.completed());
  pending_add_nodes.Complete();

  ASSERT_OK_AND_ASSIGN(auto results, WaitResult(executor, result));
  ASSERT_EQ(results.size(), 1u);
  EXPECT_EQ(results[0].added_node_id, scada::NodeId{1});
}

TEST(MasterDataServicesTest, SessionConnectUsesCoroutineAdapter) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto session_service =
      std::make_shared<StrictMock<scada::MockSessionService>>();

  DataServices data_services;
  data_services.session_service_ = session_service;
  EXPECT_CALL(*session_service, SubscribeSessionStateChanged(_));
  services.SetServices(std::move(data_services));

  scada::base::AsyncCompletion pending_connect{executor};
  EXPECT_CALL(*session_service, ConnectStatus(_))
      .WillOnce([&](scada::SessionConnectParams) -> scada::CoStatus {
        co_await pending_connect.Wait();
        co_return scada::StatusCode::Good;
      });

  auto result = StartAwaitable(executor, services.Connect({}));
  Drain(executor);

  EXPECT_FALSE(result->done);

  pending_connect.Complete();
  WaitResult(executor, result);
}

TEST(MasterDataServicesTest, CoroutineSessionFacadeDelegatesConnect) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto session_service =
      std::make_shared<StrictMock<scada::MockSessionService>>();

  DataServices data_services;
  data_services.session_service_ = session_service;
  EXPECT_CALL(*session_service, SubscribeSessionStateChanged(_));
  services.SetServices(std::move(data_services));

  scada::base::AsyncCompletion pending_connect{executor};
  EXPECT_CALL(*session_service, ConnectStatus(_))
      .WillOnce([&](scada::SessionConnectParams params) -> scada::CoStatus {
        EXPECT_EQ(params.host, "node-host");
        co_await pending_connect.Wait();
        co_return scada::StatusCode::Good;
      });

  auto result =
      StartAwaitable(executor, services.Connect({.host = "node-host"}));
  Drain(executor);

  EXPECT_FALSE(result->done);

  pending_connect.Complete();
  WaitResult(executor, result);
}

TEST(MasterDataServicesTest, CoroutineSessionFacadeDelegatesSessionState) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto session_service =
      std::make_shared<StrictMock<scada::MockSessionService>>();

  DataServices data_services;
  data_services.session_service_ = session_service;
  EXPECT_CALL(*session_service, SubscribeSessionStateChanged(_));
  services.SetServices(std::move(data_services));

  auto& coroutine_session = services;
  scada::Duration ping_delay;

  EXPECT_CALL(*session_service, IsConnected(&ping_delay))
      .WillOnce(testing::Return(true));
  EXPECT_CALL(*session_service, GetAccessRights())
      .WillOnce(testing::Return(
          scada::AccessRightBit(scada::AccessRight::kConfigure)));
  EXPECT_CALL(*session_service, GetUserId())
      .WillOnce(testing::Return(scada::NodeId{1, 2}));
  EXPECT_CALL(*session_service, GetHostName())
      .WillOnce(testing::Return("master-host"));
  EXPECT_CALL(*session_service, IsScada()).WillOnce(testing::Return(true));
  EXPECT_CALL(*session_service, GetSessionDebugger())
      .WillOnce(testing::Return(nullptr));

  EXPECT_TRUE(coroutine_session.IsConnected(&ping_delay));
  EXPECT_TRUE(coroutine_session.HasAccessRight(scada::AccessRight::kConfigure));
  EXPECT_EQ(coroutine_session.GetUserId(), (scada::NodeId{1, 2}));
  EXPECT_EQ(coroutine_session.GetHostName(), "master-host");
  EXPECT_TRUE(coroutine_session.IsScada());
  EXPECT_EQ(coroutine_session.GetSessionDebugger(), nullptr);
}

// A dropped session makes every value it delivered stale, so the items say
// so rather than keep showing the last good value until it reconnects. A
// client watching several servers relies on this to tell which values are
// still live.
TEST(MasterDataServicesTest, ALostSessionMarksItsValuesDisconnected) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto session_service =
      std::make_shared<testing::NiceMock<scada::MockSessionService>>();
  scada::SessionService::SessionStateChangedCallback session_state_changed;
  EXPECT_CALL(*session_service, SubscribeSessionStateChanged(_))
      .WillOnce(testing::DoAll(testing::SaveArg<0>(&session_state_changed),
                               testing::Return(testing::ByMove(
                                   boost::signals2::scoped_connection{}))));
  DataServices data_services;
  data_services.session_service_ = session_service;
  services.SetServices(std::move(data_services));
  ASSERT_TRUE(session_state_changed);

  scada::LegacyMonitoredItemAdapter adapter{executor, services};
  std::shared_ptr<scada::MonitoredItem> item = adapter.CreateMonitoredItem(
      scada::ReadValueId{.node_id = scada::NodeId{1, 2},
                         .attribute_id = scada::AttributeId::Value},
      {});
  ASSERT_TRUE(item);
  std::vector<scada::StatusCode> statuses;
  item->Subscribe(scada::DataChangeHandler{[&](const scada::DataValue& value) {
    statuses.push_back(value.status_code);
  }});
  executor.Poll();
  statuses.clear();

  session_state_changed(false, scada::StatusCode::Bad_Disconnected);
  executor.Poll();

  EXPECT_THAT(statuses,
              testing::Contains(scada::StatusCode::Uncertain_Disconnected));
}

TEST(MasterDataServicesTest, DataServicesCoroutineSlotsDriveAggregateApis) {
  TestExecutor executor;
  MasterDataServices services{executor};
  auto direct_services = std::make_shared<TestCoroutineDataServices>();

  DataServices data_services;
  data_services.session_service_ = direct_services;
  data_services.attribute_service_ = direct_services;
  data_services.view_service_ = direct_services;
  data_services.method_service_ = direct_services;
  data_services.history_service_ = direct_services;
  data_services.node_management_service_ = direct_services;
  services.SetServices(std::move(data_services));

  EXPECT_EQ(direct_services->session_subscription_count, 1);
  EXPECT_TRUE(services.IsConnected());
  EXPECT_TRUE(services.HasAccessRight(scada::AccessRight::kConfigure));
  EXPECT_EQ(services.GetUserId(), (scada::NodeId{55, 5}));
  EXPECT_EQ(services.GetHostName(), "direct-host");
  EXPECT_TRUE(services.IsScada());

  WaitAwaitable(executor, services.Connect({.host = "direct-connect"}));
  EXPECT_EQ(direct_services->connect_count, 1);
  EXPECT_EQ(direct_services->last_host, "direct-connect");

  const std::vector<scada::ReadValueId> read_inputs{
      {.node_id = scada::NodeId{100}}};
  auto read_result = WaitAwaitable(executor, services.Read({}, read_inputs));

  ASSERT_THAT(read_result, scada::test::IsOkAndHolds(testing::ElementsAre(
                               direct_services->read_value)));
  EXPECT_EQ(direct_services->read_count, 1);
  EXPECT_EQ(direct_services->last_read_inputs, read_inputs);

  auto write_result = WaitAwaitable(
      executor, services.Write({}, std::vector<scada::WriteValue>{}));

  ASSERT_THAT(write_result, scada::test::IsOkAndHolds(testing::IsEmpty()));
  EXPECT_EQ(direct_services->write_count, 1);

  auto browse_result = WaitAwaitable(
      executor, services.Browse({}, {{.node_id = scada::NodeId{106}}}));

  ASSERT_THAT(browse_result, scada::test::IsOkAndHolds(testing::SizeIs(1)));
  ASSERT_EQ((*browse_result).size(), 1u);
  ASSERT_EQ((*browse_result)[0].references.size(), 1u);
  EXPECT_EQ((*browse_result)[0].references[0].node_id, (scada::NodeId{900}));
  EXPECT_EQ(direct_services->browse_count, 1);
  ASSERT_EQ(direct_services->last_browse_inputs.size(), 1u);
  EXPECT_EQ(direct_services->last_browse_inputs[0].node_id,
            (scada::NodeId{106}));

  auto translate_result = WaitAwaitable(
      executor, services.TranslateBrowsePaths(scada::ServiceContext{},
                                              {scada::BrowsePath{}}));

  ASSERT_THAT(translate_result, scada::test::IsOkAndHolds(testing::SizeIs(1)));
  EXPECT_EQ(direct_services->translate_count, 1);

  auto add_nodes_result = WaitAwaitable(
      executor, services.AddNodes(scada::ServiceContext{},
                                  {{.requested_id = scada::NodeId{101}}}));

  ASSERT_THAT(add_nodes_result, scada::test::IsOkAndHolds(testing::SizeIs(1)));
  EXPECT_EQ((*add_nodes_result)[0].added_node_id, (scada::NodeId{700, 7}));
  EXPECT_EQ(direct_services->add_nodes_count, 1);
  ASSERT_EQ(direct_services->last_add_nodes_inputs.size(), 1u);
  EXPECT_EQ(direct_services->last_add_nodes_inputs[0].requested_id,
            (scada::NodeId{101}));

  auto delete_nodes_result =
      WaitAwaitable(executor, services.DeleteNodes(scada::ServiceContext{},
                                                   {scada::DeleteNodesItem{}}));

  ASSERT_THAT(delete_nodes_result,
              scada::test::IsOkAndHolds(testing::SizeIs(1)));
  EXPECT_EQ(direct_services->delete_nodes_count, 1);

  auto add_references_result = WaitAwaitable(
      executor, services.AddReferences(scada::ServiceContext{},
                                       {scada::AddReferencesItem{}}));

  ASSERT_THAT(add_references_result,
              scada::test::IsOkAndHolds(testing::SizeIs(1)));
  EXPECT_EQ(direct_services->add_references_count, 1);

  auto delete_references_result = WaitAwaitable(
      executor, services.DeleteReferences(scada::ServiceContext{},
                                          {scada::DeleteReferencesItem{}}));

  ASSERT_THAT(delete_references_result,
              scada::test::IsOkAndHolds(testing::SizeIs(1)));
  EXPECT_EQ(direct_services->delete_references_count, 1);

  auto call_status = WaitAwaitable(
      executor,
      services.Call(scada::NodeId{102}, scada::NodeId{103}, {},
                    scada::ServiceContext{}.with_user_id(scada::NodeId{104})));

  EXPECT_TRUE(call_status.ok());
  EXPECT_EQ(direct_services->call_count, 1);
  EXPECT_EQ(direct_services->last_call_node_id, (scada::NodeId{102}));
  EXPECT_EQ(direct_services->last_call_method_id, (scada::NodeId{103}));
  EXPECT_EQ(direct_services->last_call_user_id, (scada::NodeId{104}));

  const scada::HistoryReadRawDetails history_details{
      .node_id = scada::NodeId{105}, .max_count = 3};
  auto history_result = WaitAwaitable(
      executor,
      services.HistoryReadRaw(scada::ServiceContext{}, history_details));
  ASSERT_TRUE(history_result.ok()) << history_result.status();
  ASSERT_EQ(history_result->values.size(), 1u);
  EXPECT_EQ(history_result->values[0], direct_services->read_value);
  EXPECT_EQ(direct_services->history_raw_count, 1);
  EXPECT_EQ(direct_services->last_history_raw_details.node_id,
            history_details.node_id);
  EXPECT_EQ(direct_services->last_history_raw_details.max_count,
            history_details.max_count);

  auto history_events_result = WaitAwaitable(
      executor, services.HistoryReadEvents(
                    scada::ServiceContext{}, scada::NodeId{107}, scada::Time{},
                    scada::Time{}, scada::EventFilter{}));
  EXPECT_TRUE(history_events_result.ok()) << history_events_result.status();
  EXPECT_EQ(direct_services->history_events_count, 1);
  EXPECT_EQ(direct_services->last_history_events_node_id, (scada::NodeId{107}));

  ASSERT_OK_AND_ASSIGN(
      auto browse_results,
      WaitAwaitable(executor, static_cast<scada::ViewService&>(services).Browse(
                                  {}, {{.node_id = scada::NodeId{108}}})));
  ASSERT_EQ(browse_results.size(), 1u);
  ASSERT_EQ(browse_results[0].references.size(), 1u);
  EXPECT_EQ(browse_results[0].references[0].node_id, (scada::NodeId{900}));
  EXPECT_EQ(direct_services->browse_count, 2);
  ASSERT_EQ(direct_services->last_browse_inputs.size(), 1u);
  EXPECT_EQ(direct_services->last_browse_inputs[0].node_id,
            (scada::NodeId{108}));
}

// The connection's namespace lookup reaches through, for references stored by
// namespace URI (docs/product/foreign-node-references.md).
TEST(MasterDataServicesTest, NamespaceIndexForUriForwardsToTheConnection) {
  TestExecutor executor;
  MasterDataServices services{executor};
  EXPECT_EQ(services.NamespaceIndexForUri("urn:plant"), std::nullopt);

  DataServices data_services;
  data_services.namespace_index_for_uri_ =
      [](std::string_view uri) -> std::optional<scada::NamespaceIndex> {
    if (uri == "urn:plant")
      return scada::NamespaceIndex{200};
    return std::nullopt;
  };
  services.SetServices(std::move(data_services));

  EXPECT_EQ(services.NamespaceIndexForUri("urn:plant"),
            std::optional<scada::NamespaceIndex>{200});
  EXPECT_EQ(services.NamespaceIndexForUri("urn:other"), std::nullopt);

  // A backend that does not remap leaves the lookup empty.
  services.SetServices(DataServices{});
  EXPECT_EQ(services.NamespaceIndexForUri("urn:plant"), std::nullopt);
}

// The reverse lookup, used to write a reference in the "nsu=" form.
TEST(MasterDataServicesTest, NamespaceUriForIndexForwardsToTheConnection) {
  TestExecutor executor;
  MasterDataServices services{executor};
  EXPECT_EQ(services.NamespaceUriForIndex(200), std::nullopt);

  DataServices data_services;
  data_services.namespace_uri_for_index_ =
      [](scada::NamespaceIndex index) -> std::optional<std::string> {
    if (index == 200)
      return "urn:plant";
    return std::nullopt;
  };
  services.SetServices(std::move(data_services));

  EXPECT_EQ(services.NamespaceUriForIndex(200),
            std::optional<std::string>{"urn:plant"});
  EXPECT_EQ(services.NamespaceUriForIndex(201), std::nullopt);

  services.SetServices(DataServices{});
  EXPECT_EQ(services.NamespaceUriForIndex(200), std::nullopt);
}

}  // namespace
