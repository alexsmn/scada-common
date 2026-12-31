# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

ScadaCommon is a standalone CMake subproject providing shared C++ libraries used by both the SCADA server and client. It is included by the parent project via `find_package(ScadaCommon)` using `FindScadaCommon.cmake` (a target-guarded `add_subdirectory` wrapper). Depends on `find_package(ScadaCore)` and `find_package(Express)`.

## Build Commands

Builds standalone, or spliced into a consumer. The per-developer
`CMakeUserPresets.json` is gone: machine-specific settings live in one
`.scada-local.cmake` beside `build-support/`, shared by every product
(ADR 0011). Set `VCPKG_ROOT` in the environment.

```shell
cmake --preset ninja                                    # Configure
cmake --build --preset release                          # Build (or: debug, relwithdebinfo)
cmake --build --preset release --target scada_common    # Build one target
ctest --preset test-release                             # Run all tests (or: test-debug)
ctest --preset test-release --tests-regex timed_data    # Run some
```

## Modules and Dependencies

```
scada_core (external)          express (external)
    │                              │
    ├──────────┐                   │
    ▼          ▼                   │
address_space  scada_common ◄──────┘
                   │
         ┌─────────┼──────────┐
         ▼         ▼          ▼
       events   node_service  timed_data
                   │
              ┌────┴────┐
              ▼         ▼
             v3       proxy
```

| Module | CMake Target | Description |
|--------|-------------|-------------|
| `model/` | `scada_model` | Namespace + node-id vocabulary. The `nodesets/*.xml` are the single source of truth; `namespaces.*` and `*_node_ids.h` are generated at build by `gen/generate_model_headers.py` (`add_custom_command` → `${BINARY_DIR}/generated/model/`). Hand-written: `node_id_util`, `static_nodesets`, `security_node_ids_util` (`UserNodeId`/`RoleSet`), `nested_node_ids`, `static_types`. Never change a numeric id in the nodesets — they are persisted in config DBs (guarded by `ModelFrozenIds` test). The SCADA model is split into one UANodeSet2 file per C++ domain (`scada_core.xml`, `data_items.xml`, `devices*.xml`, `history.xml`, `security.xml`, `filesystem.xml`, `opc.xml`); the loader parses all files into one node set, so the partition is organizational only. Add a node via a `SymbolicName` in the appropriate domain XML plus a `nodesets/code_domains.csv` row (symbolic-name → C++ domain), or a row in `nodesets/extra_node_ids.csv` for ids with no static node. |
| `common/` | `scada_common` | Core utilities, data services, node state, expression engine |
| `address_space/` | `address_space` | OPC UA address space (nodes, types, hierarchy, builder) |
| `events/` | `scada_common_events` | Event storage, aggregation, per-node subscriptions |
| `node_service/` | `node_service` | Node service abstraction with async fetch, includes `static/` sources |
| `node_service/v3/` | `node_service_v3` | The active implementation (bounded residency, snapshot publication) |
| `node_service/proxy/` | `node_service_proxy` | Proxy/forwarding pattern |
| `opcua/` | `scada_core_opcua` | Shim: INTERFACE target linking `opcuapp::opcuapp` + `scada_opcua_bridge` (the native OPC UA stack now lives in `third_party/opcuapp`; requires `find_package(opcuapp)`) |
| `opcua_bridge/` | `scada_opcua_bridge` | Boundary adapter converting between core `scada::` types and opcuapp's `opcua::scada::` types (server + client service adapters) |
| `timed_data/` | `timed_data` | Time-series data with views, aliases, and computed expressions |
| `opc/` | `scada_common_opc` | Classic COM-based OPC conversions (Windows only) |
| `vidicon/` | `scada_common_vidicon` | Vidicon telemetry integration (Windows only) |

## CMake Conventions

All modules use `scada_module()` macros from `core/scada_module.cmake`:

```cmake
scada_module(my_module)                          # Auto-discovers *.cpp/*.h, separates *_unittest.cpp
scada_module_sources(my_module PRIVATE "subdir") # Add sources from subdirectory
target_include_directories(my_module PUBLIC "..") # Standard: expose parent dir for #include "module/header.h"
```

- Source files named `*_unittest.cpp` are automatically compiled into a `<target>_unittests` executable (GoogleTest).
- Files named `*_mock.h` are excluded from the main library but available to tests.
- On Windows, files in a `win/` subdirectory are automatically included.

## Testing

Unit test targets are auto-generated per module (e.g., `scada_common_unittests`, `address_space_unittests`, `node_service_unittests`). Tests use GoogleTest with `gtest_discover_tests(DISCOVERY_MODE PRE_TEST)`.

`ctest --preset test-release` from `common/` runs the whole suite — 829 tests
as of 2026-08-08. (It used to report zero discovered tests here, which is why
this section once said to run the OPC UA executables directly; that was the
missing standalone wiring, fixed in ADR 0011 phase 3.)

Test fixtures and utilities live in `test/` subdirectories:
- `address_space/test/` — `test_address_space.h`, `test_matchers.h`
- `node_service/test/` — `fake_node_service.h` (a data-backed `NodeService`
  for tests: register `NodeState`s with `Add()`, navigate and read them
  through real `NodeRef` cursors, and drive loading with `SetFetchStatus` /
  `SetStatus` / `SetFetchHandler`, asserting on `fetch_requests()`). Prefer
  it to a per-test mock — there is no per-node model interface to mock.

The `node_service_unittests` target links the implementation variants (v3, proxy) to test them together.

## Key Architectural Patterns

**Service interfaces**: `common/master_data_services.h` aggregates service abstractions (AttributeService, ViewService, SessionService, MonitoredItemService, MethodService, HistoryService, NodeManagementService) defined in ScadaCore.

**Static address space**: `address_space/address_space_xml.h` provides `LoadStaticAddressSpace`, which parses the partitioned nodeset files into one set and materializes it once, so supertype and reference links can cross partition files regardless of load order. `AddressSpaceImpl3` loads that set through `GetScadaStaticNodesetSourcePaths` (`model/static_nodesets.h`); the committed nodeset files in `core` are the single source of truth. ~~`ScadaAddressSpaceBuilder`~~ and the monolithic `scada_static.xml` it built were deleted in `d34f50bb1`. The address space publishes change notifications as Boost.Signals2 signals — `SubscribeNodeCreated`, `SubscribeNodeDeleted`, `SubscribeNodeModified`, `SubscribeNodeMoved`, `SubscribeNodeTitleChanged` (`address_space/address_space.h`) — not through an observer interface.

**Async node loading**: `node_service/node_ref.h` is the caller's handle, and `node_service/v3/node_service_impl.h` with its injected `v3::NodeFetcher` (production: `node_service/v3/service_node_fetcher.h`) does the loading — one node or one node's children per coroutine, with no batching, queue or dependency graph. `NodeRef::Fetch` returns `Awaitable<NodeRef>`, so callers `co_await` it rather than chaining a promise. The v2 fetcher (~~`NodeFetcherImpl`~~, ~~`NodeChildrenFetcher`~~, ~~`FetchQueue`~~, ~~`FetchingNodeGraph`~~) had no construction site and was deleted on 2026-10-24; every `::CreateNodeService` overload builds v3.

**Time-series variants**: `timed_data/` provides multiple implementations — `base_timed_data`, `alias_timed_data`, `expression_timed_data` — behind a common `TimedData` interface with time-range view queries.

## Maintenance

- When adding, removing, or renaming presets in `CMakeUserPresets.json`, apply the same change to `CMakeUserPresets.json.template` (replacing local paths with placeholders) so the template stays in sync.
- When adding a new `find_package()` dependency, add its Find module directory to `CMAKE_MODULE_PATH` in both `CMakeUserPresets.json` and `CMakeUserPresets.json.template`.
- Use OPC UA standard wire encoding for OPC UA primitives. Refer to the online
  OPC UA specification/documentation if needed before introducing or changing
  wire-format behavior.
- Reference OPC UA specs in implementation comments. Provide URLs if possible.
- OPC UA Binary / OPC UA WS merge goal:
  prefer building UA Binary as an adapter over the shared server runtime that
  already backs `third_party/opcuapp/opcua/transport/websocket`, instead of
  creating a separate parallel runtime in `third_party/opcuapp/opcua`. Keep new
  Binary work focused on wire codec,
  dispatcher, and listener adapter layers unless the change clearly improves
  the shared runtime for both stacks.

## Documentation

- Diagrams are PlantUML. Sources live in `docs/diagrams/*.puml`; commit both the
  `.puml` source and the rendered `.svg`, and regenerate the `.svg` in the same
  change as the source:

```bash
plantuml -tsvg docs/diagrams/<diagram>.puml
```

  (macOS: `brew install plantuml`; it brings its own JDK and Graphviz. No
  browser or Puppeteer is involved, so this works the same from WSL and Linux.)
- Start every diagram with `!include _style.puml` — the shared house style
  (theme, skinparams, palette variables `$tier`/`$config`/`$store`/`$hazard`/
  `$external`/`$neutral`/`$proxy`) lives in `docs/diagrams/_style.puml`. It sets
  an explicit white background so diagrams stay readable on dark backgrounds.
  See the superproject `CLAUDE.md`, "PlantUML house style", for the palette
  table and rendering gotchas.
- Always look at the rendered output before committing (`plantuml -tpng … -o /tmp`
  and open it) — layout collisions and PlantUML warning banners are drawn into
  the image and are invisible in the source.

## Include Conventions

All modules expose their parent directory as a public include path, enabling includes like:
```cpp
#include "common/node_state.h"
#include "address_space/node_utils.h"
#include "node_service/node_service.h"
#include "events/event_storage.h"
```
