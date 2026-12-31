#pragma once

#include "base/awaitable.h"
#include "base/lifetime.h"
#include "common/node_state.h"
#include "node_service/node_events.h"
#include "node_service/node_fetch_status.h"
#include "node_service/node_ref.h"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace scada {
struct ModelChangeEvent;
}

namespace v3 {

class NodeModelImpl;
class NodeServiceImpl;
struct NodeModelRegistry;

struct RemoteReference {
  NodeModelImpl* reference_type = nullptr;
  NodeModelImpl* target = nullptr;
  bool forward = true;
};

using ReferenceMap =
    std::map<scada::NodeId /*reference_type_id*/,
             std::map<scada::NodeId /*target_id*/,
                      scada::NodeId /*child_reference_type_id*/>>;

// One node of a NodeServiceImpl: its cached NodeState plus the fetch state
// machine that loads it.
//
// The model is the service's residency unit — it is held by `shared_ptr` from
// the keep-alive window, in-flight fetch coroutines and pending fetches, and
// tracked weakly by `NodeModelRegistry`. `NodeRef` cursors do not hold it (see
// node_ref.h); the service answers per-node operations by looking the model up.
//
// Loading goes through the service's injected NodeFetcher. Callers request a
// fetch depth with Fetch()/StartFetch(); requests that the current
// `fetch_status_` already satisfies complete immediately, the rest are queued
// in `fetch_callbacks_` and drained by NotifyCallbacks() once the status
// advances. Pending model/semantic/state notifications are held while a fetch
// batch holds the callback lock and flushed in OnFetchCompleted().
class NodeModelImpl final : public std::enable_shared_from_this<NodeModelImpl> {
 public:
  NodeModelImpl(NodeServiceImpl& service,
                std::shared_ptr<NodeModelRegistry> registry,
                scada::NodeId node_id);
  ~NodeModelImpl();

  // Identifier of the node this model represents.
  const scada::NodeId& node_id() const SCADA_LIFETIME_BOUND { return node_id_; }

  void OnModelChanged(const scada::ModelChangeEvent& event);

  void OnFetched(const scada::NodeState& node_state);
  void OnFetchCompleted();

  // Applies a node read again after the server reported a change of it, with
  // its children where they had been loaded too. The notifications are held
  // until OnFetchCompleted(), which must follow, and are raised only for what
  // differs.
  void OnRefreshed(scada::NodeState&& node_state,
                   std::optional<scada::ReferenceDescriptions>&& children);

  // The same for the value of a property of a changed node. Returns whether it
  // differs.
  [[nodiscard]] bool OnValueRefreshed(scada::Variant&& value);

  // Tells the observers that a property of this node has a new value, together
  // with the pending notifications of OnRefreshed().
  void OnPropertiesRefreshed();

  // The node's own data as last read.
  const scada::NodeState& node_state() const SCADA_LIFETIME_BOUND {
    return node_state_;
  }

  // Grows whenever the node's own data is replaced, so that a slower read can
  // tell that a later one has overtaken it.
  int state_version() const { return state_version_; }

  // The properties known to be under this node.
  std::vector<scada::NodeId> GetPropertyIds() const;

  // `part`, one of the two a node is read in, could not be read.
  void OnFetchError(NodeFetchStatus part, scada::Status&& status);
  void OnChildrenFetched(scada::ReferenceDescriptions&& references);

  // --- Fetch state ---------------------------------------------------------

  // Of the node itself. That its children could not be read is told by
  // GetChildrenStatus() alone: what is known of the node is good.
  scada::Status GetStatus() const { return status_; }
  scada::Status GetChildrenStatus() const { return children_status_; }

  // Reads the failed parts again without a pause: the server is back.
  void RereadOnReconnect();

  // Told by the service that a read of the node waits for a reconnect.
  void OnParked();

  bool deleted() const { return deleted_; }

  // How many times the node was deleted. What was read before the last of them
  // is not of the node there is.
  int deletion_count() const { return deletion_count_; }

  // Whether the last read of `part` failed in a way that may pass.
  bool HasFailed(NodeFetchStatus part) const {
    return Includes(failed_status_, part);
  }
  // Whether `part` is being read again after that.
  bool IsRereading(NodeFetchStatus part) const {
    return Includes(rereading_status_, part);
  }

  NodeFetchStatus GetFetchStatus() const { return fetch_status_; }

  // Requests that the node be loaded at least to |requested_status|. Fetch()
  // resumes once the status covers the request; StartFetch() is the
  // fire-and-forget form.
  //
  // What failed counts as fetched, with a bad status, or whoever waits for it
  // would wait for good. A failure that may pass, as a timeout does, is not
  // for good: whoever asks for the node, by either form, has it read again
  // once the service's reread pause is over. Until that is answered the old
  // state stands, since callers rely on a fetched node staying so; Fetch()
  // resumes with the new one.
  Awaitable<void> Fetch(const NodeFetchStatus& requested_status);
  void StartFetch(const NodeFetchStatus& requested_status);

  // Marks the node gone: every outstanding request completes with
  // Bad_WrongNodeId rather than hanging.
  void OnNodeDeleted();

  // The server has a node of this id again. It is read like one whose read
  // failed. Does nothing unless the node was deleted.
  void OnNodeAddedAgain();

  // --- Per-node reads (invoked by the service on behalf of a NodeRef). ------

  scada::Variant GetAttribute(scada::AttributeId attribute_id) const;
  NodeRef GetDataType() const;
  NodeRef GetAggregate(const scada::NodeId& aggregate_declaration_id) const;
  NodeRef GetChild(const scada::QualifiedName& child_name) const;
  NodeRef GetTarget(const scada::NodeId& reference_type_id, bool forward) const;
  std::vector<NodeRef> GetTargets(const scada::NodeId& reference_type_id,
                                  bool forward) const;
  NodeRef::Reference GetReference(const scada::NodeId& reference_type_id,
                                  bool forward,
                                  const scada::NodeId& node_id) const;
  std::vector<NodeRef::Reference> GetReferences(
      const scada::NodeId& reference_type_id,
      bool forward) const;

 private:
  using FetchCallback = std::function<void()>;

  // Shared body of the two public fetch entry points. |callback| may be null.
  void StartFetch(const NodeFetchStatus& requested_status,
                  FetchCallback callback);

  // Asks the service to spawn the fetch coroutines for this node.
  void OnFetchRequested(const NodeFetchStatus& requested_status);

  // Records that `fetch_status` has its outcome and drains any request that
  // satisfies.
  void AddFetchStatus(NodeFetchStatus fetch_status);

  // Records that `part` is read, which ends a failure of it.
  void SetLoaded(NodeFetchStatus part);

  // The outcome of the last read of `part`.
  scada::Status& StatusOf(NodeFetchStatus part) SCADA_LIFETIME_BOUND;

  // Reads the failed parts again, if it is time to.
  void StartReread();

  // Whether a request for `requested_status` has its answer: every part of it
  // is read or has failed, and is not being read again. A node that failed
  // answers for its children too while they wait for a connection.
  bool IsAnswered(NodeFetchStatus requested_status) const;

  // Completes every queued request that is answered now.
  void NotifyCallbacks();

  NodeRef GetAggregateDeclaration(
      const scada::NodeId& aggregate_declaration_id) const;

  // True if the edge is already recorded, either in the fetched node state or
  // among the fetched children. Used to keep each edge single: node fetches
  // of neighbors push mirror references into resident models, which must not
  // duplicate what this model's own fetches reported.
  bool HasReference(const scada::ReferenceDescription& reference) const;

  // Replaces the node's own data, and carries its references over to the
  // resident nodes at their other ends: taken back where a reference is gone,
  // added where it is new.
  void SetNodeState(scada::NodeState&& node_state);

  void PushMirrorReferences();
  void RetractMirrorReferences(
      const scada::ReferenceDescriptions& old_references);

  // Drops the mirror references this node now reports itself.
  void EraseReportedMirrorReferences();

  void SetError(const scada::Status& status);

  void NotifyModelChanged();
  void NotifySemanticChanged();

  // Reports a change of `fetch_status_` as a NodeFetchedEvent, once the
  // snapshot carrying it is published; deferred while a fetch batch holds the
  // callback lock.
  void NotifyFetched();

  // Publishes a fresh immutable snapshot built from the working state and
  // notifies observers with it; deferred while a fetch batch holds the
  // callback lock.
  void NotifyStateChanged();

  NodeServiceImpl& service_;
  // Shared with the service so the destructor can unregister safely even if
  // the last NodeRef outlives the service.
  const std::shared_ptr<NodeModelRegistry> registry_;
  const scada::NodeId node_id_;

  // Outcome of the last read of the node itself and of its children, and which
  // of them have one. The two are read apart, and may fail apart.
  scada::Status status_{scada::StatusCode::Good};
  scada::Status children_status_{scada::StatusCode::Good};
  NodeFetchStatus fetch_status_{};

  // What is read while it is set was read before the deletion.
  bool deleted_ = false;
  int deletion_count_ = 0;

  // Depth already requested from the service; unioned across callers so a
  // second, deeper request while a fetch is in flight is not lost.
  NodeFetchStatus fetching_status_{};

  // The parts whose last read failed in a way that may pass.
  NodeFetchStatus failed_status_{};
  // The parts being read again after a failure.
  NodeFetchStatus rereading_status_{};
  // When the failed parts may be read again.
  std::chrono::steady_clock::time_point reread_time_;

  // Requests waiting for their answer.
  std::vector<std::pair<NodeFetchStatus, FetchCallback>> fetch_callbacks_;

  // Non-zero while a fetch batch is applying results: notifications are held
  // as `pending_*` below and flushed in OnFetchCompleted(), so consumers never
  // observe a half-applied state.
  int callback_lock_count_ = 0;

  // Guards NotifyCallbacks() against synchronous re-entry. A callback that
  // calls Fetch() on this model (directly or via a child) would otherwise run
  // NotifyCallbacks nested in its own stack frame; the outermost frame owns
  // the drain and picks up whatever the nested callback enqueued, so the stack
  // cannot grow without bound.
  bool notifying_callbacks_ = false;

  // Working state, mutated in place by fetch results and remote updates.
  // Immutable snapshots of it are published to observers via
  // NotifyStateChanged.
  scada::NodeState node_state_;
  int state_version_ = 0;
  scada::ReferenceDescriptions child_references_;
  // Edges that nodes at the other end reported and this node's own fetches did
  // not. Kept apart from |node_state_| so that reading this node again leaves
  // them, and so that the other end can take them back.
  scada::ReferenceDescriptions mirror_references_;

  std::shared_ptr<bool> reference_request_;

  bool pending_model_changed_ = false;
  bool pending_semantic_changed_ = false;
  bool pending_state_changed_ = false;
  // The fetch status before a change not yet reported by NotifyFetched().
  std::optional<NodeFetchStatus> pending_fetched_from_;

  friend class NodeServiceImpl;
};

}  // namespace v3
