#include "address_space/address_space_xml.h"

#include "address_space/address_space_util.h"
#include "address_space/mutable_address_space.h"
#include "address_space/node_factory.h"
#include "address_space/node_utils.h"
#include "address_space/variable.h"
#include "address_space/uanodeset_xml.h"
#include "base/time/time_wire_codec.h"
#include "common/node_state.h"
#include "common/node_state_util.h"
#include "model/namespaces.h"
#include "model/node_id_util.h"
#include "scada/locale_negotiation.h"
#include "scada/node_attributes.h"

#include <pugixml.hpp>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>
#include <vector>

namespace scada {
namespace {

constexpr char kRootTag[] = "AddressSpace";
constexpr char kNodeTag[] = "Node";
constexpr char kReferenceTag[] = "Reference";
constexpr char kPropertyTag[] = "Property";
constexpr char kValueTag[] = "Value";

LocalizedText FromUtf8(std::string_view text) {
  return ToLocalizedText(text);
}

std::optional<NodeClass> ParseNodeClass(std::string_view text) {
  static constexpr std::pair<std::string_view, NodeClass> kValues[] = {
      {"Object", NodeClass::Object},
      {"Variable", NodeClass::Variable},
      {"Method", NodeClass::Method},
      {"ObjectType", NodeClass::ObjectType},
      {"VariableType", NodeClass::VariableType},
      {"ReferenceType", NodeClass::ReferenceType},
      {"DataType", NodeClass::DataType},
      {"View", NodeClass::View},
  };

  for (auto [name, value] : kValues) {
    if (text == name) {
      return value;
    }
  }
  return std::nullopt;
}

std::optional<Variant::Type> ParseVariantType(std::string_view text) {
  static constexpr std::pair<std::string_view, Variant::Type> kValues[] = {
      {"Bool", Variant::BOOL},
      {"Int8", Variant::INT8},
      {"UInt8", Variant::UINT8},
      {"Int16", Variant::INT16},
      {"UInt16", Variant::UINT16},
      {"Int32", Variant::INT32},
      {"UInt32", Variant::UINT32},
      {"Int64", Variant::INT64},
      {"UInt64", Variant::UINT64},
      {"Double", Variant::DOUBLE},
      {"ByteString", Variant::BYTE_STRING},
      {"String", Variant::STRING},
      {"LocalizedText", Variant::LOCALIZED_TEXT},
      {"NodeId", Variant::NODE_ID},
      {"DateTime", Variant::DATE_TIME},
      {"Empty", Variant::EMPTY},
  };

  for (auto [name, value] : kValues) {
    if (text == name) {
      return value;
    }
  }
  return std::nullopt;
}

NodeId ParseNodeId(std::string_view text) {
  if (text.empty()) {
    return {};
  }
  return NodeIdFromScadaString(text);
}

std::optional<ByteString> HexDecode(std::string_view text) {
  if (text.size() % 2 != 0) {
    return std::nullopt;
  }

  auto hex_value = [](char ch) -> std::optional<char> {
    if (ch >= '0' && ch <= '9') {
      return ch - '0';
    }
    if (ch >= 'A' && ch <= 'F') {
      return ch - 'A' + 10;
    }
    if (ch >= 'a' && ch <= 'f') {
      return ch - 'a' + 10;
    }
    return std::nullopt;
  };

  ByteString result;
  result.reserve(text.size() / 2);
  for (size_t i = 0; i < text.size(); i += 2) {
    auto high = hex_value(text[i]);
    auto low = hex_value(text[i + 1]);
    if (!high || !low) {
      return std::nullopt;
    }
    result.push_back(static_cast<char>((*high << 4) | *low));
  }
  return result;
}

QualifiedName ReadQualifiedName(pugi::xml_node xml_node, const char* prefix) {
  const auto name_attr =
      xml_node.attribute(std::format("{}Name", prefix).c_str());
  if (!name_attr) {
    return {};
  }

  return {name_attr.as_string(),
          static_cast<NamespaceIndex>(
              xml_node.attribute(std::format("{}Namespace", prefix).c_str())
                  .as_uint())};
}

template <typename T>
std::optional<T> ParseInteger(std::string_view text) {
  T value{};
  auto [ptr, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || ptr != text.data() + text.size()) {
    return std::nullopt;
  }
  return value;
}

template <typename T>
std::optional<Variant> ParseIntegerVariant(std::string_view text) {
  if (auto value = ParseInteger<T>(text)) {
    return Variant{*value};
  }
  return std::nullopt;
}

std::optional<Variant> ReadScalarVariant(Variant::Type type,
                                         std::string_view text) {
  switch (type) {
    case Variant::EMPTY:
      return Variant{};
    case Variant::BOOL:
      return Variant{text == "true" || text == "1"};
    case Variant::INT8:
      return ParseIntegerVariant<Int8>(text);
    case Variant::UINT8:
      return ParseIntegerVariant<UInt8>(text);
    case Variant::INT16:
      return ParseIntegerVariant<Int16>(text);
    case Variant::UINT16:
      return ParseIntegerVariant<UInt16>(text);
    case Variant::INT32:
      return ParseIntegerVariant<Int32>(text);
    case Variant::UINT32:
      return ParseIntegerVariant<UInt32>(text);
    case Variant::INT64:
      return ParseIntegerVariant<Int64>(text);
    case Variant::UINT64:
      return ParseIntegerVariant<UInt64>(text);
    case Variant::DOUBLE: {
      double value = 0;
      const auto* begin = text.data();
      const auto* end = begin + text.size();
      const auto result = std::from_chars(begin, end, value);
      if (result.ec == std::errc{} && result.ptr == end) {
        return Variant{value};
      }
      return std::nullopt;
    }
    case Variant::BYTE_STRING:
      if (auto value = HexDecode(text)) {
        return Variant{std::move(*value)};
      }
      return std::nullopt;
    case Variant::STRING:
      return Variant{String{text}};
    case Variant::LOCALIZED_TEXT:
      return Variant{FromUtf8(text)};
    case Variant::NODE_ID:
      return Variant{ParseNodeId(text)};
    case Variant::DATE_TIME:
      if (auto value = ParseInteger<int64_t>(text)) {
        return Variant{base::DecodeWireTime(*value)};
      }
      return std::nullopt;
    default:
      return std::nullopt;
  }
}

std::optional<Variant> ReadArrayVariant(Variant::Type type,
                                        pugi::xml_node xml_node) {
  switch (type) {
    case Variant::STRING: {
      std::vector<String> values;
      for (auto value_node : xml_node.children(kValueTag)) {
        values.emplace_back(value_node.text().as_string());
      }
      return Variant{std::move(values)};
    }
    case Variant::BYTE_STRING: {
      std::vector<ByteString> values;
      for (auto value_node : xml_node.children(kValueTag)) {
        auto value = HexDecode(value_node.text().as_string());
        if (!value) {
          return std::nullopt;
        }
        values.emplace_back(std::move(*value));
      }
      return Variant{std::move(values)};
    }
    case Variant::LOCALIZED_TEXT: {
      std::vector<LocalizedText> values;
      for (auto value_node : xml_node.children(kValueTag)) {
        values.emplace_back(FromUtf8(value_node.text().as_string()));
      }
      return Variant{std::move(values)};
    }
    case Variant::NODE_ID: {
      std::vector<NodeId> values;
      for (auto value_node : xml_node.children(kValueTag)) {
        values.emplace_back(ParseNodeId(value_node.text().as_string()));
      }
      return Variant{std::move(values)};
    }
    default:
      return std::nullopt;
  }
}

Status ReadVariant(pugi::xml_node xml_node, Variant& value) {
  auto type = ParseVariantType(xml_node.attribute("type").as_string());
  if (!type) {
    return StatusCode::Bad_WrongTypeId;
  }

  std::optional<Variant> parsed =
      xml_node.attribute("array").as_bool()
          ? ReadArrayVariant(*type, xml_node)
          : ReadScalarVariant(*type, xml_node.text().as_string());
  if (!parsed) {
    return StatusCode::Bad_CantParseString;
  }

  value = std::move(*parsed);
  return OkStatus();
}

// Reads the ValueRank and ArrayDimensions a <Node> or <UAVariable>/
// <UAVariableType> element declares, under the given attribute names, into
// `attributes`. An absent ValueRank stays unset rather than becoming the
// UANodeSet schema's default Scalar, so the attribute service can still derive
// it from the value; the vendor nodesets omit it. Refuses text that does not
// parse, a rank below ScalarOrOneDimension (-3), and dimensions whose count is
// not the rank. The dimensions are a comma-separated list, as the UANodeSet
// schema's ArrayDimensions type has them,
// https://github.com/OPCFoundation/UA-Nodeset/blob/latest/Schema/UANodeSet.xsd;
// the ranks are OPC UA Part 3 §5.6.2 Variable NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2
Status ReadValueRank(pugi::xml_node xml_node,
                     const char* value_rank_name,
                     const char* array_dimensions_name,
                     NodeAttributes& attributes) {
  constexpr Int32 kScalarOrOneDimension = -3;

  if (auto value_rank = xml_node.attribute(value_rank_name)) {
    attributes.value_rank = ParseInteger<Int32>(value_rank.as_string());
    if (!attributes.value_rank ||
        *attributes.value_rank < kScalarOrOneDimension) {
      return StatusCode::Bad_CantParseString;
    }
  }

  const std::string_view text =
      xml_node.attribute(array_dimensions_name).as_string();
  if (text.empty()) {
    return OkStatus();
  }
  for (auto part : text | std::views::split(',')) {
    const auto length =
        ParseInteger<UInt32>(std::string_view{part.begin(), part.end()});
    if (!length) {
      return StatusCode::Bad_CantParseString;
    }
    attributes.array_dimensions.push_back(*length);
  }
  if (!attributes.value_rank || *attributes.value_rank <= 0 ||
      attributes.array_dimensions.size() !=
          static_cast<size_t>(*attributes.value_rank)) {
    return StatusCode::Bad_CantParseString;
  }
  return OkStatus();
}

Status ReadNodeState(pugi::xml_node node, NodeState& node_state) {
  node_state.node_id = ParseNodeId(node.attribute("id").as_string());
  if (node_state.node_id.is_null()) {
    return StatusCode::Bad_WrongNodeId;
  }

  auto node_class = ParseNodeClass(node.attribute("class").as_string());
  if (!node_class) {
    return StatusCode::Bad_WrongNodeClass;
  }
  node_state.node_class = *node_class;

  node_state.type_definition_id =
      ParseNodeId(node.attribute("typeDefinition").as_string());
  node_state.parent_id = ParseNodeId(node.attribute("parent").as_string());
  node_state.reference_type_id =
      ParseNodeId(node.attribute("parentReference").as_string());
  node_state.supertype_id =
      ParseNodeId(node.attribute("supertype").as_string());
  node_state.attributes.browse_name = ReadQualifiedName(node, "browse");
  // A translated node has `<DisplayName Locale="…">` children, written as in
  // UANodeSet2; one with a single name keeps it in the attribute.
  node_state.attributes.display_name =
      node.child("DisplayName")
          ? uanodeset::ReadLocalizedTexts(node, "DisplayName")
          : LocalizedText{FromUtf8(node.attribute("displayName").as_string())};
  node_state.attributes.inverse_name =
      FromUtf8(node.attribute("inverseName").as_string());
  node_state.attributes.data_type =
      ParseNodeId(node.attribute("dataType").as_string());
  if (auto status = ReadValueRank(node, "valueRank", "arrayDimensions",
                                  node_state.attributes);
      !status) {
    return status;
  }

  if (auto value_node = node.child("AttributeValue")) {
    Variant value;
    auto status = ReadVariant(value_node, value);
    if (!status) {
      return status;
    }
    node_state.attributes.value = std::move(value);
  }

  for (auto property_node : node.children(kPropertyTag)) {
    auto property_id = ParseNodeId(property_node.attribute("id").as_string());
    if (property_id.is_null()) {
      return StatusCode::Bad_WrongPropertyId;
    }

    Variant value;
    auto status = ReadVariant(property_node, value);
    if (!status) {
      return status;
    }
    node_state.properties.emplace_back(std::move(property_id),
                                       std::move(value));
  }

  for (auto reference_node : node.children(kReferenceTag)) {
    auto target_class =
        ParseNodeClass(reference_node.attribute("targetClass").as_string());
    if (!target_class) {
      return StatusCode::Bad_WrongNodeClass;
    }

    node_state.references.emplace_back(ReferenceDescription{
        .reference_type_id =
            ParseNodeId(reference_node.attribute("type").as_string()),
        .forward = reference_node.attribute("forward").as_bool(true),
        .node_id = ParseNodeId(reference_node.attribute("target").as_string()),
        .node_class = *target_class});
  }

  return OkStatus();
}

// Reads every <Node> element from a parsed document, appending the decoded
// NodeStates to `out`. Multiple documents can be parsed into a single vector so
// they are materialized together (see ApplyNodeStates /
// LoadStaticAddressSpace).
Status ParseNodeStates(const pugi::xml_document& document,
                       std::vector<NodeState>& out) {
  auto root = document.child(kRootTag);
  if (!root) {
    return StatusCode::Bad_CantParseString;
  }

  for (auto node : root.children(kNodeTag)) {
    auto& node_state = out.emplace_back();
    auto status = ReadNodeState(node, node_state);
    if (!status) {
      return status;
    }
  }
  return OkStatus();
}

// The per-node parsers recognize only the namespace-0 container references
// (HasComponent/HasProperty/Organizes) as parent edges, so an instance node
// parented through a model-defined hierarchical ReferenceType (e.g. a
// HasComponent subtype declared in the same nodeset) arrives with a null
// parent and the edge left in `references`. Resolve the ReferenceType
// hierarchy from the parsed states themselves and promote the first inverse
// hierarchical reference into the parent slot, so the node factory (which
// requires a parent for instance nodes) can materialize it. OPC UA Part 3
// §7.3: HierarchicalReferences span the containment hierarchy,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/7.3
void PromoteHierarchicalParents(std::vector<NodeState>& node_states) {
  std::unordered_map<NodeId, NodeId> supertype_by_reference_type;
  for (const auto& node_state : node_states) {
    if (node_state.node_class == NodeClass::ReferenceType) {
      supertype_by_reference_type.emplace(node_state.node_id,
                                          node_state.supertype_id);
    }
  }

  auto is_hierarchical = [&](const NodeId& reference_type_id) {
    NodeId current = reference_type_id;
    // Depth bound guards against a malformed cyclic supertype chain.
    for (int depth = 0; depth < 64 && !current.is_null(); ++depth) {
      if (current == id::HierarchicalReferences) {
        return true;
      }
      auto it = supertype_by_reference_type.find(current);
      if (it == supertype_by_reference_type.end()) {
        return false;
      }
      current = it->second;
    }
    return false;
  };

  for (auto& node_state : node_states) {
    if (!node_state.parent_id.is_null() ||
        IsTypeDefinition(node_state.node_class)) {
      continue;
    }
    auto it = std::ranges::find_if(
        node_state.references, [&](const ReferenceDescription& reference) {
          return !reference.forward &&
                 is_hierarchical(reference.reference_type_id);
        });
    if (it == node_state.references.end()) {
      continue;
    }
    node_state.parent_id = it->node_id;
    node_state.reference_type_id = it->reference_type_id;
    node_state.references.erase(it);
  }
}

// Materializes parsed NodeStates into the address space: first creates every
// node, then resolves supertype and reference links. Resolution runs only after
// all nodes exist, so references may target nodes parsed from any input file —
// this lets a static address space be split across multiple files without
// regard to inter-file ordering.
Status ApplyNodeStates(std::vector<NodeState> node_states,
                       MutableAddressSpace& address_space,
                       NodeFactory& node_factory) {
  PromoteHierarchicalParents(node_states);
  SortNodesHierarchically(node_states);

  for (const auto& node_state : node_states) {
    if (Node* existing = address_space.GetMutableNode(node_state.node_id)) {
      // Creating a typed instance materializes its type's properties under
      // nested ids (CreateMissingProperties), carrying the declaration's value.
      // A document that also declares one of them states the instance's own
      // value, which must win over that default -- the configuration transfer
      // object's ClientProcessingTimeout read null until it did.
      // The same goes for a value rank it declares, and for a translated name:
      // the folders `StandardAddressSpace` makes are named in one language.
      if (IsSpecialLocale(node_state.attributes.display_name.locale)) {
        existing->SetDisplayName(node_state.attributes.display_name);
      }
      if (auto* variable = AsVariable(existing)) {
        if (node_state.attributes.value.has_value()) {
          variable->SetValue(DataValue{
              *node_state.attributes.value, {}, kNullTime, kNullTime});
        }
        if (node_state.attributes.value_rank.has_value()) {
          variable->SetValueRank(node_state.attributes.value_rank,
                                 node_state.attributes.array_dimensions);
        }
      }
      continue;
    }

    NodeState create_state = node_state;
    create_state.properties.clear();
    auto [status, node] = node_factory.CreateNode(create_state);
    if (!status) {
      return status;
    }
  }

  for (const auto& node_state : node_states) {
    if (!node_state.supertype_id.is_null()) {
      auto* supertype = address_space.GetNode(node_state.supertype_id);
      if (!supertype) {
        return StatusCode::Bad_WrongTypeId;
      }
      if (!FindReference(*supertype, id::HasSubtype, true,
                         node_state.node_id)) {
        AddReference(address_space, id::HasSubtype, node_state.supertype_id,
                     node_state.node_id);
      }
    }

    for (const auto& reference : node_state.references) {
      const auto& source_id =
          reference.forward ? node_state.node_id : reference.node_id;
      const auto& target_id =
          reference.forward ? reference.node_id : node_state.node_id;
      auto* source = address_space.GetNode(source_id);
      if (!source) {
        return StatusCode::Bad_WrongNodeId;
      }
      if (!FindReference(*source, reference.reference_type_id, true,
                         target_id)) {
        AddReference(address_space, reference.reference_type_id, source_id,
                     target_id);
      }
    }
  }

  return OkStatus();
}

Status LoadAddressSpaceXmlDocument(const pugi::xml_document& document,
                                   MutableAddressSpace& address_space,
                                   NodeFactory& node_factory) {
  std::vector<NodeState> node_states;
  if (auto status = ParseNodeStates(document, node_states); !status) {
    return status;
  }
  return ApplyNodeStates(std::move(node_states), address_space, node_factory);
}

// ---------------------------------------------------------------------------
// OPC UA UANodeSet2 parsing (http://opcfoundation.org/UA/2011/03/UANodeSet.xsd,
// OPC UA Part 6). Produces the same NodeState vector as the custom parser above
// so materialization (ApplyNodeStates) is shared. See
// common/model/docs/uanodeset-migration.md.
// ---------------------------------------------------------------------------

constexpr char kUaRootTag[] = "UANodeSet";

// Standard namespace-0 hierarchical/type reference-type numeric ids, used to
// reverse a node's <References> back into the NodeState hierarchy fields.
constexpr NumericId kUaOrganizes = 35;
constexpr NumericId kUaHasTypeDefinition = 40;
constexpr NumericId kUaHasSubtype = 45;
constexpr NumericId kUaHasProperty = 46;
constexpr NumericId kUaHasComponent = 47;

std::optional<NodeClass> ParseUaElementClass(std::string_view tag) {
  static constexpr std::pair<std::string_view, NodeClass> kValues[] = {
      {"UAObject", NodeClass::Object},
      {"UAVariable", NodeClass::Variable},
      {"UAMethod", NodeClass::Method},
      {"UAView", NodeClass::View},
      {"UAObjectType", NodeClass::ObjectType},
      {"UAVariableType", NodeClass::VariableType},
      {"UADataType", NodeClass::DataType},
      {"UAReferenceType", NodeClass::ReferenceType},
  };
  for (auto [name, value] : kValues) {
    if (tag == name) {
      return value;
    }
  }
  return std::nullopt;
}

Status ReadUaNodeState(pugi::xml_node node,
                       const uanodeset::NamespaceTable& namespaces,
                       const uanodeset::AliasMap& aliases,
                       NodeState& node_state) {
  auto node_class = ParseUaElementClass(node.name());
  if (!node_class) {
    return StatusCode::Bad_WrongNodeClass;
  }
  node_state.node_class = *node_class;

  const auto node_id = uanodeset::ParseNodeIdText(
      node.attribute("NodeId").as_string(), namespaces, aliases);
  const auto browse_name = uanodeset::ParseQualifiedNameText(
      node.attribute("BrowseName").as_string(), namespaces);
  if (!node_id || !browse_name) {
    return StatusCode::Bad_WrongNodeId;
  }
  node_state.node_id = *node_id;
  node_state.attributes.browse_name = *browse_name;
  node_state.attributes.display_name =
      uanodeset::ReadLocalizedTexts(node, "DisplayName");
  // OPC UA Part 3 §5.3.2: the InverseName attribute of a non-symmetric
  // ReferenceType,
  // https://reference.opcfoundation.org/Core/Part3/v105/docs/5.3.2
  if (node_state.node_class == NodeClass::ReferenceType) {
    node_state.attributes.inverse_name =
        uanodeset::ReadLocalizedTexts(node, "InverseName");
  }
  if (auto data_type = node.attribute("DataType")) {
    const auto data_type_id =
        uanodeset::ParseNodeIdText(data_type.as_string(), namespaces, aliases);
    if (!data_type_id) {
      return StatusCode::Bad_WrongNodeId;
    }
    node_state.attributes.data_type = *data_type_id;
  }
  if (auto status = ReadValueRank(node, "ValueRank", "ArrayDimensions",
                                  node_state.attributes);
      !status) {
    return status;
  }
  // A value that does not decode is a defect in the model file, and is
  // refused rather than dropped: the node would otherwise load with no value
  // and nothing would say why.
  if (auto value_node = node.child("Value")) {
    auto value = uanodeset::ReadValue(value_node, namespaces, aliases);
    if (!value) {
      return StatusCode::Bad_CantParseString;
    }
    node_state.attributes.value = std::move(*value);
  }

  // Reverse the reference set into the NodeState hierarchy fields (matching the
  // custom parser's shape), leaving everything else in `references`.
  for (auto reference : node.child("References").children("Reference")) {
    const auto parsed_reference_type = uanodeset::ParseNodeIdText(
        reference.attribute("ReferenceType").as_string(), namespaces, aliases);
    const auto parsed_target = uanodeset::ParseNodeIdText(
        reference.child_value(), namespaces, aliases);
    if (!parsed_reference_type || !parsed_target) {
      return StatusCode::Bad_WrongNodeId;
    }
    NodeId reference_type_id = *parsed_reference_type;
    NodeId target = *parsed_target;
    const bool forward = reference.attribute("IsForward").as_bool(true);

    const NumericId ref_num = (reference_type_id.namespace_index() == 0 &&
                               reference_type_id.type() == NodeIdType::Numeric)
                                  ? reference_type_id.numeric_id()
                                  : 0;

    if (!forward && ref_num == kUaHasSubtype) {
      node_state.supertype_id = target;
      node_state.parent_id = target;
      node_state.reference_type_id = std::move(reference_type_id);
    } else if (!forward &&
               (ref_num == kUaHasComponent || ref_num == kUaHasProperty ||
                ref_num == kUaOrganizes)) {
      node_state.parent_id = target;
      node_state.reference_type_id = std::move(reference_type_id);
    } else if (forward && ref_num == kUaHasTypeDefinition) {
      node_state.type_definition_id = target;
    } else {
      node_state.references.emplace_back(ReferenceDescription{
          .reference_type_id = std::move(reference_type_id),
          .forward = forward,
          .node_id = std::move(target),
          .node_class = NodeClass::Object});
    }
  }
  return OkStatus();
}

Status ParseUaNodeStates(const pugi::xml_document& document,
                         std::vector<NodeState>& out) {
  auto root = document.child(kUaRootTag);
  if (!root) {
    return StatusCode::Bad_CantParseString;
  }
  // Every URI but the OPC UA one maps to the SCADA namespace: the model's
  // files carry that one vendor URI, and a URI -> index table for several is
  // the migration doc's Phase 0 item. The configuration codec, which does
  // span namespaces, passes the table instead.
  uanodeset::NamespaceTable namespaces{{}, NamespaceIndexes::SCADA};
  namespaces.AddLocals(root);
  const uanodeset::AliasMap aliases = uanodeset::ReadAliases(root);

  for (auto node : root.children()) {
    if (!ParseUaElementClass(node.name())) {
      continue;  // NamespaceUris, Models, Aliases, etc.
    }
    auto& node_state = out.emplace_back();
    if (auto status = ReadUaNodeState(node, namespaces, aliases, node_state);
        !status) {
      return status;
    }
  }
  return OkStatus();
}

}  // namespace

Status LoadAddressSpaceXml(const std::filesystem::path& path,
                           MutableAddressSpace& address_space,
                           NodeFactory& node_factory) {
  pugi::xml_document document;
  const auto path_string = path.string();
  auto result = document.load_file(path_string.c_str());
  if (!result) {
    return StatusCode::Bad_CantParseString;
  }

  return LoadAddressSpaceXmlDocument(document, address_space, node_factory);
}

Status LoadStaticAddressSpace(std::span<const std::filesystem::path> paths,
                              MutableAddressSpace& address_space,
                              NodeFactory& node_factory) {
  // Parse every file into one NodeState set, then materialize it once so
  // references that cross file boundaries (e.g. a protocol type whose supertype
  // lives in another partition) resolve regardless of load order. Each file's
  // format (repo-owned scada-node-state-v1 or standard UANodeSet2) is detected
  // from its root element, so the two coexist during the migration.
  std::vector<NodeState> node_states;
  for (const auto& path : paths) {
    pugi::xml_document document;
    const auto path_string = path.string();
    if (!document.load_file(path_string.c_str())) {
      return StatusCode::Bad_CantParseString;
    }
    const Status status = document.child(kUaRootTag)
                              ? ParseUaNodeStates(document, node_states)
                              : ParseNodeStates(document, node_states);
    if (!status) {
      return status;
    }
  }
  return ApplyNodeStates(std::move(node_states), address_space, node_factory);
}

Status LoadUANodeSetXml(const std::filesystem::path& path,
                        MutableAddressSpace& address_space,
                        NodeFactory& node_factory) {
  pugi::xml_document document;
  const auto path_string = path.string();
  if (!document.load_file(path_string.c_str())) {
    return StatusCode::Bad_CantParseString;
  }
  std::vector<NodeState> node_states;
  if (auto status = ParseUaNodeStates(document, node_states); !status) {
    return status;
  }
  return ApplyNodeStates(std::move(node_states), address_space, node_factory);
}

Status LoadStaticUANodeSet(std::span<const std::filesystem::path> paths,
                           MutableAddressSpace& address_space,
                           NodeFactory& node_factory) {
  std::vector<NodeState> node_states;
  for (const auto& path : paths) {
    pugi::xml_document document;
    const auto path_string = path.string();
    if (!document.load_file(path_string.c_str())) {
      return StatusCode::Bad_CantParseString;
    }
    if (auto status = ParseUaNodeStates(document, node_states); !status) {
      return status;
    }
  }
  return ApplyNodeStates(std::move(node_states), address_space, node_factory);
}

Status LoadStaticNodesets(std::span<const std::filesystem::path> paths,
                          MutableAddressSpace& address_space,
                          NodeFactory& node_factory) {
  // LoadStaticAddressSpace already auto-detects each file's format; this name
  // is kept as the intent-revealing entry point for mixed custom + UANodeSet2
  // sets.
  return LoadStaticAddressSpace(paths, address_space, node_factory);
}

}  // namespace scada
