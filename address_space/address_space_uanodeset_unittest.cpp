// Regression guard for the static SCADA address space across the UANodeSet2
// migration (see common/model/docs/uanodeset-migration.md). Loads the static
// nodesets (via the format-detecting LoadStaticAddressSpace) and compares the
// resulting address space to a committed golden dump captured from the original
// scada-node-state-v1 model, so the cut-over to UANodeSet2 -- and any later
// nodeset edit -- is proven to preserve the exact node/reference structure.

#include "address_space/address_space_xml.h"

#include "address_space/address_space_impl2.h"
#include "address_space/address_space_util.h"
#include "address_space/attribute_service_impl.h"
#include "address_space/generic_node_factory.h"
#include "address_space/node_utils.h"
#include "address_space/type_definition.h"
#include "address_space/variable.h"
#include "common/node_state.h"
#include "common/test/scoped_temp_dir.h"
#include "model/data_items_node_ids.h"
#include "model/devices_node_ids.h"
#include "model/node_id_util.h"
#include "model/static_nodesets.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace scada {
namespace {

std::string Canonicalize(const NodeState& n) {
  std::vector<std::string> refs;
  for (const auto& r : n.references) {
    refs.push_back(
        std::format("{}{}{}", NodeIdToScadaString(r.reference_type_id),
                    r.forward ? "->" : "<-", NodeIdToScadaString(r.node_id)));
  }
  std::ranges::sort(refs);
  std::string joined;
  for (const auto& r : refs)
    joined += r + ";";
  // Only a node that declares a rank mentions it.
  std::string rank;
  if (n.attributes.value_rank) {
    rank = std::format(" rank={}[", *n.attributes.value_rank);
    for (const UInt32 length : n.attributes.array_dimensions)
      rank += std::format("{};", length);
    rank += "]";
  }
  return std::format(
      "class={} browse={}:{} typedef={} parent={} parentRef={} supertype={} "
      "dataType={}{} value={} refs=[{}]",
      static_cast<int>(n.node_class),
      n.attributes.browse_name.namespace_index(),
      std::string{n.attributes.browse_name.name()},
      NodeIdToScadaString(n.type_definition_id),
      NodeIdToScadaString(n.parent_id),
      NodeIdToScadaString(n.reference_type_id),
      NodeIdToScadaString(n.supertype_id),
      NodeIdToScadaString(n.attributes.data_type), rank,
      n.attributes.value ? "set" : "none", joined);
}

std::map<std::string, std::string> LoadAndDump() {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  const Status status = LoadStaticAddressSpace(
      GetScadaStaticNodesetSourcePaths(), space, factory);
  EXPECT_TRUE(status);
  std::map<std::string, std::string> out;
  for (const auto& node_state : MakeNodeStates(space))
    out.emplace(NodeIdToScadaString(node_state.node_id),
                Canonicalize(node_state));
  return out;
}

std::map<std::string, std::string> ReadGolden() {
  const std::filesystem::path golden =
      std::filesystem::path{__FILE__}.parent_path() /
      "scada_address_space_golden.txt";
  std::map<std::string, std::string> out;
  std::ifstream in{golden};
  std::string line;
  while (std::getline(in, line)) {
    const auto tab = line.find('\t');
    if (tab != std::string::npos)
      out.emplace(line.substr(0, tab), line.substr(tab + 1));
  }
  return out;
}

// The static SCADA address space (now loaded from opcua_base.xml + the
// per-domain SCADA UANodeSet2 files) must match the golden captured from the
// original scada-node-state-v1 model, node-for-node.
// Rewrites scada_address_space_golden.txt from the loaded address space. Gated
// on SCADA_UPDATE_GOLDEN so intentional nodeset edits can reconcile the golden
// in one step; unset in CI, where the comparison below guards the structure.
void MaybeRegenerateGolden(const std::map<std::string, std::string>& actual) {
  if (!std::getenv("SCADA_UPDATE_GOLDEN"))
    return;
  const std::filesystem::path golden =
      std::filesystem::path{__FILE__}.parent_path() /
      "scada_address_space_golden.txt";
  std::ofstream out{golden, std::ios::trunc};
  for (const auto& [id, canonical] : actual)
    out << id << '\t' << canonical << '\n';
}

TEST(ScadaAddressSpace, MatchesGolden) {
  const auto actual = LoadAndDump();
  MaybeRegenerateGolden(actual);
  const auto golden = ReadGolden();
  ASSERT_FALSE(golden.empty()) << "golden fixture missing";

  for (const auto& [id, canonical] : golden)
    if (!actual.contains(id))
      ADD_FAILURE() << "node missing from loaded address space: " << id;
  for (const auto& [id, canonical] : actual)
    if (!golden.contains(id))
      ADD_FAILURE() << "unexpected node in loaded address space: " << id;
  for (const auto& [id, canonical] : golden) {
    auto it = actual.find(id);
    if (it != actual.end())
      EXPECT_EQ(canonical, it->second)
          << "node " << id << " differs from golden";
  }
}

// InverseName is parsed from the UANodeSet <InverseName> element and
// materialized on the ReferenceType node (OPC UA Part 3 §5.3.2,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.3.2).
TEST(ScadaAddressSpace, ReferenceTypeInverseName) {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  ASSERT_TRUE(LoadStaticAddressSpace(GetScadaStaticNodesetSourcePaths(), space,
                                     factory));

  const auto* reference_type =
      AsReferenceType(space.GetNode(devices::id::HasTransmissionItem));
  ASSERT_TRUE(reference_type);
  EXPECT_EQ(ToString(reference_type->inverse_name()), "TransmissionItemOf");
}

// An instance node parented through a model-defined hierarchical
// ReferenceType (HasTransmissionItem, a HasComponent subtype) is materialized
// with that parent — the OptionalPlaceholder InstanceDeclarations on the
// protocol device types rely on this (OPC UA Part 3 §6.4.4.4.4).
TEST(ScadaAddressSpace, PlaceholderParentedThroughCustomHierarchicalReference) {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  ASSERT_TRUE(LoadStaticAddressSpace(GetScadaStaticNodesetSourcePaths(), space,
                                     factory));

  const Node* placeholder = space.GetNode(
      devices::id::Iec60870DeviceType_TransmissionItemPlaceholder);
  ASSERT_TRUE(placeholder);
  const Node* parent = GetParent(*placeholder);
  ASSERT_TRUE(parent);
  EXPECT_EQ(parent->id(), NodeId{devices::id::Iec60870DeviceType});
}

// A typed instance gets its type's properties materialized with the
// declaration's value; a property the document ALSO declares for the instance
// keeps the instance's own value. The configuration transfer object's
// ClientProcessingTimeout (opcua_base.xml) is the case that exposed it: the
// explicit node was skipped as already present, and the value read null.
TEST(ScadaAddressSpace, AnInstancesDeclaredPropertyValueWins) {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  ASSERT_TRUE(LoadStaticAddressSpace(GetScadaStaticNodesetSourcePaths(), space,
                                     factory));

  const Variable* timeout = AsVariable(space.GetNode(NodeIdFromScadaString(
      "SECURITY.ConfigurationTransfer!ClientProcessingTimeout")));
  ASSERT_TRUE(timeout);
  EXPECT_EQ(timeout->GetValue().value, Variant{60000.0});
}

// The Server object's array Properties hold a placeholder -- their values are
// served live -- so only the declared rank says that they are arrays. OPC UA
// Part 3 §5.6.2 Variable NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2; the
// Properties are Part 5 §6.3.1 ServerType,
// https://reference.opcfoundation.org/Core/Part5/v105/docs/6.3.1
TEST(ScadaAddressSpace, LiveServedArraysDeclareTheirRank) {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  ASSERT_TRUE(LoadStaticAddressSpace(GetScadaStaticNodesetSourcePaths(), space,
                                     factory));
  SyncAttributeServiceImpl attribute_service{
      AttributeServiceImplContext{space}};

  const NumericId kArrays[] = {
      2254,   // Server.ServerArray
      2255,   // Server.NamespaceArray
      2269,   // ServerCapabilities.ServerProfileArray
      2271,   // ServerCapabilities.LocaleIdArray
      11314,  // ServerRedundancy.ServerUriArray
      24301,  // UserManagement.Users
  };
  for (const NumericId id : kArrays) {
    const std::vector<ReadValueId> inputs{
        {.node_id = NodeId{id, 0}, .attribute_id = AttributeId::ValueRank},
        {.node_id = NodeId{id, 0},
         .attribute_id = AttributeId::ArrayDimensions},
        {.node_id = NodeId{id, 0}, .attribute_id = AttributeId::Value}};
    const auto results = attribute_service.Read(ServiceContext{}, inputs);
    ASSERT_EQ(results.size(), 3u);
    EXPECT_EQ(results[0].value, Variant{Int32{1}}) << id;
    EXPECT_EQ(results[1].value, (Variant{std::vector<UInt32>{0}})) << id;
    // Not an empty array, which would shadow the live value.
    EXPECT_TRUE(results[2].value.is_null()) << id;
  }
}

// Loads a UANodeSet2 document that declares one Variable with `attributes` on
// top of the static model, and returns the load's status.
Status LoadVariableDeclaring(std::string_view attributes,
                             AddressSpaceImpl2& space) {
  const ScopedTempDir temp_dir;
  const std::filesystem::path path = temp_dir.path() / "declared.xml";
  std::ofstream{path} << std::format(
      R"(<UANodeSet xmlns="http://opcfoundation.org/UA/2011/03/UANodeSet.xsd">
  <UAVariable NodeId="i=70001" BrowseName="Declared" DataType="i=12" {}>
    <DisplayName>Declared</DisplayName>
    <References>
      <Reference ReferenceType="i=40">i=68</Reference>
      <Reference ReferenceType="i=46" IsForward="false">i=2253</Reference>
    </References>
  </UAVariable>
</UANodeSet>)",
      attributes);

  GenericNodeFactory factory{space};
  std::vector<std::filesystem::path> paths = GetScadaStaticNodesetSourcePaths();
  paths.push_back(path);
  return LoadStaticNodesets(paths, space, factory);
}

TEST(ScadaAddressSpace, ReadsTheUANodeSetValueRankAttributes) {
  AddressSpaceImpl2 space;
  ASSERT_TRUE(
      LoadVariableDeclaring(R"(ValueRank="2" ArrayDimensions="3,0")", space));
  const Variable* variable = AsVariable(space.GetNode(NodeId{70001, 0}));
  ASSERT_TRUE(variable);
  EXPECT_EQ(variable->value_rank(), 2);
  EXPECT_EQ(variable->array_dimensions(), (std::vector<UInt32>{3, 0}));
}

// A declaration that contradicts itself is a defect in the model file, refused
// like a value that does not decode.
TEST(ScadaAddressSpace, RefusesAMalformedValueRank) {
  for (const std::string_view attributes : {
           R"(ValueRank="one")",
           R"(ValueRank="-4")",
           R"(ValueRank="1" ArrayDimensions="x")",
           R"(ValueRank="1" ArrayDimensions="1,2")",
           R"(ValueRank="-1" ArrayDimensions="0")",
           R"(ArrayDimensions="0")",
       }) {
    AddressSpaceImpl2 space;
    EXPECT_FALSE(LoadVariableDeclaring(attributes, space)) << attributes;
  }
}

// SaveAddressSpaceXml writes the declared rank. Asserted on the text, since a
// save of the whole model does not load back (it writes properties the type
// does not declare without an id).
TEST(ScadaAddressSpace, SavedXmlCarriesTheValueRank) {
  AddressSpaceImpl2 space;
  ASSERT_TRUE(
      LoadVariableDeclaring(R"(ValueRank="2" ArrayDimensions="3,0")", space));
  const ScopedTempDir temp_dir;
  const std::filesystem::path path = temp_dir.path() / "saved.xml";
  ASSERT_TRUE(SaveAddressSpaceXml(path, space));

  std::ifstream in{path};
  const std::string text{std::istreambuf_iterator<char>{in}, {}};
  EXPECT_NE(text.find(R"(valueRank="2" arrayDimensions="3,0")"),
            std::string::npos);
}

// Every enumeration a property editor offers as a dropdown carries its choices
// as the EnumStrings value, index = the stored Int32 (OPC UA Part 3 §5.8.3
// DataType NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.8.3). The
// UANodeSet migration dropped these values — the reader had no array support —
// so every such dropdown in the Client came up empty on a real server.
TEST(ScadaAddressSpace, EnumerationsCarryTheirChoices) {
  AddressSpaceImpl2 space;
  GenericNodeFactory factory{space};
  ASSERT_TRUE(LoadStaticAddressSpace(GetScadaStaticNodesetSourcePaths(), space,
                                     factory));

  const std::pair<NodeId, std::vector<LocalizedText>> kExpected[] = {
      {devices::id::Iec60870ProtocolDataType_EnumStrings,
       {u"МЭК-60870-5-104", u"МЭК-60870-5-101"}},
      {devices::id::Iec60870ModeDataType_EnumStrings,
       {u"Опрос", u"Ретрансляция", u"Прослушивание"}},
      {devices::id::ModbusLinkProtocol_EnumStrings, {u"RTU", u"ASCII", u"TCP"}},
      {devices::id::ModbusModeDataType_EnumStrings,
       {u"Опрос", u"Ретрансляция"}},
      {data_items::id::AnalogConversionDataType_EnumStrings,
       {u"Нет", u"Линейное"}},
      {data_items::id::SimulationFunctionDataType_EnumStrings,
       {u"Случайный", u"Пилообразный", u"Скачкообразный", u"Синус",
        u"Косинус"}},
  };
  for (const auto& [id, choices] : kExpected) {
    const Variable* enum_strings = AsVariable(space.GetNode(id));
    ASSERT_TRUE(enum_strings) << NodeIdToScadaString(id);
    EXPECT_EQ(enum_strings->GetValue().value, Variant{choices})
        << NodeIdToScadaString(id);
  }
}

}  // namespace
}  // namespace scada
