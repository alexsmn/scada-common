#include "model/node_id_util.h"

#include "model/data_items_node_ids.h"
#include "model/namespaces.h"
#include "scada/guid.h"
#include "scada/node_id.h"

#include <gmock/gmock.h>

using namespace testing;

TEST(NodeIdUtil, NodeIdFromScadaString) {
  EXPECT_EQ(scada::NodeId(53, scada::NamespaceIndexes::TS),
            NodeIdFromScadaString("TS.53"));
  EXPECT_EQ(scada::NodeId(15, scada::NamespaceIndexes::IEC60870_DEVICE),
            NodeIdFromScadaString("IEC_DEV.15"));
  EXPECT_EQ(
      scada::NodeId(12, scada::NamespaceIndexes::IEC60870_DEVICE),
      NodeIdFromScadaString("T11.12"));  // NamespaceIndexes::IEC60870_DEVICE
  EXPECT_EQ(scada::NodeId("32!Online", scada::NamespaceIndexes::MODBUS_PORTS),
            NodeIdFromScadaString("MODBUS_PORTS.32!Online"));
  EXPECT_EQ(scada::NodeId("32!BIT:4", scada::NamespaceIndexes::MODBUS_PORTS),
            NodeIdFromScadaString("MODBUS_PORTS.32!BIT:4"));
  EXPECT_EQ(scada::data_items::id::Statistics_ServerCPUUsage,
            NodeIdFromScadaString("Server!PCPU"));
  EXPECT_EQ(scada::data_items::id::Statistics_TotalMemoryUsage,
            NodeIdFromScadaString("Server!Mem"));
  EXPECT_EQ(scada::NodeId{}, NodeIdFromScadaString("Alias"));
  EXPECT_EQ(scada::NodeId{}, NodeIdFromScadaString("alias_with_underscores"));
}

TEST(NodeIdUtil, NodeIdToScadaString) {
  EXPECT_EQ(NodeIdToScadaString(scada::NodeId(53, scada::NamespaceIndexes::TS)),
            "TS.53");
  EXPECT_EQ(NodeIdToScadaString(
                scada::NodeId(15, scada::NamespaceIndexes::IEC60870_DEVICE)),
            "IEC_DEV.15");
  EXPECT_EQ(NodeIdToScadaString(scada::NodeId(
                "32!Online", scada::NamespaceIndexes::MODBUS_PORTS)),
            "MODBUS_PORTS.32!Online");
  EXPECT_EQ(NodeIdToScadaString(scada::NodeId(
                "32!BIT:4", scada::NamespaceIndexes::MODBUS_PORTS)),
            "MODBUS_PORTS.32!BIT:4");
  EXPECT_EQ(
      NodeIdToScadaString(scada::data_items::id::Statistics_ServerCPUUsage),
      "Server!PCPU");
  EXPECT_EQ(
      NodeIdToScadaString(scada::data_items::id::Statistics_TotalMemoryUsage),
      "Server!Mem");
}

TEST(NodeIdUtil, Comparison) {
  EXPECT_LT(NodeIdFromScadaString("HISTORICAL_DB.1!WriteEventDuration"),
            NodeIdFromScadaString("HISTORICAL_DB.1!WriteValueDuration"));

  EXPECT_LT(NodeIdFromScadaString("HISTORICAL_DB.1!WriteEventDuration"),
            NodeIdFromScadaString("HISTORICAL_DB.3!WriteEventDuration"));

  EXPECT_EQ(NodeIdFromScadaString("HISTORICAL_DB.1!WriteEventDuration"),
            NodeIdFromScadaString("HISTORICAL_DB.1!WriteEventDuration"));
}

TEST(NodeIdUtil, IsNestedNodeId) {
  scada::NodeId kNodeId{"123!Online", scada::NamespaceIndexes::MODBUS_DEVICES};
  scada::NodeId parent_id;
  std::string_view nested_name;
  ASSERT_TRUE(IsNestedNodeId(kNodeId, parent_id, nested_name));
  EXPECT_EQ(scada::NodeId(123, scada::NamespaceIndexes::MODBUS_DEVICES),
            parent_id);
  EXPECT_EQ("Online", std::string{nested_name});
}

TEST(NodeIdUtil, IsNestedNodeId_Empty) {
  scada::NodeId kNodeId{"123!", scada::NamespaceIndexes::MODBUS_DEVICES};
  scada::NodeId parent_id;
  std::string_view nested_name;
  ASSERT_FALSE(IsNestedNodeId(kNodeId, parent_id, nested_name));
  EXPECT_THAT(nested_name, IsEmpty());
}

TEST(NodeIdUtil, IsNestedNodeId_LevelTwo) {
  scada::NodeId kNodeId{"1!Model!ENIP2BAYCTRL",
                        scada::NamespaceIndexes::IEC61850_DEVICE};
  scada::NodeId parent_id;
  std::string_view nested_name;
  ASSERT_TRUE(IsNestedNodeId(kNodeId, parent_id, nested_name));
  EXPECT_EQ(scada::NodeId("1!Model", scada::NamespaceIndexes::IEC61850_DEVICE),
            parent_id);
  EXPECT_EQ("ENIP2BAYCTRL", std::string{nested_name});
}

TEST(NodeIdUtil, IsNestedNodeId_StringIdParent) {
  scada::NodeId kNodeId{"Test.OpcServerProgId\\BranchB.LeafBA!Output",
                        scada::NamespaceIndexes::OPC};
  scada::NodeId parent_id;
  std::string_view nested_name;
  ASSERT_TRUE(IsNestedNodeId(kNodeId, parent_id, nested_name));
  EXPECT_EQ(scada::NodeId("Test.OpcServerProgId\\BranchB.LeafBA",
                          scada::NamespaceIndexes::OPC),
            parent_id);
  EXPECT_EQ("Output", std::string{nested_name});
}

TEST(NodeIdUtil, MakeNestedNodeId) {
  const scada::NodeId kParentId{456, scada::NamespaceIndexes::MODBUS_DEVICES};
  EXPECT_EQ(
      scada::NodeId("456!Active", scada::NamespaceIndexes::MODBUS_DEVICES),
      MakeNestedNodeId(kParentId, "Active"));
}

TEST(NodeIdUtil, NestedNodeId_NestedNamespaceDiffers) {
  const scada::NodeId kParentId{456, scada::NamespaceIndexes::MODBUS_DEVICES};
  const scada::NodeId kNestedId{"3:456!ConnectCount",
                                scada::NamespaceIndexes::SCADA};
  const std::string_view kNestedName = "ConnectCount";
  EXPECT_EQ(kNestedId, MakeNestedNodeId(kParentId, kNestedName,
                                        scada::NamespaceIndexes::SCADA));

  scada::NodeId parent_id;
  std::string_view nested_name;
  ASSERT_TRUE(IsNestedNodeId(kNestedId, parent_id, nested_name));
  EXPECT_EQ(kParentId, parent_id);
  EXPECT_EQ(kNestedName, nested_name);
}

namespace scada {
namespace {

// The self-contained OPC UA reference form, as stored in display bindings
// (docs/product/foreign-node-references.md). A connection that gives a plant
// namespace index 200 and knows nothing else.
std::optional<NamespaceIndex> PlantIndex(std::string_view uri) {
  if (uri == "urn:plant")
    return NamespaceIndex{200};
  return std::nullopt;
}

TEST(NodeIdUtil, NodeIdStringResolvesThroughTheConnection) {
  EXPECT_EQ(
      NodeIdFromNodeIdString("nsu=urn:plant;s=Plant.Temperature", PlantIndex),
      NodeId(std::string{"Plant.Temperature"}, 200));
}

TEST(NodeIdUtil, NodeIdStringFallsBackToTheCanonicalTable) {
  // A model namespace resolves without the connection: the native backend
  // numbers it canonically and sets no lookup.
  const NodeId expected{53, NamespaceIndexes::TS};
  EXPECT_EQ(NodeIdFromNodeIdString(
                "nsu=http://telecontrol.ru/opcua/data_items/DiscreteItemType;"
                "i=53",
                PlantIndex),
            expected);
  EXPECT_EQ(NodeIdFromNodeIdString(
                "nsu=http://telecontrol.ru/opcua/data_items/DiscreteItemType;"
                "i=53",
                NamespaceIndexForUri{}),
            expected);
}

TEST(NodeIdUtil, NodeIdStringInNamespaceZero) {
  EXPECT_EQ(NodeIdFromNodeIdString("i=2258", NamespaceIndexForUri{}),
            NodeId(2258u, 0));
}

TEST(NodeIdUtil, NodeIdStringThatNamesNothingIsNull) {
  // The form, but unresolvable: an error for the caller, never an alias.
  EXPECT_EQ(NodeIdFromNodeIdString("nsu=urn:other;i=1", PlantIndex),
            std::optional<NodeId>{NodeId{}});
  // A session's own index means nothing once stored.
  EXPECT_EQ(NodeIdFromNodeIdString("ns=2;i=1", PlantIndex),
            std::optional<NodeId>{NodeId{}});
}

std::optional<std::string> PlantUri(NamespaceIndex index) {
  if (index == 200)
    return "urn:plant";
  return std::nullopt;
}

TEST(NodeIdUtil, StoredStringKeepsTheShortNameForAModelNamespace) {
  // Older Clients read these; the URI form would gain nothing on our Server.
  EXPECT_EQ(NodeIdToStoredString(NodeId(53, NamespaceIndexes::TS), PlantUri),
            "TS.53");
  EXPECT_EQ(
      NodeIdToStoredString(data_items::id::Statistics_ServerCPUUsage, PlantUri),
      "Server!PCPU");
  EXPECT_EQ(NodeIdToStoredString(NodeId(2258u, 0), PlantUri), "NS0.2258");
}

TEST(NodeIdUtil, StoredStringNamesAnyOtherNamespaceByUri) {
  EXPECT_EQ(NodeIdToStoredString(NodeId(std::string{"Plant.Temperature"}, 200),
                                 PlantUri),
            "nsu=urn:plant;s=Plant.Temperature");
  // A Guid has no `NS<n>` form at all; by URI it is storable.
  const NodeId guid{*Guid::FromString("09087e75-8e5e-499b-954f-f2a9603db28a"),
                    200};
  EXPECT_TRUE(NodeIdToScadaString(guid).empty());
  EXPECT_TRUE(
      NodeIdToStoredString(guid, PlantUri).starts_with("nsu=urn:plant;g="));
  EXPECT_EQ(
      NodeIdFromStoredString(NodeIdToStoredString(guid, PlantUri), PlantIndex),
      guid);
}

TEST(NodeIdUtil, StoredStringWithoutAUriFallsBackToTheSessionForm) {
  EXPECT_EQ(NodeIdToStoredString(NodeId(5, 300), PlantUri), "NS300.5");
  EXPECT_EQ(NodeIdToStoredString(NodeId(5, 200), NamespaceUriForIndex{}),
            "NS200.5");
}

TEST(NodeIdUtil, StoredStringReadsEveryWrittenForm) {
  EXPECT_EQ(
      NodeIdFromStoredString("nsu=urn:plant;s=Plant.Temperature", PlantIndex),
      NodeId(std::string{"Plant.Temperature"}, 200));
  EXPECT_EQ(NodeIdFromStoredString("TS.53", PlantIndex),
            NodeId(53, NamespaceIndexes::TS));
  // A file saved before the URI form was written.
  EXPECT_EQ(NodeIdFromStoredString("NS200.5", PlantIndex), NodeId(5, 200));
  EXPECT_EQ(NodeIdFromStoredString("nsu=urn:other;i=1", PlantIndex), NodeId{});
  EXPECT_EQ(NodeIdFromStoredString("Alias", PlantIndex), NodeId{});
}

TEST(NodeIdUtil, OtherFormsAreNotNodeIdStrings) {
  for (std::string_view text : {"TS.53", "Alias", "MODBUS_PORTS.32!Online",
                                "Server!PCPU", "NS38.Plant"}) {
    SCOPED_TRACE(text);
    EXPECT_EQ(NodeIdFromNodeIdString(text, PlantIndex), std::nullopt);
  }
}

// A client signed in to its primary and to a second server, "urn:b", whose
// plant namespace it numbered 77 and whose TS namespace 78.
constexpr NamespaceIndex kSecondPlant = 77;
constexpr NamespaceIndex kSecondTs = 78;
constexpr std::string_view kTsUri =
    "http://telecontrol.ru/opcua/data_items/DiscreteItemType";

NodeIdLookups TwoServerLookups() {
  return {
      .uri_for_index = [](NamespaceIndex index) -> std::optional<std::string> {
        if (index == kSecondPlant)
          return "urn:plant";
        if (index == kSecondTs)
          return std::string{kTsUri};
        return std::nullopt;
      },
      .index_for_server_uri = [](std::string_view server, std::string_view uri)
          -> std::optional<NamespaceIndex> {
        if (server != "urn:b")
          return std::nullopt;
        if (uri == "urn:plant")
          return kSecondPlant;
        if (uri == kTsUri)
          return kSecondTs;
        return std::nullopt;
      },
      .server_uri_for_index =
          [](NamespaceIndex index) -> std::optional<std::string> {
        if (index == kSecondPlant || index == kSecondTs)
          return "urn:b";
        return std::nullopt;
      }};
}

TEST(NodeIdUtil, AReferenceNamingItsServerResolvesThroughThatServer) {
  EXPECT_EQ(
      NodeIdFromNodeIdString("svu=urn:b;nsu=urn:plant;s=X", TwoServerLookups()),
      (NodeId{String{"X"}, kSecondPlant}));
  // TS on the second server is not the primary's TS.
  EXPECT_EQ(NodeIdFromStoredString(
                "svu=urn:b;nsu=http://telecontrol.ru/opcua/data_items/"
                "DiscreteItemType;i=1379",
                TwoServerLookups()),
            (NodeId{1379u, kSecondTs}));
}

TEST(NodeIdUtil, AServerReferenceThatCannotResolveIsNull) {
  const NodeIdLookups lookups = TwoServerLookups();
  // Unknown server; no server lookup at all; a server index; a server's
  // namespace 0.
  EXPECT_EQ(NodeIdFromNodeIdString("svu=urn:c;nsu=urn:plant;s=X", lookups),
            NodeId{});
  EXPECT_EQ(NodeIdFromNodeIdString("svu=urn:b;nsu=urn:plant;s=X",
                                   NamespaceIndexForUri{}),
            NodeId{});
  EXPECT_EQ(NodeIdFromNodeIdString("svr=1;nsu=urn:plant;s=X", lookups),
            NodeId{});
  EXPECT_EQ(NodeIdFromNodeIdString("svu=urn:b;i=2258", lookups), NodeId{});
}

TEST(NodeIdUtil, AnotherServersNodeIsStoredNamingItsServer) {
  const NodeIdLookups lookups = TwoServerLookups();
  EXPECT_EQ(NodeIdToStoredString(NodeId{String{"X"}, kSecondPlant}, lookups),
            "svu=urn:b;nsu=urn:plant;s=X");
  // Never `TS.1379`, which names the primary's node.
  EXPECT_EQ(NodeIdToStoredString(NodeId{1379u, kSecondTs}, lookups),
            "svu=urn:b;nsu=http://telecontrol.ru/opcua/data_items/"
            "DiscreteItemType;i=1379");
  // The primary's own TS node keeps its short form.
  EXPECT_EQ(NodeIdToStoredString(NodeId{1379u, NamespaceIndexes::TS}, lookups),
            "TS.1379");
}

TEST(NodeIdUtil, AnotherServersNodeRoundTrips) {
  const NodeIdLookups lookups = TwoServerLookups();
  for (const NodeId& node : {NodeId{String{"Plant.Setpoint"}, kSecondPlant},
                             NodeId{1379u, kSecondTs}}) {
    EXPECT_EQ(
        NodeIdFromStoredString(NodeIdToStoredString(node, lookups), lookups),
        node);
  }
}

}  // namespace
}  // namespace scada
