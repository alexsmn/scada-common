# NodeService Design

Status: Living reference
Last verified against code: 2026-12-31 ("A failed read is made again" only; "A
changed node is read again" and the neighbor bullet under the snapshot section on
the day before, the rest in part or not at all)

`common/node_service/` provides the client-side facade over the OPC UA
address space: consumers browse, read, and observe nodes through it without
talking to the remote services directly. It is used by the desktop client's
UI models (tables, trees, property panels) and by shared subsystems such as
`timed_data`.

This document describes the abstractions, the bounded-residency ownership
model, and the immutable-snapshot event channel introduced with the v3
implementation.

## Core abstractions

![NodeService class diagram](diagrams/node_service_classes.svg)

*Source: [diagrams/node_service_classes.puml](diagrams/node_service_classes.puml)*

| Type | Header | Role |
|---|---|---|
| `NodeService` | `node_service/node_service.h` | Entry point: `GetNode`, service-wide `Subscribe`/`Unsubscribe`, pending-task count. |
| `NodeRef` | `node_service/node_ref.h` | Lightweight `{NodeId, NodeService*}` cursor. Attribute reads, graph navigation (`targets()`, `parent()`, `type_definition()`, `operator[]`), lazy fetch (`Fetch`/`StartFetch`), per-node subscription — every operation forwards to the service. **A `NodeRef` carries no per-node state and does not pin the node resident.** |
| `NodeSignals` | `node_service/node_events.h` | The four node-event Boost.Signals2 signals — `model_changed`, `node_semantic_changed`, `node_fetched`, `node_state_changed` — reached through the `Subscribe*` methods on `NodeService`/`NodeRef`, each returning a `boost::signals2::scoped_connection`. |
| `scada::NodeState` / `NodeStatePtr` | `common/node_state.h` | Plain node data (attributes, properties, references). `NodeStatePtr = shared_ptr<const NodeState>` is the immutable snapshot type. |
| `NodeFetchStatus` | `node_service/node_fetch_status.h` | Which fetch level a node has reached (`node_fetched`, `children_fetched`). |

All implementations are executor-affine: a service and its models must be
used from the executor they were created on. Cross-executor use goes through
`ProxyNodeService`.

## Implementation variants

| Variant | Directory | Data source | Notes |
|---|---|---|---|
| **v3** | `node_service/v3/` | Injected `NodeFetcher` coroutine facade | The active implementation. Bounded residency + snapshot publication (below). |
| static | `node_service/static/` | Preloaded `NodeState`s | Immutable test/config data; `Subscribe` is a no-op. |
| proxy | `node_service/proxy/` | Wraps another `NodeService` | Cross-executor marshaling; read methods are currently stubs. |

`node_service_unittests` links v3+proxy+address_space together and runs the
shared suites against them. For tests that need a `NodeService` without a
remote, `node_service/test/fake_node_service.h` is the shared data-backed
fake — register `NodeState`s with `Add()` and drive fetch behaviour with
`SetFetchStatus` / `SetStatus` / `SetFetchHandler`.

## v3 residency model: load the minimal subgraph, release what is unused

Design goal: the service must not accumulate every node ever browsed.
Fetching loads only what was asked for, and dropping the last reference to a
subtree releases it.

![Residency and ownership](diagrams/node_service_residency.svg)

*Source: [diagrams/node_service_residency.puml](diagrams/node_service_residency.puml)*

Ownership rules:

- **The registry is weak.** `v3::NodeServiceImpl` tracks models in a
  `NodeModelRegistry` (`map<NodeId, weak_ptr<NodeModelImpl>>`) shared between
  the service and every model. A model erases its own entry on destruction —
  through the shared registry, so a `NodeRef` released after service teardown
  stays safe.
- **A fetch outlives nothing.** `SpawnFetch`'s coroutines capture the
  service and resume on the executor when their request returns, which can be
  after the owner dropped the service (a sign-out while views still fetch).
  Each one checks a token the service owns (`alive_`) before touching it, and
  otherwise only releases its pinned model, which is safe for the reason
  above. `V3NodeServiceLifetimeTest.AFetchCompletingAfterDestructionDoesNothing`
  pins it. It was found when the client's foreign display E2E disconnected
  with fetches still in flight (2026-11-27).
- **Pins are the only ownership.** A model stays alive while at least one of
  these holds it:
  - an in-flight fetch (`SpawnFetch` captures the model, so a transient
    `GetNode` cannot lose its own fetch mid-flight), including fetches queued
    while the channel is closed (`pending_fetch_nodes_`);
  - the bounded keep-alive MRU window
    (`NodeServiceImplContext::keep_alive_capacity_`, default 4096), which
    absorbs refetch churn from transient traversal patterns. Because
    `NodeRef` does not pin, this window is the **only** thing keeping a
    fetched node resident once its fetch has settled — sizing it below the
    combined working set of the open views livelocks the service in an
    evict -> auto-refetch -> notify -> re-read cycle.
- **Update paths never create models.** `FindNodeModel` (lookup-only) is used
  for fetch results, fetch errors, remote event routing, and the
  inverse-reference push into neighbors; only `GetNode`/`GetNodeModel`
  create. Fetching one node therefore does not materialize its reference
  neighborhood.
- **Deletion evicts.** A remote `NodeDeleted` event tombstones the resident
  model (`Bad_WrongNodeId`, per-node observers notified), releases its
  subtree pins, and drops the service's keep-alive pin. Remaining holders
  keep a valid tombstoned model; once they release it, a later `GetNode`
  starts from a fresh model.
- **Events are decoupled from residency.** Node change subscriptions live in
  the service's `NodeSubscriptionTable` (`node_service/node_subscription_table.h`),
  keyed by node id and materialized only for nodes with a live subscription —
  they are no longer stored on the node model. As a result a subscription no
  longer pins the node's model (or its fetched subtree) resident, and both
  service-wide and per-node observers receive remote
  `ModelChangeEvent`/`SemanticChangeEvent` notifications whether or not the
  node is resident. A subscriber that needs the node's cached state must keep
  it resident by holding its `NodeRef`. This also removes the fixed
  four-`signals2`-signal storage every resident node used to carry regardless
  of whether anyone subscribed.
- **A subscription may outlive its service, and must be safe to release
  then.** An entry erases itself from the table when its last subscription
  drops, through a back-pointer to the table. Owners do not always outlive
  their subscribers: the Qt client's `ClientApplication` destroys its node
  service before the `ActionManager` whose node-action titles still hold
  node-semantics subscriptions. Until 2026-10-26 that release erased into the
  freed table, which crashed only on Windows and so surfaced only as the
  screenshot generator's teardown fault (backlog 950). The table's destructor
  now clears every live entry's back-pointer, so a late release is a no-op.
  `NodeSubscriptionTableTest.SubscriptionOutlivingTheTableReleasesSafely`
  pins it. Without a sanitizer that test crashes only where freed memory is
  reused or scribbled, as under macOS's `MallocScribble=1`.

Diagnostics: `v3::NodeServiceImpl::GetResidentNodeCount()` reports the
current registry size (used by the residency unit tests).

## Snapshot data plane: push-only immutable NodeState

Consumers used to react to a change notification by re-getting the node and
re-reading each attribute one call at a time through `NodeRef`. v3
additionally publishes immutable snapshots:

- On every state change (first fetch, attribute/property/reference update,
  children-fetch completion) the model builds a **self-contained**
  `scada::NodeState` — working state plus fetched child references — wraps it
  in a `NodeStatePtr`, and fires
  `NodeRefObserver::OnNodeStateChanged{node_id, state, fetch_status}` to
  per-node and service-wide observers.
- Published snapshots are **never mutated**; holders keep a frozen,
  internally consistent view for as long as they need it, and may hand the
  pointer across executor boundaries without pinning the model.
- The channel is deliberately **push-only**: there is no pull accessor on
  `NodeService`/`NodeRef`. Synchronous reads stay on the `NodeRef` attribute
  getters; a subscriber sees a snapshot on the node's next publication.
- Publications ride the fetch batching (`pending_state_changed_` +
  `OnFetchCompleted`), so one fetch batch produces at most one snapshot per
  node, and the snapshot is published **before** `OnModelChanged`/
  `OnNodeSemanticChanged`, so handlers of those notifications already see
  fresh data.
- When a fetched node's references land, resident **neighbors** receive the
  inverse reference and republish their own snapshot. A neighbor keeps such
  edges apart (`mirror_references_`), so that reading it again does not lose
  them and the node that pushed one can take it back when its reference goes.
  Unfetched neighbors publish nothing; their mirrors are dropped when their own
  fetch completes.
- A change of a node's fetch status (node in, children in, error, deletion)
  is reported once as `node_fetched{node_id, old_fetch_status}`, **after** the
  snapshot and the model/semantic notifications carrying it, so a handler that
  checks `children_fetched()` can already read the children
  (`NodeModelImpl::NotifyFetched`). The consolidation onto v3 (`fd20c10d3`,
  2026-07-11) left the signal connected but never raised, so every consumer
  that waits for it — the client's alias table (`AliasService`),
  `NodeAwaitable`, the write and transmission models — waited forever unless
  the node was already loaded; a formula naming an alias stayed empty. Pinned
  by `V3NodeServiceTest.AFetchReportsWhenTheChildrenAreIn`.

![Fetch and snapshot publication sequence](diagrams/node_service_fetch_sequence.svg)

*Source: [diagrams/node_service_fetch_sequence.puml](diagrams/node_service_fetch_sequence.puml)*

## A changed node is read again

The server reports a changed node by a `SemanticChangeEvent` (its attributes or
the values of its properties) or a `ModelChangeEvent` (its references). Until
2026-12-30 v3 only passed these on, and a resident node kept what its first
fetch had read until it was evicted: the Qt client showed a changed number of
decimals only after a restart (backlog 1301). Now
`NodeServiceImpl::RequestRefresh` reads the node again:

- **What is read** is what was loaded: the node, its children if they were
  loaded, and the values of its resident properties (`FetchValues`, one Read),
  since a property's change is reported for the node that has it. A node that is
  not resident is not read.
- **Observers are told twice**: at once, as for a node that is not resident, and
  again once the new state of the node, its properties and its new children can
  be read. The second is raised only if something differs.
- **A burst costs no burst of requests.** Changes of one node reported while its
  read waits or runs share one further read, and at most `kRefreshWindow`
  refreshes run at once. A change reported during the node's first fetch waits for
  it, since that fetch may have been answered from before the change.
- **What cannot be read stays as it was** (`NodeFetcher::RefetchNode`,
  `RefetchChildren`), also when only one browse of several fails. After
  `Bad_Disconnected` the node is read again by `RetryDisconnectedFetches`, which
  `OnChannelOpened` calls too. A refresh does not wait for a new child whose
  server is down, or it would hold its slot until that server is back.

A change made while the client had no connection is not covered: no event
reports it.

A format an item names (`HasAnalogFormat`, `HasTsFormat`) is a node of its own,
so `TimedDataImpl` watches it beside the item and has the value shown anew when
either changes.

## A failed read is made again

A read that failed counts as fetched, with a bad status, or whoever waits for it
would wait for good. Until 2026-12-31 that was final: after one `Bad_Timeout`
nothing was sent for the node again until it was evicted or the operator signed
in anew, and its children were taken for read although nobody had asked for them
(backlog 1322). Now:

- **The node itself and its children are read apart and fail apart.** Each has
  its status (`NodeRef::status()`, `NodeRef::children_status()`), and a failure
  of one says nothing of the other. `FetchChildrenStatus` returns the first bad
  one of the two.
- Whoever asks for the node has its failed parts read again
  (`NodeModelImpl::StartReread`), a repaint as well as `Fetch()`, no sooner than
  `NodeServiceImplContext::reread_pause_` (five seconds) after the failure. Views
  ask at every change, so without the pause a failure would call for the next
  read at once.
- Only what may pass is asked for again (`MayReadLater`): a timeout, a lost
  connection, a busy server. A refusal, a missing node or a value of a wrong type
  is an answer. A first read that ends in `Bad_Disconnected` waits for
  `RetryDisconnectedFetches`; one made after a failure also counts as another
  failure, because the server may be one behind a proxy, of whose return this
  client is not told.
- **The node stays fetched, with the old status, until the new answer.** Callers
  check that a node they have seen fetched is (`PropertyService`,
  `ObjectTreeModel`), so it must not turn unread under them. `Fetch()` resumes
  with the new answer.
- Another failure is not reported to the observers; a success is reported as a
  first read. A change the server reported meanwhile does not shorten the pause,
  since an import reports thousands of them, and is read once the node is
  back (`NodeServiceImpl::RequestRefresh`).
- A node that failed answers a request for it and its children at once: the
  children may wait for a server that is down. A node that waits for its server is
  waited for, whatever became of its children, and they are read again with it.
  Without a connection nothing is read again, and the old failure is the answer.

- A node deleted and created again under the same id while somebody holds it is
  read like a failed one. The answer to a read asked for before the deletion is
  dropped. One that was asked for before it was created is read as well.

A view that needs the node to show anything asks again by itself, since nobody
tells it when to: `MayReadLater` and `WaitToReread`. `NodeTableModel` loads the
table again, a row of a configuration tree goes on saying that it is loading,
and a row of the object tree goes on waiting for its value. `ReadRoleMemberships`
tries three times and then says that the Roles are unknown.

`ServiceNodeFetcher::FetchChildren` passes an error of the one browse that may
pass on as a failure, `Bad_Disconnected` as a `Bad_Timeout`. It used to take them for a node without
children, which nothing would correct. Any other bad status of it still means no
children.

## Testing

- `node_service/node_service_unittest.cpp` — typed suites across
  implementations, plus v3-specific residency and snapshot tests
  (`V3NodeServiceTest`, `V3KeepAliveTest`).
- `node_service/node_refresh_unittest.cpp` — a changed node read again, with the
  bursts.
- `node_service/test/recording_node_observer.h` — shared fake observer that
  records received notifications; v3 tests assert on recorded event
  sequences rather than mock call-shape expectations.
- Residency tests run with `keep_alive_capacity = 0` so release is purely
  refcount-driven; keep-alive behavior is tested with a small non-zero
  window.

## Regenerating the diagrams

Diagram sources are PlantUML files next to their rendered SVGs in
`docs/diagrams/`. Regenerate after editing (keep the explicit white
background so diagrams stay readable on dark pages):

```shell
cd common/docs/diagrams
plantuml -tsvg node_service_classes.puml node_service_residency.puml \
    node_service_fetch_sequence.puml
```

Commit the `.puml` sources and the regenerated `.svg` artifacts together.
