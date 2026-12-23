# Migrating the model nodesets to OPC UA UANodeSet2

- **Status:** Implemented (design record) — all phases (0–6) done.
- **Last verified against code:** 2026-12-22, the ValueRank declaration only;
  the rest on 2026-09-26
- **Owns:** the model nodeset format, its invariants (frozen ids, SCADA at
  namespace index 7), the loader/generator contract, and the per-domain split.

Kept as the reference for how the nodesets are shaped and why, since the format
mapping and the frozen-id / load-order invariants below still bind anyone editing
`common/model/nodesets/`. Referenced from `static_nodesets.h`,
`scada_nodeset_namespace_uri_unittest.cpp`, and `common/CLAUDE.md`.

## Why

`common/model/nodesets/*.xml` currently use a bespoke schema,
`<AddressSpace format="scada-node-state-v1">`. It is functional but proprietary:
no OPC UA tool can read or produce it, we hand-maintain a subset of the
namespace-0 base types, and there is no standard versioning/dependency metadata.

OPC UA's standard address-space interchange format is **UANodeSet** (a.k.a.
`*.NodeSet2.xml`), defined by `UANodeSet.xsd`
(`http://opcfoundation.org/UA/2011/03/UANodeSet.xsd`) and specified in **OPC UA
Part 6 (Mappings)** — https://reference.opcfoundation.org/Core/Part6/v105/docs/.
Models are shared as one `NodeSet2.xml` per namespace URI, carrying
`Model`/`RequiredModel` version + dependency metadata (**Part 5** —
https://reference.opcfoundation.org/Core/Part5/), distributed via the OPC
Foundation **UA-Nodeset** repo and **UA Cloud Library**, and consumed by every
OPC UA stack + modeling tool (UA-ModelCompiler, open62541, SiOME, UaModeler, …).

Adopting UANodeSet2 buys interoperability, the official NS0 nodeset for free,
standard versioning/discovery, and off-the-shelf codegen — at the cost of a new
parser and a converter.

## Invariants that must hold (do not regress)

1. **Numeric node-id values are frozen** — they are persisted in user config
   databases. `SCADA.115` → `ns=1;i=115` (file-local) / `ns=7;i=115` (server
   global): the numeric `115` never changes. `NS0.n` → `i=n`.
2. **SCADA stays at global namespace index 7.** UANodeSet uses a *file-local*
   namespace index remapped on load to the server's `NamespaceArray`; the server
   registration must keep the SCADA URI at index 7 so persisted ids resolve.
3. **Generated headers stay identical.** `ModelFrozenIds` + the generator
   round-trip diff remain the gate on any nodeset change.

## Helpful facts (verified in-tree)

- The custom format's numeric ids **already are** the OPC UA numeric ids for
  NS0: `NS0.40`=HasTypeDefinition, `NS0.37`=HasModellingRule, `NS0.45`=HasSubtype,
  `NS0.46`=HasProperty, `NS0.47`=HasComponent, `NS0.35`=Organizes, `NS0.58`=
  BaseObjectType, etc. So conversion is a **syntax transform, not a renumbering**.
- `opcuapp` (third_party) has **no** nodeset loader — the Phase 2 parser is
  bespoke, feeding the existing `common/address_space` `AddressSpace`.
- The loader (`common/address_space/address_space_xml.cpp`, `ReadNodeState` /
  `ApplyNodeStates`) builds a node's reference set from the **union** of:
  - `parent` + `parentReference`  → parent →(refType)→ node (inverse on node)
  - `supertype`                   → supertype →HasSubtype→ node (inverse on node)
  - `typeDefinition`              → node →HasTypeDefinition→ target (forward)
  - explicit `<Reference type= forward= target=>` children
  deduped by (refType, target, direction). `dataType` is a **Variable
  attribute**, not a reference. `<AttributeValue>` is the node's value;
  `<Property>` children carry instance property values.

## Format mapping

| `scada-node-state-v1` | UANodeSet2 |
|---|---|
| `<AddressSpace format="…">` | `<UANodeSet xmlns="…/UANodeSet.xsd">` + `<NamespaceUris>` + `<Aliases>` + `<Models>` |
| `class="ObjectType"` / `Variable` / `DataType` / `ReferenceType` / `Object` / `Method` / `VariableType` / `View` | `<UAObjectType>` / `<UAVariable>` / `<UADataType>` / `<UAReferenceType>` / `<UAObject>` / `<UAMethod>` / `<UAVariableType>` / `<UAView>` |
| `id="NS0.40"` | `NodeId="i=40"` |
| `id="SCADA.115"` | `NodeId="ns=1;i=115"` |
| `browseName="DeviceType"` | `BrowseName="1:DeviceType"` |
| `displayName="…"` | `<DisplayName>…</DisplayName>` |
| `symbolicName="…"` (ours) | `SymbolicName="…"` (**the standard attribute**, used by codegen) |
| `codeNs="…"` (ours) | no standard equivalent → codegen sidecar (see Generator) |
| `parent`+`parentReference`, `supertype`, `typeDefinition`, `<Reference …>` | `<References><Reference ReferenceType="<alias>" IsForward="true|false">ns=…;i=…</Reference>…</References>` (deduped union) |
| `dataType="NS0.1"` | `<UAVariable DataType="Boolean">` (attribute) |
| `valueRank="1"` `arrayDimensions="0"` | `<UAVariable ValueRank="1" ArrayDimensions="0">` (attributes; see below) |
| `<AttributeValue type="Bool">true</AttributeValue>` | `<Value><uax:Boolean>true</uax:Boolean></Value>` |
| — | `<Aliases>`: numeric ref-type/datatype ids → names (HasSubtype=i=45, …) |
| — | `<Models><Model ModelUri Version PublicationDate><RequiredModel …/></Model></Models>` |

**A Variable whose value is served live must declare its rank when it is an
array.** Its node holds an `Empty` placeholder, so nothing else says so, and an
empty-array placeholder would shadow the live value. Both loaders read the
declaration (`ReadValueRank` in `common/address_space/address_space_xml.cpp`)
and refuse one that contradicts itself. An absent one is not read as the
UANodeSet schema's default of -1 (Scalar): the attribute service then derives
the rank from the node's value.

Reference emission convention (matches published nodesets): `HasTypeDefinition`
forward; the inverse hierarchical reference to the parent (`HasComponent` /
`HasProperty` / `Organizes` / `HasSubtype`) with `IsForward="false"`; other owned
references forward.

## Phased plan

### Phase 0 — Decisions (no code)
- **Namespace URIs**: add a `uri` column to `namespaces.csv`. NS0 =
  `http://opcfoundation.org/UA/`; SCADA = a chosen vendor URI (e.g.
  `http://telecontrol.example/SCADA/`). Instance namespaces (USER, config-DB, …)
  only need URIs if they are also modeled.
- **NS0 scope**: import the official `Opc.Ua.NodeSet2.xml` (complete, large) vs.
  keep a **curated UANodeSet subset** of the types actually referenced.
  Recommended: curated subset first.
- **Coexistence**: keep both loaders during Phases 2–4; cut over at Phase 4.

### Phase 1 — One-shot converter + validated sample  ← *this change*
~~`gen/convert_to_uanodeset.py`~~ (retired at Phase 4): transform the custom
XML → UANodeSet2 per the
mapping above (per-class elements, `ns=;i=` ids with file-local namespace,
deduped reference union, aliases, `uax:` value encoding, `Model` metadata).
Emit `Scada.NodeSet2.xml` (the SCADA-namespace nodes) for review and validate it
against `UANodeSet.xsd`. Originals stay in place.

### Phase 2 — UANodeSet2 loader (DONE)
`LoadUANodeSetXml` / `LoadStaticUANodeSet` in `common/address_space/` parse
UANodeSet2 into the **same** `NodeState` vector the custom parser builds and hand
it to the shared `ApplyNodeStates`, so materialization is identical. Each node's
`<References>` are reversed back into the `NodeState` hierarchy fields
(`HasSubtype`→supertype, `HasComponent`/`HasProperty`/`Organizes` inverse→parent,
`HasTypeDefinition` forward→type definition); everything else stays in
`references`. Also added `LoadStaticNodesets`, which auto-detects each file's
format from its root element so custom and UANodeSet2 files can be loaded
together during the transition.

**A/B test** (`address_space_uanodeset_unittest.cpp`, `UANodeSetLoader.
MatchesCustomFormat`): loads the model both ways — custom (all 11 files) vs
`opcua_base.xml` (custom, ns0) + `Scada.Full.NodeSet2.xml` (UANodeSet) — and
asserts the two address spaces are node-for-node identical (294 nodes: class,
browse name, hierarchy, references, values). Passes.

Two behaviors the converter must preserve for a faithful drop-in (both learned
here, both handled):
- **Load order matters.** The factory instantiates a type's properties as nested
  instance nodes only if the type is already built, so a type must precede its
  instances. The converter emits files in the canonical `kScadaStaticNodesetFiles`
  order (scada_core before history, …), not glob order.
- **Browse-name namespace is 0.** The custom format defaults a browse name to
  namespace 0 (no `browseNamespace` attribute), so SCADA nodes carry ns0 browse
  names. The converter preserves that (Phase 5 could normalize browse names to
  the node's namespace, but that changes behavior).

### Phase 3 — Generator update (DONE)
`generate_model_headers.py` is now format-agnostic: `read_symbolic_nodes`
detects each nodeset file's root and reads `symbolicName`/`SymbolicName` +
numeric id from either format. The C++ sub-domain grouping (`devices`,
`data_items`, …) is not an OPC UA concept, so `codeNs` moved out of the XML into
the **`nodesets/code_domains.csv`** sidecar (symbolic-name → domain), read by the
generator for both formats. `namespaces.csv` / `extra_node_ids.csv` unchanged.

Proven byte-identical two ways: the generator's output from the current custom
nodesets equals its output from the converted `Scada.Full.NodeSet2.xml`
(`diff -rq` → identical), and the build (still on the custom nodesets) keeps
`ModelFrozenIds` green. So the generator is ready for the Phase 4 cut-over — only
the input files change, not its output.

### Phase 4 — Cut over (DONE)
> Superseded by Phase 6: the single `Scada.NodeSet2.xml` described here was later
> split into one UANodeSet2 file per C++ domain.

The SCADA model is now ~~`nodesets/Scada.NodeSet2.xml`~~ (standard UANodeSet2;
split per domain at Phase 6); the
10 custom SCADA files are removed. `opcua_base.xml` stays in the repo-owned
format for now (the ns0 base subset; Phase 5 can swap in the official OPC UA
nodeset). `kScadaStaticNodesetFiles` is `{opcua_base.xml, Scada.NodeSet2.xml}`.
`LoadStaticAddressSpace` auto-detects each file's format, so every runtime caller
loads the mixed set unchanged — no caller churn. The generator reads the new SoT
(opcua_base contributes no constants; `Scada.NodeSet2.xml` supplies them via
`SymbolicName` + the sidecar).

The Phase 2 A/B test is replaced by `ScadaAddressSpace.MatchesGolden`: a committed
golden dump (`common/address_space/scada_address_space_golden.txt`) captured from
the original scada-node-state-v1 model, against which the loaded address space is
checked node-for-node. Verified: `ModelFrozenIds`, `ScadaAddressSpace.
MatchesGolden`, `StaticNodesets.ResolveAcrossFiles`, and the server-module
`CoreModuleTest` all pass on the new SoT. The one-shot migration tools
(`convert_to_uanodeset.py`, `seed_from_headers.py`) are retired; git history and
this doc preserve the mapping.

### Phase 5 — Standardize & publish (DONE for the discoverable-model piece)
`Scada.NodeSet2.xml` already carries `Model` metadata (ModelUri, Version,
PublicationDate + a `RequiredModel` on OPC UA). Its ModelUri/NamespaceUri is now
the server's real SCADA namespace URI — `http://telecontrol.ru/opcua/scada`
(`core/scada/proxy_namespace_table.cpp`, `NamespaceIndexes::SCADA`) — instead of
the placeholder, so a tool importing the nodeset and a client browsing the
server agree on the namespace. `ScadaNodesetNamespaceUri.
MatchesServerNamespaceArray` guards against drift between the two.

Runtime discovery already exists: `NamespaceMetadataManager`
(`scada-server-framework/modules/core`) serves the standard
`NamespaceMetadataType` objects under `Server.Namespaces` (Part 5 §6.3.13
*NamespaceMetadataType*), with `NamespaceUri` and `IsNamespaceSubset`, so the
SCADA namespace + URI are already discoverable by clients — no new work needed
there.

Deliberately **not** done (optional, higher cost, lower value here):
- Publishing per-namespace `NamespaceVersion` / `NamespacePublicationDate` from
  the `Model` metadata — only the SCADA namespace has a nodeset, so the data is
  sparse; would extend `NamespaceMetadataManager`. Both are Mandatory on
  `NamespaceMetadataType`, as are `StaticNodeIdTypes`,
  `StaticNumericNodeIdRange` and `StaticStringNodeIdPattern`, none of which is
  served either (Part 5 §6.3.13, Table 22,
  <https://reference.opcfoundation.org/Core/Part5/v105/docs/6.3.13>, verified
  2026-11-21).
- Swapping the repo's curated `opcua_base.xml` for the official
  `Opc.Ua.NodeSet2.xml` — the subset is intentionally minimal; the full nodeset
  would enlarge the runtime address space. `opcua_base.xml` stays custom.
- Off-the-shelf (open62541-style) codegen — the in-tree generator already
  produces the exact headers.

### Phase 6 — Split the SCADA model by domain (DONE)
The single `Scada.NodeSet2.xml` is split into one standard UANodeSet2 per C++
domain — `scada_core.xml`, `data_items.xml`, `devices.xml` (+ `devices_modbus`,
`devices_iec60870`, `devices_iec61850`), `history.xml`, `security.xml`,
`filesystem.xml`, `opc.xml` — so the source is organized the way the tiers and
the generated `*_node_ids.h` headers already are (the follow-on to the ADR-0003
namespace-array work). Each file is an independently valid UANodeSet2 carrying
the same `NamespaceUris`/`Models`/`Aliases` header.

Why this is a pure reorganization with no behavior change:
- `LoadStaticAddressSpace` parses **every** file into one `NodeState` set and
  materializes once, so cross-file references and instance materialization
  resolve regardless of the partition or load order. The namespace table and
  the aliases are read per file (`uanodeset::NamespaceTable::AddLocals` and
  `uanodeset::ReadAliases`, `common/address_space/uanodeset_xml.h`), so each
  file must carry the SCADA `NamespaceUris` + every `Aliases` entry it uses.
  **"Every" was not true until 2026-09-26**: `scada_core.xml` and
  `data_items.xml` wrote `DataType="UInt32"` with no `UInt32` alias, and the
  loader of the time read an unresolvable name as a null NodeId and carried
  on, so `ScadaEventType`'s Quality and ChangeMask properties (and their
  `data_items` twins) loaded as BaseDataType. The shared reader refuses an
  undeclared alias, which is what found them; the load fails now rather than
  guessing. Values are held to the standard encoding the same way — the
  one `uax:DateTime` written as the repo format's integer `0` is now Part 6
  §5.3.1.6's null spelling, `0001-01-01T00:00:00Z`.
- The generator globs `*.xml`, so the split does not change its output. Which
  C++ domain a symbolic name lands in — and which nodes get a constant at all
  (the folder modelling-rule placeholders deliberately do not, while the two
  `*_TransmissionItemPlaceholder` nodes do) — remains hand-curated in the
  `code_domains.csv` sidecar rather than inferred from the file, because that
  curation is not derivable from node attributes (the placeholders share the
  same `OptionalPlaceholder` modelling rule).

Gates held byte-for-byte: the generator's headers are identical before/after the
split (`diff -rq`), and `ModelFrozenIds`, `ScadaAddressSpace.MatchesGolden`,
`StaticNodesets.ResolveAcrossFiles` and `ScadaNodesetNamespaceUri` stay green.
`kScadaStaticNodesetFiles` lists all partitions; the one-shot splitter is not
retained (git history preserves the mapping).

## Risks / open decisions
- **Reference-type / datatype aliases**: need the numeric-id → standard-name
  table (mostly the NS0 set above + a few vendor ref types like `SCADA.311`
  HasPropertyCategory, `SCADA.297` Creates). One-time map.
- **Value encoding fidelity**: few default values exist, but `uax:` variant
  encode/decode must be exact.
- **`codeNs` has no standard home** — accept a codegen-only sidecar.
- **NS0 scope** — full official nodeset enlarges the runtime address space; a
  curated subset is the pragmatic first step.
- **Parser vs library** — no in-tree library fits; bespoke-feeding-the-existing
  model is lowest risk.

## Effort
Phase 1 converter and Phase 3 generator update are small; **Phase 2 loader is the
bulk** (a few hundred lines + value coding). Phases 4–5 are wiring/config.
