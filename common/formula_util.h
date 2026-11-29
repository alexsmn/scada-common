#pragma once

#include "model/node_id_util.h"
#include "scada/node_id.h"

#include <string>
#include <string_view>

std::string GetFormulaSingleName(std::string_view formula);
scada::NodeId GetFormulaSingleNodeId(std::string_view formula);

// GetFormulaSingleNodeId, also reading a single name in the OPC UA Part 6
// §5.1.12 form `{nsu=<uri>;<identifier>}`
// (https://reference.opcfoundation.org/Core/Part6/v105/docs/5.1.12): its index
// comes from `index_for_uri`, then the model's canonical table, and the result
// is null when neither knows the URI. Every other name -- `TS.1379`,
// `NS<n>.…`, an alias, a bare `i=2258` -- resolves exactly as
// GetFormulaSingleNodeId resolves it. `index_for_uri` may be empty.
scada::NodeId GetFormulaSingleNodeId(
    std::string_view formula,
    const scada::NamespaceIndexForUri& index_for_uri);
// GetFormulaSingleNodeId with server lookups: a single name naming its server
// (`{svu=<server>;nsu=<uri>;…}`) resolves through them as well
// (scada::NodeIdLookups).
scada::NodeId GetFormulaSingleNodeId(std::string_view formula,
                                     const scada::NodeIdLookups& lookups);

std::string MakeNodeIdFormula(const scada::NodeId& id);

// A formula naming `id` that may be stored: NodeIdToStoredString's text,
// braced when it is the OPC UA Part 6 form (`{nsu=<uri>;s=Plant.Temperature}`)
// and otherwise exactly MakeNodeIdFormula(id). Never braces a string
// identifier holding `}`, which would end the operand early: that gives an
// empty formula, as an unsupported identifier type does.
std::string MakeStoredNodeIdFormula(
    const scada::NodeId& id,
    const scada::NamespaceUriForIndex& uri_for_index);

// MakeStoredNodeIdFormula with server lookups: a node of a connection other
// than the primary is written `{svu=<server>;nsu=<uri>;…}`.
std::string MakeStoredNodeIdFormula(const scada::NodeId& id,
                                    const scada::NodeIdLookups& lookups);

// Rewrites the node references in a formula, or in a bare node reference, for
// storage: each one in a namespace the model has no short name for -- written
// `NS<n>.…` this session, `n` being an index only this session gave -- becomes
// the Part 6 `nsu=` form. A reference is the whole text when it is a single
// name (after an optional leading `=`, as a sheet cell has), and each braced
// operand otherwise; an unbraced `NS<n>.…` inside a larger expression is left
// as written. Everything else is kept byte for byte.
std::string FormulaReferencesToStored(
    std::string_view formula,
    const scada::NamespaceUriForIndex& uri_for_index);

// FormulaReferencesToStored with server lookups: a reference to a node of a
// connection other than the primary is stored naming its server, whatever its
// namespace (`svu=<server>;nsu=<uri>;…`), since `TS.1379` names the
// primary's node.
std::string FormulaReferencesToStored(std::string_view formula,
                                      const scada::NodeIdLookups& lookups);

// The inverse of FormulaReferencesToStored, for a formula read back from
// storage: each `nsu=` reference to a namespace the model has no short name
// for becomes this session's `NS<n>.…` form, which every reader of a window
// item takes. A reference written in any other form, or naming nothing this
// connection can resolve, is kept as written.
std::string FormulaReferencesFromStored(
    std::string_view formula,
    const scada::NamespaceIndexForUri& index_for_uri);

// FormulaReferencesFromStored with server lookups: a reference naming its
// server becomes this session's `NS<n>.…` form for that server's namespace.
std::string FormulaReferencesFromStored(std::string_view formula,
                                        const scada::NodeIdLookups& lookups);

std::string_view GetParentGroupChannelPath(std::string_view path);
