#include "node_service/v3/node_model_impl.h"

#include "node_service/node_awaitable.h"

#include "base/auto_reset.h"
#include "base/awaitable.h"
#include "base/check.h"
#include "model/node_id_util.h"
#include "node_service/node_util.h"
#include "node_service/v3/node_service_impl.h"
#include "scada/standard_reference_types.h"

#include <boost/asio/async_result.hpp>
#include <boost/asio/use_awaitable.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace v3 {

// How many of a level's node fetches may be in flight at once.
//
// v3 bounds nothing on its own -- NodeServiceImpl::SpawnFetch starts a
// coroutine per node and caps neither the count nor the queue -- so publishing
// a whole level at once would put one in-flight request per child on a single
// session, and a wide folder is thousands of children. The window keeps the
// depth bounded while collapsing the level's cost from ~2N sequential round
// trips to ceil(distinct/kChildFetchWindow) of them.
constexpr size_t kChildFetchWindow = 16;

namespace {

// Edge identity is the (type, direction, target) triple.
// ReferenceDescription::operator== also compares the optional browse-result
// fields (BrowseName, DisplayName, NodeClass, TypeDefinition), which mirror
// edges never carry — comparing full descriptions would treat a browse-fetched
// edge and its bare mirror as distinct and re-introduce duplicate children.
bool IsSameReference(const scada::ReferenceDescription& a,
                     const scada::ReferenceDescription& b) {
  return a.reference_type_id == b.reference_type_id && a.forward == b.forward &&
         a.node_id == b.node_id;
}

// The references of a fetched node, with those the fetch reports as fields: to
// its parent and to its supertype.
scada::NodeState WithParentReferences(scada::NodeState node_state) {
  if (!node_state.parent_id.is_null()) {
    node_state.references.push_back(scada::ReferenceDescription{
        node_state.reference_type_id, false, node_state.parent_id});
  }
  if (!node_state.supertype_id.is_null()) {
    node_state.references.push_back(scada::ReferenceDescription{
        scada::id::HasSubtype, false, node_state.supertype_id});
  }
  return node_state;
}

// Compares what a NodeFetcher fills. References in another order count as a
// change, which costs one needless notification.
bool IsSameNodeState(const scada::NodeState& a, const scada::NodeState& b) {
  return a.node_class == b.node_class &&
         a.type_definition_id == b.type_definition_id &&
         a.parent_id == b.parent_id &&
         a.reference_type_id == b.reference_type_id &&
         a.supertype_id == b.supertype_id && a.attributes == b.attributes &&
         a.references == b.references;
}

bool IsPropertyReference(const scada::ReferenceDescription& reference) {
  return scada::IsStandardReferenceSubtype(reference.reference_type_id,
                                           scada::id::HasProperty)
      .value_or(false);
}

}  // namespace

// NodeModelImpl

NodeModelImpl::NodeModelImpl(NodeServiceImpl& service,
                             std::shared_ptr<NodeModelRegistry> registry,
                             scada::NodeId node_id)
    : service_{service},
      registry_{std::move(registry)},
      node_id_{std::move(node_id)} {}

NodeModelImpl::~NodeModelImpl() {
  // Unregister through the shared registry (not the service) so a NodeRef
  // released after service teardown stays safe. Skip if the entry was
  // already replaced by a fresh model for the same node id.
  auto i = registry_->nodes.find(node_id_);
  if (i != registry_->nodes.end() && i->second.expired())
    registry_->nodes.erase(i);
}

void NodeModelImpl::OnModelChanged(const scada::ModelChangeEvent& event) {
  if (event.verb & scada::ModelChangeEvent::NodeDeleted) {
    OnNodeDeleted();

    // Holders of previously published snapshots keep their frozen copies. The
    // service emits the per-node model-changed signal via its subscription
    // table.
    child_references_.clear();
  }
}

void NodeModelImpl::SetNodeState(scada::NodeState&& node_state) {
  const scada::ReferenceDescriptions old_references =
      std::move(node_state_.references);
  node_state_ = std::move(node_state);
  ++state_version_;
  RetractMirrorReferences(old_references);
  PushMirrorReferences();
}

void NodeModelImpl::RetractMirrorReferences(
    const scada::ReferenceDescriptions& old_references) {
  for (const auto& ref : old_references) {
    if (ref.node_id == node_id_ ||
        std::ranges::any_of(node_state_.references, [&ref](const auto& other) {
          return IsSameReference(ref, other);
        })) {
      continue;
    }
    const std::shared_ptr<NodeModelImpl> target =
        service_.FindNodeModel(ref.node_id);
    if (!target)
      continue;
    const scada::ReferenceDescription mirror{ref.reference_type_id,
                                             !ref.forward, node_id_};
    if (std::erase_if(target->mirror_references_,
                      [&mirror](const auto& other) {
                        return IsSameReference(mirror, other);
                      }) != 0 &&
        Includes(target->fetch_status_, NodeFetchStatus::NodeOnly)) {
      target->NotifyStateChanged();
    }
  }
}

void NodeModelImpl::PushMirrorReferences() {
  // Push inverse references only into models that are already resident;
  // materializing the whole reference neighborhood here would grow the node
  // graph unboundedly as a side effect of fetching a single node.
  for (const auto& ref : node_state_.references) {
    if (ref.node_id != node_id_) {
      if (auto target = service_.FindNodeModel(ref.node_id)) {
        const scada::ReferenceDescription mirror{ref.reference_type_id,
                                                 !ref.forward, node_id_};
        // The neighbor may already know this edge — from its own node or
        // children fetch, or from an earlier fetch of this node. Pushing it
        // again would make consumers (tables, trees) see the target twice.
        if (target->HasReference(mirror))
          continue;
        target->mirror_references_.push_back(mirror);
        // Each affected neighbor publishes its own snapshot. Unfetched
        // neighbors publish nothing: their mirrors are dropped when their own
        // fetch completes.
        if (Includes(target->fetch_status_, NodeFetchStatus::NodeOnly))
          target->NotifyStateChanged();
      }
    }
  }
}

void NodeModelImpl::EraseReportedMirrorReferences() {
  std::erase_if(mirror_references_, [this](const auto& mirror) {
    const auto same = [&mirror](const auto& ref) {
      return IsSameReference(mirror, ref);
    };
    return std::ranges::any_of(node_state_.references, same) ||
           std::ranges::any_of(child_references_, same);
  });
}

void NodeModelImpl::OnFetched(const scada::NodeState& node_state) {
  ++callback_lock_count_;

  // Read before the deletion.
  if (deleted_)
    return;

  mirror_references_.clear();
  SetNodeState(WithParentReferences(node_state));

  // OR the node bit in instead of replacing the mask: a node fetch that
  // completes after the children fetch (both can be in flight concurrently)
  // must not clear the ChildrenOnly bit. Dropping it makes every
  // StartFetch(NodeAndChildren) observer re-issue the children fetch on the
  // next change event, which with synchronous local services degenerates into
  // a fetch -> notify -> re-fetch livelock.
  SetLoaded(NodeFetchStatus::NodeOnly);

  NotifyStateChanged();
  NotifyModelChanged();
  NotifySemanticChanged();
}

void NodeModelImpl::OnRefreshed(
    scada::NodeState&& node_state,
    std::optional<scada::ReferenceDescriptions>&& children) {
  ++callback_lock_count_;

  scada::NodeState new_state = WithParentReferences(std::move(node_state));
  const bool children_changed = children && *children != child_references_;
  if (!children_changed && IsSameNodeState(new_state, node_state_))
    return;

  if (children_changed)
    child_references_ = std::move(*children);
  SetNodeState(std::move(new_state));
  EraseReportedMirrorReferences();

  NotifyStateChanged();
  NotifyModelChanged();
  NotifySemanticChanged();
}

bool NodeModelImpl::OnValueRefreshed(scada::Variant&& value) {
  ++callback_lock_count_;

  if (node_state_.attributes.value == value)
    return false;

  node_state_.attributes.value = std::move(value);
  ++state_version_;
  NotifyStateChanged();
  NotifySemanticChanged();
  return true;
}

void NodeModelImpl::OnPropertiesRefreshed() {
  NotifySemanticChanged();
}

std::vector<scada::NodeId> NodeModelImpl::GetPropertyIds() const {
  std::vector<scada::NodeId> property_ids;
  for (const auto* references : {&child_references_, &mirror_references_}) {
    for (const auto& ref : *references) {
      if (ref.forward && IsPropertyReference(ref))
        property_ids.push_back(ref.node_id);
    }
  }
  return property_ids;
}

void NodeModelImpl::OnFetchCompleted() {
  scada::base::Check(callback_lock_count_ > 0);
  --callback_lock_count_;

  // Publish the snapshot before the change notifications so consumers that
  // cache snapshots from OnNodeStateChanged have fresh data by the time
  // OnModelChanged/OnNodeSemanticChanged fire.
  if (pending_state_changed_)
    NotifyStateChanged();

  if (pending_model_changed_)
    NotifyModelChanged();

  if (pending_semantic_changed_)
    NotifySemanticChanged();

  NotifyFetched();
  NotifyCallbacks();
}

void NodeModelImpl::OnFetchError(NodeFetchStatus part, scada::Status&& status) {
  if (deleted_)
    return;

  rereading_status_ = Without(rereading_status_, part);
  if (MayReadLater(status)) {
    failed_status_ |= part;
    reread_time_ = std::chrono::steady_clock::now() + service_.reread_pause_;
  } else {
    failed_status_ = Without(failed_status_, part);
  }
  StatusOf(part) = std::move(status);
  AddFetchStatus(part);
  // The observers were told of the first failure, and another is no news to
  // them. Whoever waited for this read goes on.
  NotifyFetched();
  NotifyCallbacks();
}

void NodeModelImpl::SetLoaded(NodeFetchStatus part) {
  // A failure that is over is reported as a first read.
  if (!IsEmpty(failed_status_ & part) && !pending_fetched_from_)
    pending_fetched_from_ = Without(fetch_status_, part);
  failed_status_ = Without(failed_status_, part);
  rereading_status_ = Without(rereading_status_, part);
  StatusOf(part) = scada::StatusCode::Good;
  AddFetchStatus(part);
  NotifyCallbacks();
}

scada::Status& NodeModelImpl::StatusOf(NodeFetchStatus part) {
  return part == NodeFetchStatus::ChildrenOnly ? children_status_ : status_;
}

void NodeModelImpl::StartReread() {
  const NodeFetchStatus parts = Without(failed_status_, rereading_status_);
  // Without a connection the answer is a long way off, and whoever asks is
  // better served by the failure there is.
  if (IsEmpty(parts) || !service_.channel_opened_ ||
      std::chrono::steady_clock::now() < reread_time_)
    return;
  rereading_status_ |= parts;
  OnFetchRequested(parts);
  // The other part may wait for the same server.
  service_.RetryParked(node_id_);
}

void NodeModelImpl::RereadOnReconnect() {
  reread_time_ = {};
  StartReread();
}

void NodeModelImpl::OnParked() {
  NotifyCallbacks();
}

bool NodeModelImpl::IsAnswered(NodeFetchStatus requested_status) const {
  const NodeFetchStatus answered =
      Without(fetch_status_, rereading_status_) & requested_status;
  const NodeFetchStatus missing = Without(requested_status, answered);
  if (IsEmpty(missing))
    return true;
  // The node itself failed, and its children wait for a connection. The other
  // way round the node is waited for: without it there is nothing to show.
  return Includes(answered, NodeFetchStatus::NodeOnly) && !status_ &&
         service_.IsParked(node_id_, missing);
}

void NodeModelImpl::OnChildrenFetched(
    scada::ReferenceDescriptions&& references) {
  auto shared_references =
      std::make_shared<scada::ReferenceDescriptions>(std::move(references));

  reference_request_ = std::make_shared<bool>(false);
  std::weak_ptr<bool> reference_request = reference_request_;
  std::weak_ptr<NodeModelImpl> weak_self = weak_from_this();
  CoSpawn(
      service_.executor_,
      [reference_request, weak_self, this, &service = service_,
       node_id = node_id_, shared_references]() -> Awaitable<void> {
        // Fetch every child target and its reference type. Residency comes
        // from the service's keep-alive window, which each GetNode() below
        // touches (see NodeServiceImpl::TouchKeepAlive); the cursors
        // themselves do not pin (node_ref.h).
        //
        // Issued in windows rather than one node at a time. Each fetch here
        // is independent of every other -- a child's attributes do not
        // depend on its sibling's, nor on its own reference type's -- so the
        // serial form was pure latency: a folder of N children cost ~2N
        // *sequential* round trips, and since ChildrenOnly is set only after
        // this loop, nothing above could render for the whole of it.
        //
        // StartFetch is what makes this small as well as fast. It is
        // idempotent per node (NodeServiceImpl::SpawnFetch dedupes on an
        // in-flight set), and Fetch() on an already-started node registers a
        // callback instead of issuing a second request -- see StartFetch's
        // Includes() branch below -- so the second pass of each window joins
        // work already running rather than starting it again. That is also
        // why the two passes must not be fused: fusing them is the serial
        // form again.
        //
        // Distinct ids only. Reference types repeat across nearly every
        // child, so a raw list is ~2N entries for ~N+2 distinct nodes and
        // would spend most of the window re-joining the same Organizes.
        std::vector<scada::NodeId> level;
        level.reserve(shared_references->size() + 2);
        {
          std::set<scada::NodeId> seen;
          for (const auto& ref : *shared_references) {
            for (const scada::NodeId& id :
                 {ref.node_id, ref.reference_type_id}) {
              if (seen.insert(id).second)
                level.push_back(id);
            }
          }
        }

        for (size_t begin = 0; begin < level.size();
             begin += kChildFetchWindow) {
          const size_t end = std::min(begin + kChildFetchWindow, level.size());
          for (size_t i = begin; i < end; ++i)
            service.GetNode(level[i]).StartFetch(NodeFetchStatus::NodeOnly);
          for (size_t i = begin; i < end; ++i) {
            co_await service.GetNode(level[i]).Fetch(NodeFetchStatus::NodeOnly);
          }
        }

        // |this| may only be touched past this point: |reference_request|
        // guards against both a superseding request and the model having
        // been released mid-flight (the flag dies with the model). The
        // service (captured by reference) and |node_id| (by value) stay
        // valid regardless, so the in-flight guard is always released.
        if (!reference_request.lock()) {
          service.ChildrenFetchSettled(node_id);
          co_return;
        }

        // Pin this model for the synchronous tail below. SetLoaded
        // fires NotifyCallbacks, which resumes other fetch coroutines that
        // can drop the last NodeRef to this model; without a self-pin the
        // ensuing notifications would touch a freed |this| (a
        // use-after-free observed as a client crash during object-tree
        // expansion). The pin is taken only here, not around the fetch
        // loop, so residency while fetching children is unchanged.
        auto self = weak_self.lock();
        if (!self) {
          service.ChildrenFetchSettled(node_id);
          co_return;
        }

        // Read before the deletion.
        if (deleted_) {
          service.ChildrenFetchSettled(node_id);
          co_return;
        }

        child_references_ = *shared_references;
        // The child fetches above pushed mirror references into this
        // resident model (see OnFetched); those edges are now reported by
        // |child_references_| too, so drop the mirrors to keep each edge
        // single.
        EraseReportedMirrorReferences();

        SetLoaded(NodeFetchStatus::ChildrenOnly);

        // Release the in-flight guard only now that the ChildrenOnly status
        // is applied: subsequent re-requests are satisfied by the status, so
        // they no longer re-spawn the fetch.
        service.ChildrenFetchSettled(node_id);

        NotifyStateChanged();
        NotifyModelChanged();
        // Last: an observer told the children are in reads them from the
        // snapshot published above.
        NotifyFetched();
      });
}

bool NodeModelImpl::HasReference(
    const scada::ReferenceDescription& reference) const {
  const auto same = [&reference](const scada::ReferenceDescription& other) {
    return IsSameReference(reference, other);
  };
  return std::ranges::any_of(node_state_.references, same) ||
         std::ranges::any_of(child_references_, same) ||
         std::ranges::any_of(mirror_references_, same);
}

NodeRef NodeModelImpl::GetAggregateDeclaration(
    const scada::NodeId& aggregate_declaration_id) const {
  if (!Includes(fetch_status_, NodeFetchStatus::NodeOnly) || !status_)
    return nullptr;

  NodeRef type_definition =
      scada::IsTypeDefinition(node_state_.node_class)
          ? NodeRef{node_id_, &service_}
          : service_.GetNode(node_state_.type_definition_id);

  // TODO: Optimize.
  for (; type_definition; type_definition = type_definition.supertype()) {
    for (const auto& aggregate :
         type_definition.targets(scada::id::Aggregates)) {
      if (aggregate.node_id() == aggregate_declaration_id)
        return aggregate;
    }
  }

  return nullptr;
}

NodeRef NodeModelImpl::GetAggregate(
    const scada::NodeId& aggregate_declaration_id) const {
  auto aggregate_declaration =
      GetAggregateDeclaration(aggregate_declaration_id);
  if (!aggregate_declaration)
    return nullptr;

  if (scada::IsTypeDefinition(node_state_.node_class))
    return aggregate_declaration;
  else
    return GetChild(aggregate_declaration.browse_name());
}

NodeRef NodeModelImpl::GetChild(const scada::QualifiedName& child_name) const {
  if (!Includes(fetch_status_, NodeFetchStatus::NodeOnly))
    return nullptr;

  // TODO: Optimize.
  for (const auto& child :
       GetTargets(scada::id::HierarchicalReferences, true)) {
    if (child.browse_name() == child_name)
      return child;
  }
  return nullptr;
}

NodeRef NodeModelImpl::GetTarget(const scada::NodeId& reference_type_id,
                                 bool forward) const {
  // An optimization for type definition.
  if (forward && reference_type_id == scada::id::HasTypeDefinition)
    return service_.GetNode(node_state_.type_definition_id);

  // Required to break the cycle. And an optimization for supertype.
  if (!forward && reference_type_id == scada::id::HasSubtype)
    return service_.GetNode(node_state_.supertype_id);

  // An optimization for parent.
  if (!forward && reference_type_id == scada::id::HierarchicalReferences) {
    if (!node_state_.parent_id.is_null())
      return service_.GetNode(node_state_.parent_id);

    if (!node_state_.supertype_id.is_null())
      return service_.GetNode(node_state_.supertype_id);
  }

  return GetReference(reference_type_id, forward, {}).target;
}

std::vector<NodeRef> NodeModelImpl::GetTargets(
    const scada::NodeId& reference_type_id,
    bool forward) const {
  std::vector<NodeRef> result;

  const auto& refs = GetReferences(reference_type_id, forward);
  result.reserve(refs.size());
  for (const auto& ref : refs)
    result.emplace_back(ref.target);

  return result;
}

NodeRef::Reference NodeModelImpl::GetReference(
    const scada::NodeId& reference_type_id,
    bool forward,
    const scada::NodeId& node_id) const {
  // TODO: Optimize.
  if (!forward && reference_type_id == scada::id::HierarchicalReferences &&
      node_id.is_null() && !node_state_.parent_id.is_null()) {
    return NodeRef::Reference{service_.GetNode(node_state_.reference_type_id),
                              service_.GetNode(node_state_.parent_id), false};
  }

  auto refs = GetReferences(reference_type_id, forward);
  if (refs.empty())
    return {};

  if (node_id.is_null())
    return refs.front();

  for (auto& ref : refs) {
    if (ref.target.node_id() == node_id)
      return ref;
  }
  return {};
}

std::vector<NodeRef::Reference> NodeModelImpl::GetReferences(
    const scada::NodeId& reference_type_id,
    bool forward) const {
  std::vector<NodeRef::Reference> result;

  // Whether a reference of type `ref_type_id` matches the requested
  // `reference_type_id`. Standard (namespace 0) reference types are resolved
  // statically — their subtype hierarchy is fixed and known without the
  // ReferenceType node being fetched, which matters for remote data where those
  // nodes are not resident. Custom, server-defined reference types are walked
  // through their nodes: `GetNode` starts the fetch of one that is not there,
  // so the reference is missed until its type arrives and found by a later
  // call. A client loads all types when it signs in, before anyone asks.
  auto matches = [&](const scada::NodeId& ref_type_id) {
    if (std::optional<bool> known =
            scada::IsStandardReferenceSubtype(ref_type_id, reference_type_id)) {
      return *known;
    }
    return IsSubtypeOf(service_.GetNode(ref_type_id), reference_type_id);
  };

  auto append_matching =
      [&](const std::vector<scada::ReferenceDescription>& references) {
        for (auto& ref : references) {
          if (ref.forward == forward && matches(ref.reference_type_id)) {
            result.push_back({service_.GetNode(ref.reference_type_id),
                              service_.GetNode(ref.node_id), ref.forward});
          }
        }
      };

  append_matching(node_state_.references);
  append_matching(mirror_references_);
  append_matching(child_references_);

  return result;
}

scada::Variant NodeModelImpl::GetAttribute(
    scada::AttributeId attribute_id) const {
  switch (attribute_id) {
    case scada::AttributeId::NodeId:
      return node_id_;

    case scada::AttributeId::NodeClass:
      if (!Includes(fetch_status_, NodeFetchStatus::NodeOnly) || !status_)
        return {};
      return static_cast<scada::Int32>(node_state_.node_class);

    case scada::AttributeId::BrowseName:
      if (!Includes(fetch_status_, NodeFetchStatus::NodeOnly) || !status_)
        return scada::QualifiedName{NodeIdToScadaString(node_id_)};
      // The browse name was fetched from a (possibly remote) server and may
      // be missing in malformed responses.
      return node_state_.attributes.browse_name;

    case scada::AttributeId::DisplayName:
      if (!Includes(fetch_status_, NodeFetchStatus::NodeOnly))
        return scada::ToLocalizedText(NodeIdToScadaString(node_id_));
      if (!status_)
        return scada::ToLocalizedText(ToString16(status_));
      else if (!node_state_.attributes.display_name.empty())
        return node_state_.attributes.display_name;
      else
        return scada::ToLocalizedText(
            node_state_.attributes.browse_name.name());

    case scada::AttributeId::Value:
      return node_state_.attributes.value.value_or(scada::Variant{});

    default:
      // Unsupported attributes yield an empty variant.
      return {};
  }
}

NodeRef NodeModelImpl::GetDataType() const {
  return service_.GetNode(node_state_.attributes.data_type);
}

void NodeModelImpl::SetError(const scada::Status& status) {
  scada::base::Check(status_.good());

  status_ = status;
}

void NodeModelImpl::OnFetchRequested(const NodeFetchStatus& requested_status) {
  service_.OnFetchNode(node_id_, requested_status);
}

// --- Fetch state machine ----------------------------------------------------

void NodeModelImpl::StartFetch(const NodeFetchStatus& requested_status,
                               FetchCallback callback) {
  StartReread();

  if (Includes(fetch_status_, requested_status)) {
    if (!callback)
      return;
    // Route through the callback queue instead of firing inline so a
    // callback that calls Fetch() on this or another model stays off
    // the current stack frame. NotifyCallbacks() is re-entrance-safe
    // (see |notifying_callbacks_|) and drains iteratively.
    fetch_callbacks_.emplace_back(requested_status, std::move(callback));
    NotifyCallbacks();

  } else {
    fetching_status_ |= requested_status;
    if (callback)
      fetch_callbacks_.emplace_back(requested_status, std::move(callback));
    // Only what is still missing. An observer that asks for the node and its
    // children on every change would otherwise read the node again while the
    // children load, and that read is itself a change: a loop.
    const NodeFetchStatus missing_status =
        Without(fetching_status_, fetch_status_);
    OnFetchRequested(missing_status);
    // The part there is may be a failure, which is an answer.
    NotifyCallbacks();
  }
}

Awaitable<void> NodeModelImpl::Fetch(const NodeFetchStatus& requested_status) {
  auto initiate = [this, requested_status]<typename Handler>(
                      Handler&& handler) mutable {
    auto completion =
        std::make_shared<std::decay_t<Handler>>(std::forward<Handler>(handler));
    StartFetch(
        requested_status,
        [completion = std::move(completion)]() mutable { (*completion)(); });
  };

  auto token = boost::asio::use_awaitable;
  co_await boost::asio::async_initiate<decltype(token), void()>(initiate,
                                                                token);
}

void NodeModelImpl::StartFetch(const NodeFetchStatus& requested_status) {
  StartFetch(requested_status, nullptr);
}

void NodeModelImpl::OnNodeDeleted() {
  // Gone, which is an answer to whatever is being read again.
  deleted_ = true;
  ++deletion_count_;
  failed_status_ = NodeFetchStatus::None;
  rereading_status_ = NodeFetchStatus::None;
  status_ = scada::StatusCode::Bad_WrongNodeId;
  children_status_ = scada::StatusCode::Bad_WrongNodeId;
  AddFetchStatus(NodeFetchStatus::Max);
  NotifyFetched();
  NotifyCallbacks();
}

void NodeModelImpl::OnNodeAddedAgain() {
  if (!deleted_)
    return;
  deleted_ = false;
  failed_status_ = NodeFetchStatus::NodeAndChildren;
  reread_time_ = {};
  StartReread();
}

void NodeModelImpl::AddFetchStatus(NodeFetchStatus fetch_status) {
  if (Includes(fetch_status_, fetch_status))
    return;

  // Several steps before one NotifyFetched report one event, from the status
  // the first of them left.
  if (!pending_fetched_from_)
    pending_fetched_from_ = fetch_status_;
  fetch_status_ |= fetch_status;
  fetching_status_ |= fetch_status;

  NotifyCallbacks();
}

void NodeModelImpl::NotifyCallbacks() {
  if (callback_lock_count_ != 0)
    return;

  // If a callback being invoked below calls Fetch() which calls back
  // into NotifyCallbacks, let the outermost frame own the drain —
  // nested calls return immediately and the outer while-loop picks
  // up whatever the callback enqueued.
  if (notifying_callbacks_)
    return;
  scada::base::AutoReset<bool> drain_guard{&notifying_callbacks_, true};

  while (true) {
    std::vector<FetchCallback> callbacks;
    for (auto it = fetch_callbacks_.begin(); it != fetch_callbacks_.end();) {
      if (!it->second) {
        it = fetch_callbacks_.erase(it);
      } else if (IsAnswered(it->first)) {
        callbacks.emplace_back(std::move(it->second));
        it = fetch_callbacks_.erase(it);
      } else {
        ++it;
      }
    }

    if (fetch_callbacks_.empty())
      fetch_callbacks_.shrink_to_fit();

    if (callbacks.empty())
      break;

    for (auto& callback : callbacks)
      callback();
  }
}

void NodeModelImpl::NotifyModelChanged() {
  if (callback_lock_count_ != 0) {
    pending_model_changed_ = true;
    return;
  }

  pending_model_changed_ = false;

  scada::ModelChangeEvent event{node_id_, node_state_.type_definition_id,
                                scada::ModelChangeEvent::ReferenceAdded |
                                    scada::ModelChangeEvent::ReferenceDeleted};

  // The service emits the per-node signal (via its subscription table) and the
  // service-wide signal.
  service_.NotifyModelChanged(event);
}

void NodeModelImpl::NotifySemanticChanged() {
  if (callback_lock_count_ != 0) {
    pending_semantic_changed_ = true;
    return;
  }

  pending_semantic_changed_ = false;

  service_.NotifySemanticsChanged(node_id_);
}

void NodeModelImpl::NotifyFetched() {
  if (callback_lock_count_ != 0 || !pending_fetched_from_)
    return;

  const NodeFetchedEvent event{node_id_, *pending_fetched_from_};
  pending_fetched_from_.reset();

  // The service emits the per-node signal (via its subscription table) and the
  // service-wide signal.
  service_.NotifyNodeFetched(event);
}

void NodeModelImpl::NotifyStateChanged() {
  if (callback_lock_count_ != 0) {
    pending_state_changed_ = true;
    return;
  }

  pending_state_changed_ = false;

  // Build a self-contained snapshot: the working state plus the mirror and
  // the fetched child references, which are kept apart from it. Published
  // snapshots are never mutated — holders keep a frozen, consistent view.
  auto state = node_state_;
  state.references.insert(state.references.end(), mirror_references_.begin(),
                          mirror_references_.end());
  state.references.insert(state.references.end(), child_references_.begin(),
                          child_references_.end());

  const NodeStateChangedEvent event{
      node_id_, std::make_shared<const scada::NodeState>(std::move(state)),
      fetch_status_};

  // The service emits the per-node signal (via its subscription table) and the
  // service-wide signal.
  service_.NotifyNodeStateChanged(event);
}

}  // namespace v3
