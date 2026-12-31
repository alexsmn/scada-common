#include "timed_data/timed_data.h"
#include "address_space/test/test_scada_node_states.h"
#include "base/async_completion.h"
#include "base/test/awaitable_test.h"
#include "base/test/test_executor.h"
#include "common/aliases_mock.h"
#include "common/formula_util.h"
#include "common/history_util.h"
#include "common/variable_handle.h"
#include "events/node_event_provider_mock.h"
#include "model/data_items_node_ids.h"
#include "model/namespaces.h"
#include "model/node_id_util.h"
#include "node_service/node_service_mock.h"
#include "node_service/static/static_node_service.h"
#include "node_service/test/fake_node_service.h"
#include "scada/attribute_service_mock.h"
#include "scada/history_service.h"
#include "scada/history_service_mock.h"
#include "scada/method_service_mock.h"
#include "scada/monitored_item_service_mock.h"
#include "timed_data/timed_data_property.h"
#include "timed_data/timed_data_service_factory.h"
#include "timed_data/timed_data_service_impl.h"
#include "timed_data/timed_data_spec.h"

#include <gmock/gmock.h>

#include "base/debug_util.h"
#include "scada/co_result.h"

using namespace testing;

namespace {

template <typename T>
std::shared_ptr<T> UnownedService(T& service) {
  return std::shared_ptr<T>{&service, [](T*) {}};
}

DataServices MakeTimedDataServices(scada::HistoryService& history_service) {
  return {.history_service_ = UnownedService(history_service)};
}

class TestHistoryService final : public scada::HistoryService {
 public:
  scada::CoStatusOr<scada::HistoryReadRawResult> HistoryReadRaw(
      scada::ServiceContext context,
      scada::HistoryReadRawDetails details) override {
    ++raw_read_count;
    last_raw_details = std::move(details);
    co_return raw_result;
  }

  scada::CoStatusOr<scada::HistoryReadEventsResult> HistoryReadEvents(
      scada::ServiceContext /*context*/,
      scada::NodeId node_id,
      scada::Time from,
      scada::Time to,
      scada::EventFilter filter) override {
    co_return scada::StatusCode::Bad;
  }

  int raw_read_count = 0;
  scada::HistoryReadRawDetails last_raw_details;
  scada::HistoryReadRawResult raw_result{
      .values = {},
  };
};

}  // namespace

class TimedDataTest : public Test {
 public:
  TimedDataTest();

 protected:
  TestExecutor executor_;

  StrictMock<MockAliasResolver> alias_resolver_;
  StrictMock<scada::MockAttributeService> attribute_service_;
  StrictMock<scada::MockMethodService> method_service_;
  NiceMock<scada::MockMonitoredItemService> monitored_item_service_;
  StrictMock<scada::MockHistoryService> history_service_;
  NiceMock<MockNodeEventProvider> node_event_provider_;

  // `monitored_item_executor` drives the `LegacyMonitoredItemAdapter` that
  // backs `monitored_item::subscribe`; without it node subscriptions throw
  // `bad executor`. Value delivery is asynchronous: pump with
  // `Drain(executor_)` after connecting a spec.
  StaticNodeService node_service_{
      {.monitored_item_service = &monitored_item_service_,
       .monitored_item_executor = executor_}};

  TimedDataServiceImpl service_{
      {.executor_ = executor_,
       .alias_resolver_ = alias_resolver_.AsStdFunction(),
       .node_service_ = node_service_,
       .data_services_ = MakeTimedDataServices(history_service_),
       .node_event_provider_ = node_event_provider_,
       .namespace_index_for_uri_ = PlantNamespaceIndex}};

  const std::shared_ptr<scada::VariableHandle> node_value_variable_ =
      std::make_shared<scada::VariableHandle>();

  StrictMock<MockFunction<void(const PropertySet& properties)>>
      property_change_handler_;

  inline static const scada::NodeId kDataItemId{1, scada::NamespaceIndexes::TS};

  // A third-party server's node, in the fresh index the connection gave its
  // namespace (docs/product/foreign-node-references.md).
  static constexpr scada::NamespaceIndex kPlantNamespaceIndex = 200;
  inline static const scada::NodeId kPlantNodeId{
      std::string{"Plant.Temperature"}, kPlantNamespaceIndex};

  static std::optional<scada::NamespaceIndex> PlantNamespaceIndex(
      std::string_view uri) {
    if (uri == "urn:plant")
      return kPlantNamespaceIndex;
    return std::nullopt;
  }

  const std::shared_ptr<scada::VariableHandle> plant_value_variable_ =
      std::make_shared<scada::VariableHandle>();
  inline static const std::string_view kDataItemAlias = "Alias";

  inline static const scada::NodeId kTsFormatId{
      1, scada::NamespaceIndexes::TS_FORMAT};
  inline static const scada::LocalizedText kFormatCloseLabel = u"Active";
};

TimedDataTest::TimedDataTest() {
  node_service_.AddAll(GetScadaNodeStates());

  node_service_.Add(
      {.node_id = kTsFormatId,
       .type_definition_id = scada::data_items::id::TsFormatType,
       .properties = {{scada::data_items::id::TsFormatType_CloseLabel,
                       kFormatCloseLabel}}});

  node_service_.Add(
      {.node_id = kDataItemId,
       .node_class = scada::NodeClass::Variable,
       .type_definition_id = scada::data_items::id::DiscreteItemType,
       .properties = {{scada::data_items::id::DataItemType_Alias,
                       scada::String{kDataItemAlias}}},
       .references = {{.reference_type_id = scada::data_items::id::HasTsFormat,
                       .node_id = kTsFormatId}}});

  node_service_.Add({.node_id = kPlantNodeId,
                     .node_class = scada::NodeClass::Variable,
                     .type_definition_id = scada::id::BaseVariableType});

  ON_CALL(monitored_item_service_,
          CreateMonitoredItem(/*read_value_id=*/_, /*params=*/_))
      .WillByDefault(Return(nullptr));

  ON_CALL(monitored_item_service_,
          CreateMonitoredItem(
              FieldsAre(kPlantNodeId, scada::AttributeId::Value), _))
      .WillByDefault(
          Return(scada::CreateMonitoredVariable(plant_value_variable_)));

  ON_CALL(
      monitored_item_service_,
      CreateMonitoredItem(FieldsAre(kDataItemId, scada::AttributeId::Value), _))
      .WillByDefault(
          Return(scada::CreateMonitoredVariable(node_value_variable_)));
}

TEST_F(TimedDataTest, NodeTsFormat) {
  node_value_variable_->ForwardData(scada::MakeReadResult(true));

  TimedDataSpec spec{service_, kDataItemId};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.GetCurrentString(), kFormatCloseLabel);
}

TEST_F(TimedDataTest, AliasTsFormat) {
  node_value_variable_->ForwardData(scada::MakeReadResult(true));

  EXPECT_CALL(alias_resolver_, Call(kDataItemAlias, /*callback=*/_))
      .WillOnce(InvokeArgument<1>(scada::StatusCode::Good, kDataItemId));

  TimedDataSpec spec{service_, kDataItemAlias};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.GetCurrentString(), kFormatCloseLabel);
}

// A tag address of Vidicon's own server reads as a node id of the namespace of
// the same name, whose ids are numbers; such text is still an alias.
TEST_F(TimedDataTest, VidiconTagAddressIsAnAlias) {
  node_value_variable_->ForwardData(scada::MakeReadResult(true));

  EXPECT_CALL(alias_resolver_,
              Call(Eq("VIDICON.Share.1\\PS1.Sum"), /*callback=*/_))
      .WillOnce(InvokeArgument<1>(scada::StatusCode::Good, kDataItemId));

  TimedDataSpec spec{service_, "{VIDICON.Share.1\\PS1.Sum}"};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.node_id(), kDataItemId);
}

// The alias may be added while the client runs, and a display opened again
// must find it.
TEST_F(TimedDataTest, AnAliasThatNamedNothingIsAskedForAgain) {
  node_value_variable_->ForwardData(scada::MakeReadResult(true));
  EXPECT_CALL(alias_resolver_, Call(kDataItemAlias, /*callback=*/_))
      .WillOnce(InvokeArgument<1>(scada::StatusCode::Bad, scada::NodeId{}))
      .WillOnce(InvokeArgument<1>(scada::StatusCode::Good, kDataItemId));

  TimedDataSpec missing{service_, kDataItemAlias};
  EXPECT_NE(missing.node_id(), kDataItemId);

  TimedDataSpec found{service_, kDataItemAlias};
  EXPECT_EQ(found.node_id(), kDataItemId);
}

// The Server's formulas know no alias in braces, so neither may a client that
// shows what the Server would compute. The resolver is not even asked.
TEST_F(TimedDataTest, ABracedAliasInAnExpressionNamesNothing) {
  EXPECT_CALL(alias_resolver_, Call(_, /*callback=*/_)).Times(0);

  TimedDataSpec spec{service_, "{u35_s1} = 1"};
  Drain(executor_);

  EXPECT_TRUE(spec.current().qualifier.general_bad() ||
              spec.current().value.is_null());
}

TEST_F(TimedDataTest, AVidiconAddressInAnExpressionIsAnAlias) {
  EXPECT_CALL(alias_resolver_,
              Call(Eq("{Demo.IEC104.3\\PS1.Ua}"), /*callback=*/_));

  TimedDataSpec spec{service_, "{Demo.IEC104.3\\PS1.Ua} + 1"};
  Drain(executor_);
}

// What the short name stands for only the resolver knows.
TEST_F(TimedDataTest, AShortNameInAnExpressionIsAnAlias) {
  EXPECT_CALL(alias_resolver_, Call(Eq("{[North]PS1.Ua}"), /*callback=*/_));
  EXPECT_CALL(alias_resolver_, Call(Eq("{AE:[North]Q1}"), /*callback=*/_));
  EXPECT_CALL(alias_resolver_, Call(Eq("{Demo.[North]Q2}"), /*callback=*/_));

  TimedDataSpec spec{service_,
                     "{[North]PS1.Ua} + {AE:[North]Q1} + {Demo.[North]Q2}"};
  Drain(executor_);
}

TEST_F(TimedDataTest, AliasValueUpdatesAfterAliasResolution) {
  node_value_variable_->ForwardData(scada::MakeReadResult(111));

  AliasResolveCallback alias_resolve_callback;

  EXPECT_CALL(alias_resolver_, Call(kDataItemAlias, /*callback=*/_))
      .WillOnce(SaveArg<1>(&alias_resolve_callback));

  TimedDataSpec spec{service_, kDataItemAlias};
  spec.property_change_handler = property_change_handler_.AsStdFunction();

  // Alias resolution notifies once for the node change right away and again
  // when the subscription delivers the value on the drained executor.
  EXPECT_CALL(property_change_handler_, Call(/*props=*/_)).Times(AtLeast(1));

  alias_resolve_callback(scada::StatusCode::Good, kDataItemId);
  Drain(executor_);

  EXPECT_EQ(spec.current().value, 111);

  Mock::VerifyAndClearExpectations(&property_change_handler_);

  EXPECT_CALL(property_change_handler_, Call(/*props=*/_)).WillOnce([&] {
    EXPECT_EQ(spec.current().value, 222);
  });

  node_value_variable_->ForwardData(scada::MakeReadResult(222));
  Drain(executor_);
}

TEST_F(TimedDataTest, ExpressionVariableDeletes) {
  node_value_variable_->ForwardData(scada::MakeReadResult(123));

  const auto formula = std::format("{} + 55", NodeIdToScadaString(kDataItemId));

  TimedDataSpec spec{service_, formula};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.current().value, 123 + 55);
  EXPECT_TRUE(spec.current().qualifier.good());

  node_value_variable_->UpdateQualifier(0, scada::Qualifier::BAD);
  Drain(executor_);

  EXPECT_FALSE(spec.current().qualifier.good());

  node_value_variable_->UpdateQualifier(scada::Qualifier::BAD, 0);
  Drain(executor_);

  EXPECT_TRUE(spec.current().qualifier.good());
}

// Backlog 958: a braced name -- how a device-channel reference such as
// `{IEC_DEV.1!5}` is written -- resolved as a whole formula but not as an
// operand, so a Control condition built on one was never met in the Client.
TEST_F(TimedDataTest, BracedOperandResolvesInsideAnExpression) {
  node_value_variable_->ForwardData(scada::MakeReadResult(1));

  // The alias resolver is strict: reaching it would mean the braces were kept.
  const auto formula =
      std::format("{{{}}} = 1", NodeIdToScadaString(kDataItemId));

  TimedDataSpec spec{service_, formula};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_TRUE(spec.current().qualifier.good());
  EXPECT_TRUE(spec.current().value.get_or(false));
}

// A display binding names a third-party server's node by namespace URI, since
// the index the connection gave the namespace is its own. The alias resolver
// is strict throughout: reaching it would mean the reference was taken for an
// alias.
TEST_F(TimedDataTest, NamespaceUriReferenceResolvesThroughTheConnection) {
  plant_value_variable_->ForwardData(scada::MakeReadResult(42));

  TimedDataSpec spec{service_, "{nsu=urn:plant;s=Plant.Temperature}"};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.node_id(), kPlantNodeId);
  EXPECT_EQ(spec.current().value, 42);
}

// A Raw cell typed by hand, without braces.
TEST_F(TimedDataTest, UnbracedNamespaceUriReferenceIsAWholeFormula) {
  plant_value_variable_->ForwardData(scada::MakeReadResult(42));

  TimedDataSpec spec{service_, "nsu=urn:plant;s=Plant.Temperature"};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.current().value, 42);
}

TEST_F(TimedDataTest, NamespaceUriReferenceIsAnExpressionOperand) {
  plant_value_variable_->ForwardData(scada::MakeReadResult(42));

  TimedDataSpec spec{service_, "{nsu=urn:plant;s=Plant.Temperature} + 1"};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.current().value, 43);
}

// What the Client stores for a foreign node -- a generated formula, and a
// saved one rewritten for storage -- is what this resolves.
TEST_F(TimedDataTest, StoredFormulaResolvesThroughTheConnection) {
  plant_value_variable_->ForwardData(scada::MakeReadResult(42));
  const auto plant_uri =
      [](scada::NamespaceIndex index) -> std::optional<std::string> {
    if (index == kPlantNamespaceIndex)
      return "urn:plant";
    return std::nullopt;
  };

  const std::string generated =
      MakeStoredNodeIdFormula(kPlantNodeId, plant_uri);
  EXPECT_EQ(generated, "{nsu=urn:plant;s=Plant.Temperature}");
  const std::string rewritten = FormulaReferencesToStored(
      std::format("{{{}}} + 1", NodeIdToScadaString(kPlantNodeId)), plant_uri);
  EXPECT_EQ(rewritten, "{nsu=urn:plant;s=Plant.Temperature} + 1");

  TimedDataSpec generated_spec{service_, generated};
  TimedDataSpec rewritten_spec{service_, rewritten};
  Drain(executor_);

  EXPECT_EQ(generated_spec.node_id(), kPlantNodeId);
  EXPECT_EQ(generated_spec.current().value, 42);
  EXPECT_EQ(rewritten_spec.current().value, 43);
}

// A graph line's path as another client of the same profile writes it: loaded
// (`FormulaReferencesFromStored`), it names the node, and saved again it is the
// same text. The forms are a model namespace's short name, with a numeric and
// a string identifier, and a foreign namespace's URI, braced for both.
TEST_F(TimedDataTest, AnotherClientsGraphPathsResolveAndRoundTrip) {
  const auto plant_uri =
      [](scada::NamespaceIndex index) -> std::optional<std::string> {
    if (index == kPlantNamespaceIndex)
      return "urn:plant";
    return std::nullopt;
  };
  struct Case {
    std::string_view path;
    scada::NodeId node_id;
  };
  const Case kCases[] = {
      {"TS.1", kDataItemId},
      {"NS0.2258", scada::NodeId{2258u}},
      {"{IEC_DEV.1!5}",
       scada::NodeId{std::string{"1!5"},
                     scada::NamespaceIndexes::IEC60870_DEVICE}},
      {"{TS.\u041d\u0430\u0441\u043e\u0441 1}",
       scada::NodeId{std::string{"\u041d\u0430\u0441\u043e\u0441 1"},
                     scada::NamespaceIndexes::TS}},
      // A string identifier that reads as a number has no short name.
      {"{nsu=http://telecontrol.ru/opcua/data_items/DiscreteItemType;s=5}",
       scada::NodeId{std::string{"5"}, scada::NamespaceIndexes::TS}},
      {"{nsu=urn:plant;s=Plant.Temperature}", kPlantNodeId},
      {"{nsu=urn:plant;i=5}", scada::NodeId{5u, kPlantNamespaceIndex}},
      // A braced name ends at the first closing brace, so may hold an opening one.
      {"{nsu=urn:plant;s=a{b}",
       scada::NodeId{std::string{"a{b"}, kPlantNamespaceIndex}},
      {"{TS.a{b}",
       scada::NodeId{std::string{"a{b"}, scada::NamespaceIndexes::TS}},
  };
  for (const Case& c : kCases) {
    SCOPED_TRACE(c.path);
    const std::string loaded =
        FormulaReferencesFromStored(c.path, PlantNamespaceIndex);
    EXPECT_EQ(GetFormulaSingleNodeId(loaded, PlantNamespaceIndex), c.node_id);
    EXPECT_EQ(FormulaReferencesToStored(loaded, plant_uri), c.path);
  }

  // The two nodes this fixture serves connect as a graph's line does.
  node_value_variable_->ForwardData(scada::MakeReadResult(true));
  plant_value_variable_->ForwardData(scada::MakeReadResult(42));
  TimedDataSpec item{service_, "TS.1"};
  TimedDataSpec plant{service_, FormulaReferencesFromStored(
                                    "{nsu=urn:plant;s=Plant.Temperature}",
                                    PlantNamespaceIndex)};
  Drain(executor_);
  EXPECT_EQ(item.node_id(), kDataItemId);
  EXPECT_TRUE(item.connected());
  EXPECT_EQ(plant.node_id(), kPlantNodeId);
  EXPECT_EQ(plant.current().value, 42);
}

// Our own namespaces resolve by URI too, through the canonical table, which
// the connection's lookup does not have to answer for.
TEST_F(TimedDataTest, CanonicalNamespaceUriReferenceResolves) {
  node_value_variable_->ForwardData(scada::MakeReadResult(true));

  TimedDataSpec spec{
      service_,
      "{nsu=http://telecontrol.ru/opcua/data_items/DiscreteItemType;i=1}"};
  Drain(executor_);

  EXPECT_TRUE(spec.connected());
  EXPECT_EQ(spec.node_id(), kDataItemId);
  EXPECT_EQ(spec.GetCurrentString(), kFormatCloseLabel);
}

// A reference this connection cannot resolve names no node; it is not an
// alias either, so it never reaches the (strict) alias resolver.
TEST_F(TimedDataTest, UnresolvableNodeIdReferenceIsAnError) {
  for (std::string_view formula :
       {"{nsu=urn:unknown;s=X}", "nsu=urn:unknown;s=X", "{ns=2;i=1}"}) {
    SCOPED_TRACE(formula);
    EXPECT_TRUE(service_.GetFormulaTimedData(formula, {})->IsError());
  }
}

TEST_F(TimedDataTest, HistoryFetchUsesServiceLevelCoroutineAdapter) {
  const auto from = scada::Now();
  const auto to = from + std::chrono::seconds(10);

  // The action is a lazy coroutine: it must take `details` by value so the
  // copy lives in the coroutine frame. A `const&` parameter would bind to
  // gMock's argument tuple, which is destroyed before the awaitable runs.
  EXPECT_CALL(history_service_, HistoryReadRaw(testing::_, _))
      .WillOnce([&](scada::ServiceContext, scada::HistoryReadRawDetails details)
                    -> scada::CoStatusOr<scada::HistoryReadRawResult> {
        EXPECT_EQ(details.node_id, kDataItemId);
        EXPECT_EQ(details.from, from);
        EXPECT_EQ(details.to, to);
        co_return scada::HistoryReadRawResult{
            .values = {},
        };
      });

  TimedDataSpec spec{service_, kDataItemId};
  spec.SetRange({from, to});

  Drain(executor_);

  EXPECT_TRUE(spec.range_ready({from, to}));
}

// A history read's answer, as a coroutine taking it by value (a gmock action
// must not be a capturing lambda coroutine).
scada::CoStatusOr<scada::HistoryReadRawResult> HistoryOf(
    std::vector<scada::DataValue> values) {
  co_return scada::HistoryReadRawResult{.values = std::move(values)};
}

// A formula over two nodes in a view of the last hour -- a graph, a table
// row's trend -- reads each node's history and shows the formula's own past,
// and says it is ready from the start of the hour (backlog 1198).
TEST_F(TimedDataTest, AFormulasHistoryIsComputedFromItsNodesHistory) {
  const scada::Time from = scada::Now() - std::chrono::hours{1};
  const auto at = [&](int minutes) {
    return from + std::chrono::minutes{minutes};
  };
  const auto sample = [](double value, scada::Time time) {
    return scada::DataValue{value, {}, time, time};
  };
  EXPECT_CALL(history_service_, HistoryReadRaw(_, _))
      .WillRepeatedly(
          [&](scada::ServiceContext, scada::HistoryReadRawDetails details) {
            if (details.node_id == kDataItemId)
              return HistoryOf({sample(1, at(1)), sample(3, at(3))});
            return HistoryOf({sample(10, at(2))});
          });

  TimedDataSpec spec{
      service_, std::format("{{{}}} + {{nsu=urn:plant;s=Plant.Temperature}}",
                            NodeIdToScadaString(kDataItemId))};
  spec.SetRange({from, kTimedDataCurrentOnly});
  Drain(executor_);

  std::vector<std::pair<scada::Time, double>> samples;
  for (const scada::DataValue& value : spec.values()) {
    double number = 0;
    if (value.value.get(number))
      samples.emplace_back(value.source_timestamp, number);
  }
  EXPECT_THAT(samples, ElementsAre(Pair(at(2), 11.0), Pair(at(3), 13.0)));
  EXPECT_EQ(spec.ready_from(), from);
}

// An analog item that names a shared format, itself loaded with its type; the
// format is not loaded yet.
class SharedFormatTest : public TimedDataTest {
 protected:
  inline static const scada::NodeId kItemId{1, scada::NamespaceIndexes::TIT};
  inline static const scada::NodeId kFormatId{
      1, scada::NamespaceIndexes::ANALOG_FORMAT};

  SharedFormatTest() {
    namespace di = scada::data_items::id;
    for (const scada::NodeState& state : GetScadaNodeStates())
      fake_node_service_.Add(state);
    fake_node_service_.Add(
        {.node_id = kItemId,
         .node_class = scada::NodeClass::Variable,
         .type_definition_id = di::AnalogItemType,
         .references = {{.reference_type_id = di::HasAnalogFormat,
                         .node_id = kFormatId}}});
    fake_node_service_.Add(
        {.node_id = kFormatId, .type_definition_id = di::AnalogFormatType});
    fake_node_service_.SetFetchStatus(kFormatId, NodeFetchStatus::None);
  }

  std::unique_ptr<TimedDataService> CreateService() {
    return CreateTimedDataService(TimedDataContext{
        .executor_ = executor_,
        .alias_resolver_ = alias_resolver_.AsStdFunction(),
        .node_service_ = fake_node_service_,
        .data_services_ = MakeTimedDataServices(history_service_),
        .node_event_provider_ = node_event_provider_});
  }

  FakeNodeService fake_node_service_{
      {.monitored_item_service = &monitored_item_service_,
       .monitored_item_executor = executor_}};
};

// The shared format an item names is a node of its own, loaded after the item.
// A value that came once and stands still is shown by it all the same: whoever
// shows the value is told when the format is there.
TEST_F(SharedFormatTest, ObserversAreToldWhenTheSharedFormatIsLoaded) {
  const scada::base::AsyncCompletion format_arrives{executor_};
  fake_node_service_.SetFetchHandler(
      kFormatId, [&](const NodeFetchStatus&) -> Awaitable<void> {
        co_await format_arrives.Wait();
        fake_node_service_.SetFetchStatus(kFormatId, NodeFetchStatus::Max);
      });

  const auto service = CreateService();
  TimedDataSpec spec{*service, kItemId};
  int current_changes = 0;
  spec.property_change_handler = [&](const PropertySet& properties) {
    if (properties.is_current_changed())
      ++current_changes;
  };
  // Everything but the format has arrived.
  Drain(executor_);
  current_changes = 0;

  format_arrives.Complete();
  Drain(executor_);
  EXPECT_EQ(current_changes, 1);
}

// Someone edits the shared format, or names another one in the item, while the
// value stands still: whoever shows it is told to show it anew.
TEST_F(SharedFormatTest, ObserversAreToldWhenTheSharedFormatChanges) {
  namespace di = scada::data_items::id;
  const scada::NodeId other_format_id{2, scada::NamespaceIndexes::ANALOG_FORMAT};
  fake_node_service_.Add(
      {.node_id = other_format_id, .type_definition_id = di::AnalogFormatType});
  fake_node_service_.SetFetchStatus(kFormatId, NodeFetchStatus::Max);

  const auto service = CreateService();
  TimedDataSpec spec{*service, kItemId};
  int current_changes = 0;
  spec.property_change_handler = [&](const PropertySet& properties) {
    if (properties.is_current_changed())
      ++current_changes;
  };
  Drain(executor_);

  current_changes = 0;
  fake_node_service_.EmitNodeSemanticChanged(kFormatId);
  EXPECT_EQ(current_changes, 1);

  fake_node_service_.Add(
      {.node_id = kItemId,
       .node_class = scada::NodeClass::Variable,
       .type_definition_id = di::AnalogItemType,
       .references = {{.reference_type_id = di::HasAnalogFormat,
                       .node_id = other_format_id}}});
  fake_node_service_.EmitModelChanged(
      {kItemId, {}, scada::ModelChangeEvent::ReferenceAdded});
  Drain(executor_);

  current_changes = 0;
  fake_node_service_.EmitNodeSemanticChanged(kFormatId);
  EXPECT_EQ(current_changes, 0);
  fake_node_service_.EmitNodeSemanticChanged(other_format_id);
  EXPECT_EQ(current_changes, 1);
}

// At a sign-out the node service goes after the timed data, so what the item
// had yet to load is not asked for once the item is gone.
TEST_F(SharedFormatTest, AnItemGoneBeforeItsFormatIsLoadedAsksForNothing) {
  bool asked = false;
  fake_node_service_.SetFetchHandler(
      kFormatId, [&](const NodeFetchStatus&) -> Awaitable<void> {
        asked = true;
        co_return;
      });
  {
    const auto service = CreateService();
    TimedDataSpec spec{*service, kItemId};
  }
  Drain(executor_);
  EXPECT_FALSE(asked);
}

TEST_F(TimedDataTest, DataServicesHistoryCallbackUsesCoroutineAdapter) {
  const auto from = scada::Now();
  const auto to = from + std::chrono::seconds(10);
  auto service = CreateTimedDataService(TimedDataContext{
      .executor_ = executor_,
      .alias_resolver_ = alias_resolver_.AsStdFunction(),
      .node_service_ = node_service_,
      .data_services_ = MakeTimedDataServices(history_service_),
      .node_event_provider_ = node_event_provider_});

  // By-value `details` for the same coroutine-lifetime reason as above.
  EXPECT_CALL(history_service_, HistoryReadRaw(testing::_, _))
      .WillOnce([&](scada::ServiceContext, scada::HistoryReadRawDetails details)
                    -> scada::CoStatusOr<scada::HistoryReadRawResult> {
        EXPECT_EQ(details.node_id, kDataItemId);
        EXPECT_EQ(details.from, from);
        EXPECT_EQ(details.to, to);
        co_return scada::HistoryReadRawResult{
            .values = {},
        };
      });

  TimedDataSpec spec{*service, kDataItemId};
  spec.SetRange({from, to});

  Drain(executor_);

  EXPECT_TRUE(spec.range_ready({from, to}));
}

TEST_F(TimedDataTest, HistoryFetchUsesCoroutineFactoryContext) {
  const auto from = scada::Now();
  const auto to = from + std::chrono::seconds(10);
  auto history_service = std::make_shared<TestHistoryService>();
  auto service = CreateTimedDataService(CoroutineTimedDataContext{
      .executor_ = executor_,
      .alias_resolver_ = alias_resolver_.AsStdFunction(),
      .node_service_ = node_service_,
      .history_service_ = history_service,
      .node_event_provider_ = node_event_provider_});

  TimedDataSpec spec{*service, kDataItemId};
  spec.SetRange({from, to});

  Drain(executor_);

  EXPECT_EQ(history_service->raw_read_count, 1);
  EXPECT_EQ(history_service->last_raw_details.node_id, kDataItemId);
  EXPECT_EQ(history_service->last_raw_details.from, from);
  EXPECT_EQ(history_service->last_raw_details.to, to);
  EXPECT_TRUE(spec.range_ready({from, to}));
}

TEST_F(TimedDataTest, HistoryFetchUsesDataServicesCoroutineSlot) {
  const auto from = scada::Now();
  const auto to = from + std::chrono::seconds(10);
  auto history_service = std::make_shared<TestHistoryService>();

  DataServices data_services;
  data_services.history_service_ = history_service;

  auto service = CreateTimedDataService(
      TimedDataContext{.executor_ = executor_,
                       .alias_resolver_ = alias_resolver_.AsStdFunction(),
                       .node_service_ = node_service_,
                       .data_services_ = std::move(data_services),
                       .node_event_provider_ = node_event_provider_});

  TimedDataSpec spec{*service, kDataItemId};
  spec.SetRange({from, to});

  Drain(executor_);

  EXPECT_EQ(history_service->raw_read_count, 1);
  EXPECT_EQ(history_service->last_raw_details.node_id, kDataItemId);
  EXPECT_EQ(history_service->last_raw_details.from, from);
  EXPECT_EQ(history_service->last_raw_details.to, to);
  EXPECT_TRUE(spec.range_ready({from, to}));
}

TEST_F(TimedDataTest, ScopedContinuationPointReleasesThroughCoroutineCleanup) {
  const scada::HistoryReadRawDetails details{
      .node_id = kDataItemId,
      .from = scada::Now(),
      .to = scada::Now() + std::chrono::seconds(1),
      .max_count = 100,
  };
  const scada::ByteString continuation_point{'c', 'p'};

  EXPECT_CALL(history_service_, HistoryReadRaw(testing::_, _))
      .WillOnce([&](scada::ServiceContext, scada::HistoryReadRawDetails cleanup)
                    -> scada::CoStatusOr<scada::HistoryReadRawResult> {
        EXPECT_EQ(cleanup.node_id, details.node_id);
        EXPECT_EQ(cleanup.from, details.from);
        EXPECT_EQ(cleanup.to, details.to);
        EXPECT_EQ(cleanup.max_count, details.max_count);
        EXPECT_TRUE(cleanup.release_continuation_point);
        EXPECT_EQ(cleanup.continuation_point, continuation_point);
        co_return scada::HistoryReadRawResult{};
      });

  ScopedContinuationPoint scoped_continuation_point{
      executor_, history_service_, scada::ServiceContext{}, details,
      continuation_point};
  scoped_continuation_point.reset();

  Drain(executor_);
}

TEST_F(TimedDataTest, ScopedContinuationPointMovePreservesCleanup) {
  const scada::HistoryReadRawDetails details{
      .node_id = kDataItemId,
      .from = scada::Now(),
      .to = scada::Now() + std::chrono::seconds(1),
      .max_count = 100,
  };
  const scada::ByteString continuation_point{'c', 'p'};

  EXPECT_CALL(history_service_, HistoryReadRaw(testing::_, _))
      .WillOnce([&](scada::ServiceContext, scada::HistoryReadRawDetails cleanup)
                    -> scada::CoStatusOr<scada::HistoryReadRawResult> {
        EXPECT_EQ(cleanup.node_id, details.node_id);
        EXPECT_TRUE(cleanup.release_continuation_point);
        EXPECT_EQ(cleanup.continuation_point, continuation_point);
        co_return scada::HistoryReadRawResult{};
      });

  ScopedContinuationPoint scoped_continuation_point{
      executor_, history_service_, scada::ServiceContext{}, details,
      continuation_point};
  ScopedContinuationPoint moved_continuation_point{
      std::move(scoped_continuation_point)};
  scoped_continuation_point.reset();
  moved_continuation_point.reset();

  Drain(executor_);
}

TEST_F(TimedDataTest, ScopedContinuationPointReleaseSkipsCleanup) {
  const scada::HistoryReadRawDetails details{
      .node_id = kDataItemId,
      .from = scada::Now(),
      .to = scada::Now() + std::chrono::seconds(1),
      .max_count = 100,
  };
  const scada::ByteString continuation_point{'c', 'p'};

  EXPECT_CALL(history_service_, HistoryReadRaw(testing::_, _)).Times(0);

  ScopedContinuationPoint scoped_continuation_point{
      executor_, history_service_, scada::ServiceContext{}, details,
      continuation_point};
  EXPECT_EQ(scoped_continuation_point.release(), continuation_point);
  scoped_continuation_point.reset();

  Drain(executor_);
}
