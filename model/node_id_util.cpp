#include "node_id_util.h"

#include <algorithm>
#include <format>

#include "base/no_destructor.h"
#include "model/data_items_node_ids.h"
#include "model/namespace_uris.h"
#include "model/namespaces.h"
#include "scada/node_id_log.h"
#include "scada/node_id_string.h"
#include <boost/algorithm/string/predicate.hpp>

#if defined(SCADA_USE_CORE_MODULE)
// Modules-pilot consumer (SCADA_CXX_MODULES=ON): base/scada names come from
// the scada.core facade (which export-imports scada.base). The import sits
// after the textual includes because the reverse order trips an AppleClang
// 21 declaration-merging bug in libc++.
import scada.core;
#else
#include "base/check.h"
#include "base/format.h"
#endif

namespace {

const std::pair<std::string_view, scada::NodeId> kPredefinedScadaStrings[] = {
    {"Server!CPU", scada::data_items::id::Statistics_TotalCPUUsage},
    {"Server!Mem", scada::data_items::id::Statistics_TotalMemoryUsage},
    {"Server!PCPU", scada::data_items::id::Statistics_ServerCPUUsage},
    {"Server!PMem", scada::data_items::id::Statistics_ServerMemoryUsage},
};

scada::NodeId NodeIdFromPredefinedScadaString(std::string_view scada_string) {
  auto i = std::ranges::find(kPredefinedScadaStrings, scada_string,
                             [](const auto& p) { return p.first; });
  return i != std::cend(kPredefinedScadaStrings) ? i->second : scada::NodeId{};
}

std::string_view NodeIdToPredefinedScadaString(const scada::NodeId& node_id) {
  auto i = std::ranges::find(kPredefinedScadaStrings, node_id,
                             [](const auto& p) { return p.second; });
  return i != std::cend(kPredefinedScadaStrings) ? i->first
                                                 : std::string_view{};
}

}  // namespace

namespace scada {

bool IsNestedNodeId(const scada::NodeId& node_id,
                    scada::NodeId& parent_id,
                    std::string_view& nested_name) {
  if (node_id.type() != scada::NodeIdType::String)
    return false;

  const std::string_view string_id = node_id.string_id();
  const auto p = string_id.find_last_of('!');
  if (p == std::string::npos)
    return false;

  const bool is_topmost_parent = string_id.find('!') == p;
  std::string_view parent_string_id = string_id.substr(0, p);
  auto parent_namespace_index = node_id.namespace_index();

  // Parent can have optional namespace specification.
  if (auto np = parent_string_id.find(':'); np != parent_string_id.npos) {
    int pni = FindNamespaceIndexByName(parent_string_id.substr(0, np));
    if (pni == -1)
      return false;
    parent_namespace_index = static_cast<scada::NamespaceIndex>(pni);
    parent_string_id = parent_string_id.substr(np + 1);
  }

  // The topmost parent node ID can be a number or a string. Next levels are
  // always strings, since they have to contain the `!` separator.
  if (is_topmost_parent) {
    scada::NumericId parent_numeric_id = 0;
    if (Parse(parent_string_id, parent_numeric_id)) {
      parent_id = scada::NodeId{parent_numeric_id, parent_namespace_index};
    } else {
      parent_id =
          scada::NodeId{std::string{parent_string_id}, parent_namespace_index};
    }
  } else {
    parent_id =
        scada::NodeId{scada::String{parent_string_id}, parent_namespace_index};
  }

  nested_name = string_id.substr(p + 1);

  // Check missing nested name, e.g. `123!`.
  return !nested_name.empty();
}

bool GetRootNestedNodeId(const scada::NodeId& node_id,
                         scada::NodeId& parent_id,
                         std::string_view& nested_name) {
  if (!IsNestedNodeId(node_id, parent_id, nested_name))
    return false;

  scada::NodeId next_parent_id;
  std::string_view next_nested_name;
  while (IsNestedNodeId(parent_id, next_parent_id, next_nested_name)) {
    parent_id = std::move(next_parent_id);
    nested_name = next_nested_name;
  }

  return true;
}

scada::NodeId MakeNestedNodeId(const scada::NodeId& parent_id,
                               std::string_view nested_name) {
  return MakeNestedNodeId(parent_id, nested_name, parent_id.namespace_index());
}

scada::NodeId MakeNestedNodeId(const scada::NodeId& parent_id,
                               std::string_view nested_name,
                               scada::NamespaceIndex namespace_index) {
  base::Check(!parent_id.is_null());
  base::Check(!nested_name.empty());

  if (parent_id.is_null() || nested_name.empty()) {
    return {};
  }

  auto parent_namespace = namespace_index != parent_id.namespace_index()
                              ? std::format("{}:", parent_id.namespace_index())
                              : std::string{};
  auto parent_identifier = parent_id.type() == scada::NodeIdType::Numeric
                               ? std::format("{}", parent_id.numeric_id())
                               : std::string{parent_id.string_id()};
  auto identifier =
      std::format("{}{}!{}", parent_namespace, parent_identifier, nested_name);

  return scada::NodeId{std::move(identifier), namespace_index};
}

bool GetNestedSubName(const scada::NodeId& node_id,
                      const scada::NodeId& nested_id,
                      std::string_view& nested_name) {
  // For backward compatibility.
  if (node_id == nested_id) {
    nested_name = {};
    return true;
  }

  scada::NodeId parent_id;
  if (!IsNestedNodeId(node_id, parent_id, nested_name))
    return false;

  return parent_id == nested_id;
}

std::string NodeIdToScadaString(const scada::NodeId& node_id) {
  if (auto predefined_scada_string = NodeIdToPredefinedScadaString(node_id);
      !predefined_scada_string.empty())
    return std::string{predefined_scada_string};

  std::string namespace_name =
      std::string{GetNamespaceName(node_id.namespace_index())};
  if (namespace_name.empty()) {
    namespace_name = std::format("NS{}", node_id.namespace_index());
  }

  std::string identifier;

  switch (node_id.type()) {
    case scada::NodeIdType::Numeric:
      identifier = std::format("{}", node_id.numeric_id());
      break;

    case scada::NodeIdType::String:
      identifier = node_id.string_id();
      break;

    default:
      // Opaque identifiers have no scada-string form; callers treat an
      // empty result as unsupported.
      return {};
  }

  return std::format("{}.{}", namespace_name, identifier);
}

scada::NodeId NodeIdFromScadaString(std::string_view scada_string) {
  if (auto node_id = NodeIdFromPredefinedScadaString(scada_string);
      !node_id.is_null())
    return node_id;

  const auto p = scada_string.find('.');
  if (p == std::string_view::npos)
    return scada::NodeId{};

  const auto namespace_name = scada_string.substr(0, p);
  int namespace_index = FindNamespaceIndexByName(namespace_name);
  if (namespace_index == -1) {
    if (!boost::istarts_with(namespace_name, "NS")) {
      return scada::NodeId{};
    }
    if (!Parse(namespace_name.substr(2), namespace_index)) {
      return scada::NodeId{};
    }
  }

  const auto& identifier = scada_string.substr(p + 1);

  if (identifier.find('!') != std::string_view::npos) {
    return scada::NodeId{std::string{identifier},
                         static_cast<scada::NamespaceIndex>(namespace_index)};
  }

  scada::NumericId numeric_id = 0;
  if (!Parse(identifier, numeric_id)) {
    return scada::NodeId{std::string{identifier},
                         static_cast<scada::NamespaceIndex>(namespace_index)};
  }

  return scada::NodeId{numeric_id,
                       static_cast<scada::NamespaceIndex>(namespace_index)};
}

namespace {

// The canonical index for `uri`, or nullopt: the model's own namespaces, which
// a backend that does not remap (the native protocol) numbers the same way.
std::optional<NamespaceIndex> CanonicalNamespaceIndex(std::string_view uri) {
  static const base::NoDestructor<std::vector<std::string>> uris{
      model::GetCanonicalNamespaceUris()};
  const auto it = std::ranges::find(*uris, uri);
  if (it == uris->end())
    return std::nullopt;
  return static_cast<NamespaceIndex>(it - uris->begin());
}

// The canonical URI for `index`, or nullopt past the end of the model's table.
std::optional<std::string> CanonicalNamespaceUri(NamespaceIndex index) {
  static const base::NoDestructor<std::vector<std::string>> uris{
      model::GetCanonicalNamespaceUris()};
  if (index >= uris->size())
    return std::nullopt;
  return (*uris)[index];
}

}  // namespace

std::string NodeIdToStoredString(const scada::NodeId& node_id,
                                 const NamespaceUriForIndex& uri_for_index) {
  return NodeIdToStoredString(node_id,
                              NodeIdLookups{.uri_for_index = uri_for_index});
}

std::string NodeIdToStoredString(const scada::NodeId& node_id,
                                 const NodeIdLookups& lookups) {
  const NamespaceUriForIndex& uri_for_index = lookups.uri_for_index;
  if (lookups.server_uri_for_index) {
    if (std::optional<std::string> server =
            lookups.server_uri_for_index(node_id.namespace_index())) {
      std::optional<std::string> uri;
      if (uri_for_index)
        uri = uri_for_index(node_id.namespace_index());
      if (uri && !uri->empty() && !server->empty())
        return FormatNodeIdString(node_id, *uri, *server);
      // A server's node whose URI is unknown cannot be stored by name.
      return NodeIdToScadaString(node_id);
    }
  }
  std::string scada_string = NodeIdToScadaString(node_id);
  if (!scada_string.empty() &&
      (!GetNamespaceName(node_id.namespace_index()).empty() ||
       !NodeIdToPredefinedScadaString(node_id).empty())) {
    return scada_string;
  }
  std::optional<std::string> uri;
  if (uri_for_index)
    uri = uri_for_index(node_id.namespace_index());
  if (!uri)
    uri = CanonicalNamespaceUri(node_id.namespace_index());
  if (!uri || uri->empty())
    return scada_string;
  return FormatNodeIdString(node_id, *uri);
}

scada::NodeId NodeIdFromStoredString(
    std::string_view text,
    const NamespaceIndexForUri& index_for_uri) {
  return NodeIdFromStoredString(text,
                                NodeIdLookups{.index_for_uri = index_for_uri});
}

scada::NodeId NodeIdFromStoredString(std::string_view text,
                                     const NodeIdLookups& lookups) {
  if (std::optional<scada::NodeId> node_id =
          NodeIdFromNodeIdString(text, lookups)) {
    return std::move(*node_id);
  }
  return NodeIdFromScadaString(text);
}

std::optional<scada::NodeId> NodeIdFromNodeIdString(
    std::string_view text,
    const NamespaceIndexForUri& index_for_uri) {
  return NodeIdFromNodeIdString(text,
                                NodeIdLookups{.index_for_uri = index_for_uri});
}

std::optional<scada::NodeId> NodeIdFromNodeIdString(
    std::string_view text,
    const NodeIdLookups& lookups) {
  const NamespaceIndexForUri& index_for_uri = lookups.index_for_uri;
  std::optional<ParsedNodeIdString> parsed = ParseNodeIdString(text);
  if (!parsed)
    return std::nullopt;
  // A server index means something only beside the server table it indexes,
  // which stored text does not carry.
  if (parsed->server_index)
    return scada::NodeId{};
  if (parsed->server_uri) {
    // Namespace 0 instances collide across servers and are not addressable
    // by a plain NodeId; only a namespace the server publishes is.
    if (!parsed->namespace_uri || !lookups.index_for_server_uri)
      return scada::NodeId{};
    const std::optional<NamespaceIndex> index = lookups.index_for_server_uri(
        *parsed->server_uri, *parsed->namespace_uri);
    if (!index)
      return scada::NodeId{};
    parsed->node_id.set_namespace_index(*index);
    return std::move(parsed->node_id);
  }
  if (!parsed->namespace_uri) {
    // The bare form is namespace 0; "ns=<n>;" with n != 0 names an index
    // only the session that wrote it could read.
    if (parsed->node_id.namespace_index() != 0)
      return scada::NodeId{};
    return std::move(parsed->node_id);
  }
  std::optional<NamespaceIndex> index;
  if (index_for_uri)
    index = index_for_uri(*parsed->namespace_uri);
  if (!index)
    index = CanonicalNamespaceIndex(*parsed->namespace_uri);
  if (!index)
    return scada::NodeId{};
  parsed->node_id.set_namespace_index(*index);
  return std::move(parsed->node_id);
}

void RegisterModelNamespaceResolver() {
  scada::SetNamespaceNameResolver(&scada::GetNamespaceName);
}

}  // namespace scada
