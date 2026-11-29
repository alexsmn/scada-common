#pragma once

#include "scada/node_id.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace scada {

// Normal nodes are not considered nested.
//
// WARNING: This method must be very performant, as a service locator may invoke
// it for each requested node.
//
// TODO: Return `std::optional<std::string_view>` instead of `bool`.
bool IsNestedNodeId(const scada::NodeId& node_id,
                    scada::NodeId& parent_id,
                    std::string_view& nested_name);

inline bool IsNestedNodeId(const scada::NodeId& node_id) {
  scada::NodeId parent_id;
  std::string_view nested_name;
  return IsNestedNodeId(node_id, parent_id, nested_name);
}

bool GetRootNestedNodeId(const scada::NodeId& node_id,
                         scada::NodeId& parent_id,
                         std::string_view& nested_name);

// `nested_name` must not be empty.
scada::NodeId MakeNestedNodeId(const scada::NodeId& parent_id,
                               std::string_view nested_name);

// `nested_name` must not be empty.
scada::NodeId MakeNestedNodeId(const scada::NodeId& parent_id,
                               std::string_view nested_name,
                               scada::NamespaceIndex namespace_index);

bool GetNestedSubName(const scada::NodeId& node_id,
                      const scada::NodeId& nested_id,
                      std::string_view& nested_name);

scada::NodeId NodeIdFromScadaString(std::string_view scada_string);
std::string NodeIdToScadaString(const scada::NodeId& node_id);

// A connection's index for a namespace URI, or nullopt when it has none
// (DataServices::namespace_index_for_uri_).
using NamespaceIndexForUri =
    std::function<std::optional<scada::NamespaceIndex>(std::string_view uri)>;

// Reads a stored node reference in the OPC UA Part 6 §5.1.12 string form
// (scada/node_id_string.h): `nsu=<uri>;<identifier>`, or a bare identifier
// for namespace 0 (`i=2258`). Returns nullopt when `text` is not in that
// form, so the caller tries its other forms (an alias, `TS.1379`). Returns a
// null NodeId when it is, but names nothing this connection can resolve: a
// URI neither `index_for_uri` nor the model's canonical table knows, or the
// `ns=<n>;` form, whose index belongs to the session that wrote it.
// `index_for_uri` may be empty; the canonical table is then the only one.
std::optional<scada::NodeId> NodeIdFromNodeIdString(
    std::string_view text,
    const NamespaceIndexForUri& index_for_uri);

// A connection's namespace URI for one of its indexes, or nullopt for an index
// it has not handed out (DataServices::namespace_uri_for_index_).
using NamespaceUriForIndex =
    std::function<std::optional<std::string>(scada::NamespaceIndex index)>;

// Writes `node_id` as text to be stored — in a saved workspace, a profile, a
// generated formula — so that it names the same node in a later session. A
// namespace the model has a short name for keeps the `TS.1379` form of
// NodeIdToScadaString, which older Clients read. Any other namespace is
// written in the OPC UA Part 6 §5.1.12 form `nsu=<uri>;<identifier>`, its URI
// from `uri_for_index`, then from the model's canonical table: its `NS<n>`
// form would name the index this session happened to hand out. Falls back to
// NodeIdToScadaString when neither knows the index, and so may be empty for a
// Guid or opaque identifier.
std::string NodeIdToStoredString(const scada::NodeId& node_id,
                                 const NamespaceUriForIndex& uri_for_index);

// A server's index, in a client holding several connections, for one of that
// server's namespace URIs: the server named by `server_uri` as a stored
// reference names it ("svu=", OPC UA Part 6 §5.1.12 Table 6,
// https://reference.opcfoundation.org/Core/Part6/v105/docs/5.1.12); nullopt
// when no connection has that server URI.
using NamespaceIndexForServerUri = std::function<std::optional<
    scada::NamespaceIndex>(std::string_view server_uri, std::string_view uri)>;

// The server URI of the connection that owns `index`, when that is not the
// connection the client signed in to; nullopt for the primary's indexes and
// the shared namespace 0.
using ServerUriForIndex =
    std::function<std::optional<std::string>(scada::NamespaceIndex index)>;

// Everything a stored reference is read and written with. The two server
// lookups are a multi-server client's; empty, a reference naming a server
// ("svu=") names nothing, and none is written.
struct NodeIdLookups {
  NamespaceIndexForUri index_for_uri;
  NamespaceUriForIndex uri_for_index;
  NamespaceIndexForServerUri index_for_server_uri;
  ServerUriForIndex server_uri_for_index;
};

// NodeIdFromNodeIdString with server lookups: `svu=<server>;nsu=<uri>;…`
// resolves through `lookups.index_for_server_uri`; a reference naming a
// server it cannot resolve, a server's namespace 0 (whose instances collide
// across servers) or a server index ("svr=", meaningless without its table)
// gives a null NodeId.
std::optional<scada::NodeId> NodeIdFromNodeIdString(
    std::string_view text,
    const NodeIdLookups& lookups);

// NodeIdToStoredString with server lookups: a node of a connection other than
// the primary is written `svu=<server>;nsu=<uri>;<identifier>`, never in the
// `TS.1379` form, which names the primary's node.
std::string NodeIdToStoredString(const scada::NodeId& node_id,
                                 const NodeIdLookups& lookups);

// NodeIdFromStoredString with server lookups.
scada::NodeId NodeIdFromStoredString(std::string_view text,
                                     const NodeIdLookups& lookups);

// Reads text written by NodeIdToStoredString or NodeIdToScadaString: the Part
// 6 form (NodeIdFromNodeIdString) first, then `TS.1379` and the `NS<n>` form
// files saved before the Part 6 form was written. A null NodeId when the text
// names nothing this connection can resolve.
scada::NodeId NodeIdFromStoredString(std::string_view text,
                                     const NamespaceIndexForUri& index_for_uri);

// Installs the model's namespace-name table into `scada_core` so that
// `scada::NodeIdToLogString` (used by lower layers such as the remote protocol,
// which cannot depend on the model) renders friendly namespace prefixes like
// "SCADA.123" / "USER.5". Call once at startup, next to
// `scada::RegisterPathProvider()`; mirrors that provider-registration pattern.
// Without it, those logs fall back to the numeric "NS<n>" prefix.
void RegisterModelNamespaceResolver();

}  // namespace scada

// Transitional compatibility shim: these node-id utilities historically lived
// at global scope. Expose them there until all callers migrate to `scada::`.
using scada::GetNestedSubName;       // NOLINT(build/namespaces) transitional
using scada::GetRootNestedNodeId;    // NOLINT(build/namespaces) transitional
using scada::IsNestedNodeId;         // NOLINT(build/namespaces) transitional
using scada::MakeNestedNodeId;       // NOLINT(build/namespaces) transitional
using scada::NodeIdFromScadaString;  // NOLINT(build/namespaces) transitional
using scada::NodeIdToScadaString;    // NOLINT(build/namespaces) transitional
