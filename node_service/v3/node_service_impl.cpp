#include "node_service/v3/node_service_impl.h"

#include "base/awaitable.h"
#include "base/check.h"
#include "node_service/node_util.h"
#include "node_service/v3/node_fetcher.h"
#include "node_service/v3/node_model_impl.h"
#include "scada/attribute_service.h"
#include "scada/standard_node_ids.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace v3 {

// How many changed nodes are read again at once: an import or a mass edit
// reports thousands of changes in a row.
constexpr size_t kRefreshWindow = 16;

namespace {

// Whether the node has been read, so that there is a state to bring up to date.
bool IsRefreshable(const NodeModelImpl& model) {
  return Includes(model.GetFetchStatus(), NodeFetchStatus::NodeOnly) &&
         model.GetStatus().good();
}

// The same of its children.
bool AreChildrenRefreshable(const NodeModelImpl& model) {
  return Includes(model.GetFetchStatus(), NodeFetchStatus::ChildrenOnly) &&
         model.GetChildrenStatus().good();
}

std::unique_ptr<IViewEventsSubscription> MakeViewEventsSubscription(
    AnyExecutor executor,
    scada::MonitoredItemService& monitored_item_service,
    scada::ViewEvents& events,
    const ViewEventsProvider& provider) {
  if (provider)
    return provider(events);
  return std::make_unique<ViewEventsSubscription>(
      executor, monitored_item_service, events);
}

}  // namespace

NodeServiceImpl::NodeServiceImpl(NodeServiceImplContext&& context)
    : NodeServiceImplContext(std::move(context)),
      view_events_subscription_{
          MakeViewEventsSubscription(executor_,
                                     monitored_item_service_,
                                     *this,
                                     view_events_provider_)} {}

NodeServiceImpl::~NodeServiceImpl() {
  // The waiters resume later, find the service gone and end. A gate that is
  // never settled would keep them, and the models they hold, for good.
  for (const auto& [node_id, ended] : node_fetch_waiters_)
    ended.Complete();
}

std::shared_ptr<NodeModelImpl> NodeServiceImpl::GetNodeModelForRead(
    const scada::NodeId& node_id) {
  auto node = GetNodeModel(node_id);
  if (node)
    node->StartFetch(NodeFetchStatus::NodeOnly);
  return node;
}

NodeRef NodeServiceImpl::GetNode(const scada::NodeId& node_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? NodeRef{node_id, this} : nullptr;
}

scada::Status NodeServiceImpl::GetStatus(const scada::NodeId& node_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetStatus()
              : scada::Status{scada::StatusCode::Bad_WrongNodeId};
}

scada::Status NodeServiceImpl::GetChildrenStatus(const scada::NodeId& node_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetChildrenStatus()
              : scada::Status{scada::StatusCode::Bad_WrongNodeId};
}

NodeFetchStatus NodeServiceImpl::GetFetchStatus(const scada::NodeId& node_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetFetchStatus() : NodeFetchStatus{};
}

Awaitable<void> NodeServiceImpl::Fetch(
    const scada::NodeId& node_id,
    const NodeFetchStatus& requested_status) {
  auto node = GetNodeModelForRead(node_id);
  if (node)
    co_await node->Fetch(requested_status);
}

void NodeServiceImpl::StartFetch(const scada::NodeId& node_id,
                                 const NodeFetchStatus& requested_status) {
  if (auto node = GetNodeModel(node_id))
    node->StartFetch(requested_status);
}

scada::Variant NodeServiceImpl::GetAttribute(const scada::NodeId& node_id,
                                             scada::AttributeId attribute_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetAttribute(attribute_id) : scada::Variant{};
}

NodeRef NodeServiceImpl::GetDataType(const scada::NodeId& node_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetDataType() : nullptr;
}

NodeRef::Reference NodeServiceImpl::GetReference(
    const scada::NodeId& node_id,
    const scada::NodeId& reference_type_id,
    bool forward,
    const scada::NodeId& target_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetReference(reference_type_id, forward, target_id)
              : NodeRef::Reference{};
}

std::vector<NodeRef::Reference> NodeServiceImpl::GetReferences(
    const scada::NodeId& node_id,
    const scada::NodeId& reference_type_id,
    bool forward) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetReferences(reference_type_id, forward)
              : std::vector<NodeRef::Reference>{};
}

NodeRef NodeServiceImpl::GetTarget(const scada::NodeId& node_id,
                                   const scada::NodeId& reference_type_id,
                                   bool forward) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetTarget(reference_type_id, forward) : nullptr;
}

std::vector<NodeRef> NodeServiceImpl::GetTargets(
    const scada::NodeId& node_id,
    const scada::NodeId& reference_type_id,
    bool forward) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetTargets(reference_type_id, forward)
              : std::vector<NodeRef>{};
}

NodeRef NodeServiceImpl::GetAggregate(
    const scada::NodeId& node_id,
    const scada::NodeId& aggregate_declaration_id) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetAggregate(aggregate_declaration_id) : nullptr;
}

NodeRef NodeServiceImpl::GetChild(const scada::NodeId& node_id,
                                  const scada::QualifiedName& child_name) {
  auto node = GetNodeModelForRead(node_id);
  return node ? node->GetChild(child_name) : NodeRef{};
}

scada::node NodeServiceImpl::GetScadaNode(const scada::NodeId& node_id) {
  if (node_id.is_null())
    return {};

  // A scada::node is a pure {services, node_id} cursor: build it from the
  // context's client rather than the (possibly evicted) node model, so
  // read/write/subscribe through it works regardless of residency.
  return scada_client_.node(node_id);
}

// Node-scoped subscriptions live in the service's subscription table, not on
// the model. Subscribing no longer materializes or pins the node's model:
// remote change events reach per-node observers through the service's
// On*/Notify* path regardless of residency (see OnModelChanged /
// OnNodeSemanticsChanged), and local model-driven notifications only fire while
// a fetch keeps the model resident anyway.
boost::signals2::scoped_connection NodeServiceImpl::SubscribeModelChanged(
    const scada::NodeId& node_id,
    const ModelChangedCallback& callback) {
  if (node_id.is_null())
    return {};
  return subscription_table_.SubscribeModelChanged(node_id, callback);
}

boost::signals2::scoped_connection
NodeServiceImpl::SubscribeNodeSemanticChanged(
    const scada::NodeId& node_id,
    const NodeSemanticChangedCallback& callback) {
  if (node_id.is_null())
    return {};
  return subscription_table_.SubscribeNodeSemanticChanged(node_id, callback);
}

boost::signals2::scoped_connection NodeServiceImpl::SubscribeNodeFetched(
    const scada::NodeId& node_id,
    const NodeFetchedCallback& callback) {
  if (node_id.is_null())
    return {};
  return subscription_table_.SubscribeNodeFetched(node_id, callback);
}

boost::signals2::scoped_connection NodeServiceImpl::SubscribeNodeStateChanged(
    const scada::NodeId& node_id,
    const NodeStateChangedCallback& callback) {
  if (node_id.is_null())
    return {};
  return subscription_table_.SubscribeNodeStateChanged(node_id, callback);
}

std::shared_ptr<NodeModelImpl> NodeServiceImpl::GetNodeModel(
    const scada::NodeId& node_id) {
  if (node_id.is_null())
    return nullptr;

  auto& entry = registry_->nodes[node_id];
  auto node = entry.lock();
  if (!node) {
    node = std::make_shared<NodeModelImpl>(*this, registry_, node_id);
    entry = node;
  }

  TouchKeepAlive(node);
  return node;
}

std::shared_ptr<NodeModelImpl> NodeServiceImpl::FindNodeModel(
    const scada::NodeId& node_id) const {
  auto i = registry_->nodes.find(node_id);
  return i != registry_->nodes.end() ? i->second.lock() : nullptr;
}

void NodeServiceImpl::TouchKeepAlive(std::shared_ptr<NodeModelImpl> model) {
  // A deleted one goes as soon as nothing is read for it, or a node created
  // again while this client was offline would stay deleted here.
  if (keep_alive_capacity_ == 0 || model->deleted())
    return;

  if (auto i = keep_alive_index_.find(model->node_id());
      i != keep_alive_index_.end()) {
    keep_alive_list_.splice(keep_alive_list_.begin(), keep_alive_list_,
                            i->second);
    return;
  }

  // Copy the key out before the insert: the insert std::moves `model`, and the
  // right-hand side is sequenced before the left, so reading model->node_id()
  // in the subscript would touch a moved-from pointer. Keep this copy.
  const scada::NodeId node_id = model->node_id();
  keep_alive_index_[node_id] =
      keep_alive_list_.insert(keep_alive_list_.begin(), std::move(model));

  while (keep_alive_list_.size() > keep_alive_capacity_) {
    keep_alive_index_.erase(keep_alive_list_.back()->node_id());
    // May destroy the model, which unregisters itself from the registry.
    keep_alive_list_.pop_back();
  }
}

void NodeServiceImpl::RemoveFromKeepAlive(const scada::NodeId& node_id) {
  if (auto i = keep_alive_index_.find(node_id); i != keep_alive_index_.end()) {
    auto list_iterator = i->second;
    keep_alive_index_.erase(i);
    // May destroy the model, which unregisters itself from the registry.
    keep_alive_list_.erase(list_iterator);
  }
}

boost::signals2::scoped_connection NodeServiceImpl::SubscribeModelChanged(
    const ModelChangedCallback& callback) const {
  return signals_.model_changed.connect(callback);
}

boost::signals2::scoped_connection
NodeServiceImpl::SubscribeNodeSemanticChanged(
    const NodeSemanticChangedCallback& callback) const {
  return signals_.node_semantic_changed.connect(callback);
}

boost::signals2::scoped_connection NodeServiceImpl::SubscribeNodeFetched(
    const NodeFetchedCallback& callback) const {
  return signals_.node_fetched.connect(callback);
}

boost::signals2::scoped_connection NodeServiceImpl::SubscribeNodeStateChanged(
    const NodeStateChangedCallback& callback) const {
  return signals_.node_state_changed.connect(callback);
}

void NodeServiceImpl::NotifyModelChanged(const scada::ModelChangeEvent& event) {
  subscription_table_.EmitModelChanged(event);
  signals_.model_changed(event);
}

void NodeServiceImpl::NotifySemanticsChanged(const scada::NodeId& node_id) {
  subscription_table_.EmitNodeSemanticChanged(node_id);
  signals_.node_semantic_changed(node_id);
}

void NodeServiceImpl::NotifyNodeStateChanged(
    const NodeStateChangedEvent& event) {
  subscription_table_.EmitNodeStateChanged(event);
  signals_.node_state_changed(event);
}

void NodeServiceImpl::NotifyNodeFetched(const NodeFetchedEvent& event) {
  subscription_table_.EmitNodeFetched(event);
  signals_.node_fetched(event);
}

void NodeServiceImpl::OnModelChanged(const scada::ModelChangeEvent& event) {
  // Service-wide observers are notified regardless of whether the node is
  // resident: consumers that don't hold a NodeRef to the node still rely on
  // remote model-change events (e.g. to decide whether to fetch it).
  NotifyModelChanged(event);

  if (event.verb & scada::ModelChangeEvent::NodeDeleted) {
    // Tombstone the resident model so per-node observers see the deletion,
    // and drop our keep-alive pin: once external holders release the node it
    // unregisters itself, and a later GetNode starts from a fresh model.
    if (auto node = FindNodeModel(event.node_id))
      node->OnModelChanged(event);
    added_while_fetched_.erase(event.node_id);
    disconnected_fetch_nodes_.erase(event.node_id);
    pending_fetch_nodes_.erase(event.node_id);
    RemoveFromKeepAlive(event.node_id);
    return;
  }

  if (event.verb & scada::ModelChangeEvent::NodeAdded) {
    // Resident only if somebody still holds it from before a deletion.
    if (const std::shared_ptr<NodeModelImpl> node =
            FindNodeModel(event.node_id)) {
      // What is being read was asked for before the deletion.
      if (node_fetch_in_flight_.contains(event.node_id) ||
          children_fetch_in_flight_.contains(event.node_id)) {
        added_while_fetched_.insert_or_assign(event.node_id, node);
      } else {
        node->OnNodeAddedAgain();
      }
    }
    return;
  }

  if (auto node = FindNodeModel(event.node_id))
    node->OnModelChanged(event);

  // Observers hear of the change at once above, as they do for a node that is
  // not resident, and again once its new state is in.
  RequestRefresh(event.node_id);
}

void NodeServiceImpl::OnNodeSemanticsChanged(
    const scada::SemanticChangeEvent& event) {
  // Service-wide and per-node observers both hear about every remote semantic
  // change; NotifySemanticsChanged emits the per-node signal via the
  // subscription table, so no resident model is required for routing.
  NotifySemanticsChanged(event.node_id);

  // They are told again once the new state of a resident node is in.
  RequestRefresh(event.node_id);
}

void NodeServiceImpl::OnFetchNode(const scada::NodeId& node_id,
                                  const NodeFetchStatus& requested_status) {
  if (!channel_opened_) {
    auto& pending = pending_fetch_nodes_[node_id];
    pending.status |= requested_status;
    if (!pending.model)
      pending.model = FindNodeModel(node_id);
    return;
  }

  SpawnFetch(node_id, requested_status, FindNodeModel(node_id));
}

void NodeServiceImpl::SpawnFetch(const scada::NodeId& node_id,
                                 const NodeFetchStatus& requested_status,
                                 std::shared_ptr<NodeModelImpl> model) {
  // Guard against duplicate in-flight fetches: NodeModelImpl re-requests until
  // the status is fetched, and the injected NodeFetcher does not dedupe.
  // `insert` returns false when a fetch is already running for this node, in
  // which case the requester's callback is already queued on the model and will
  // fire when that fetch resolves.
  if (Includes(requested_status, NodeFetchStatus::NodeOnly) &&
      node_fetch_in_flight_.insert(node_id).second) {
    CoSpawn(executor_,
            [this, alive = std::weak_ptr<bool>{alive_}, fetcher = node_fetcher_,
             node_id, pin = model]() mutable -> Awaitable<void> {
              auto node_state = co_await fetcher->FetchNode(node_id);
              if (alive.expired())
                co_return;
              node_fetch_in_flight_.erase(node_id);
              // The pin keeps the requesting model resident for the duration of
              // the fetch; if it is gone anyway, nobody is interested.
              if (!pin) {
                OnNodeFetchEnded(node_id);
                co_return;
              }
              if (node_state.ok()) {
                Unpark(node_id, NodeFetchStatus::NodeOnly);
                ProcessFetchedNodes({std::move(*node_state)});
              } else if (node_state.status().code() ==
                         scada::StatusCode::Bad_Disconnected) {
                // The node's server is down, which is not the node being
                // missing: kept for RetryDisconnectedFetches.
                Park(pin, NodeFetchStatus::NodeOnly, node_state.status());
              } else {
                ProcessFetchError(node_id, NodeFetchStatus::NodeOnly,
                                  node_state.status());
              }
              OnNodeFetchEnded(node_id);
            });
  }
  if (Includes(requested_status, NodeFetchStatus::ChildrenOnly) &&
      children_fetch_in_flight_.insert(node_id).second) {
    CoSpawn(executor_,
            [this, alive = std::weak_ptr<bool>{alive_}, fetcher = node_fetcher_,
             node_id, pin = std::move(model)]() mutable -> Awaitable<void> {
              auto references = co_await fetcher->FetchChildren(node_id);
              if (alive.expired())
                co_return;
              // Do NOT release children_fetch_in_flight_ here. A successful
              // fetch hands the references to OnChildrenFetched, which spawns a
              // long async tail that fetches each child (and its reference
              // type) before it applies the ChildrenOnly status bit. Clearing
              // the guard now — before that bit is set — lets a view that
              // re-reads on the tail's own child-fetch notifications re-request
              // and re-spawn the children fetch, which livelocks (the tail
              // never gets to settle). The guard is cleared by
              // ChildrenFetchSettled once the tail applies the status (or
              // immediately below on the no-model / error paths, where no tail
              // runs).
              if (!pin) {
                children_fetch_in_flight_.erase(node_id);
                co_return;
              }
              if (references.ok()) {
                Unpark(node_id, NodeFetchStatus::ChildrenOnly);
                ProcessFetchedChildren(node_id, std::move(*references));
              } else if (references.status().code() ==
                         scada::StatusCode::Bad_Disconnected) {
                children_fetch_in_flight_.erase(node_id);
                Park(pin, NodeFetchStatus::ChildrenOnly, references.status());
                OnFetchSettled(node_id);
              } else {
                // First, so that whoever is told of the failure can ask again.
                children_fetch_in_flight_.erase(node_id);
                ProcessFetchError(node_id, NodeFetchStatus::ChildrenOnly,
                                  references.status());
                OnFetchSettled(node_id);
              }
            });
  }
}

void NodeServiceImpl::Park(const std::shared_ptr<NodeModelImpl>& model,
                           NodeFetchStatus part,
                           scada::Status status) {
  // It is let go, so that a node created again since then is read afresh.
  if (model->deleted())
    return;
  PendingNodeFetch& parked = disconnected_fetch_nodes_[model->node_id()];
  parked.status |= part;
  parked.model = model;
  if (model->IsRereading(part)) {
    // Known to have failed already: whoever waits goes on, and whoever asks
    // later has it sent again. The server may be one behind a proxy, of whose
    // return nobody here is told.
    model->OnFetchError(part, std::move(status));
  } else {
    model->OnParked();
  }
}

bool NodeServiceImpl::IsParked(const scada::NodeId& node_id,
                               NodeFetchStatus part) const {
  for (const auto* fetches :
       {&disconnected_fetch_nodes_, &pending_fetch_nodes_}) {
    const auto i = fetches->find(node_id);
    if (i != fetches->end() && Includes(i->second.status, part))
      return true;
  }
  return false;
}

void NodeServiceImpl::RetryParked(const scada::NodeId& node_id) {
  if (auto parked = disconnected_fetch_nodes_.extract(node_id)) {
    SpawnFetch(node_id, parked.mapped().status,
               std::move(parked.mapped().model));
  }
}

void NodeServiceImpl::Unpark(const scada::NodeId& node_id,
                             NodeFetchStatus part) {
  const auto i = disconnected_fetch_nodes_.find(node_id);
  if (i == disconnected_fetch_nodes_.end())
    return;
  i->second.status = Without(i->second.status, part);
  if (IsEmpty(i->second.status))
    disconnected_fetch_nodes_.erase(i);
}

void NodeServiceImpl::ChildrenFetchSettled(const scada::NodeId& node_id) {
  children_fetch_in_flight_.erase(node_id);
  OnFetchSettled(node_id);
}

void NodeServiceImpl::OnNodeFetchEnded(const scada::NodeId& node_id) {
  if (auto waiting = node_fetch_waiters_.extract(node_id))
    waiting.mapped().Complete();
  OnFetchSettled(node_id);
}

void NodeServiceImpl::OnFetchSettled(const scada::NodeId& node_id) {
  if (added_while_fetched_.contains(node_id) &&
      !node_fetch_in_flight_.contains(node_id) &&
      !children_fetch_in_flight_.contains(node_id)) {
    added_while_fetched_.extract(node_id).mapped()->OnNodeAddedAgain();
  }
  if (refreshes_after_fetch_.erase(node_id) != 0)
    RequestRefresh(node_id);
}

void NodeServiceImpl::RequestRefresh(const scada::NodeId& node_id) {
  // What is being loaded may have been read before the change, so it is read
  // once more afterwards. What is loaded already does not wait for it: the
  // children of a node can wait for a server that is down.
  if (node_fetch_in_flight_.contains(node_id) ||
      children_fetch_in_flight_.contains(node_id)) {
    refreshes_after_fetch_.insert(node_id);
  }

  const std::shared_ptr<NodeModelImpl> model = FindNodeModel(node_id);
  if (!model)
    return;
  if (!IsRefreshable(*model)) {
    // Its children may be in, and are as they were before the change. They are
    // brought up to date once the node itself is read again.
    if (model->HasFailed(NodeFetchStatus::NodeOnly))
      refreshes_after_fetch_.insert(node_id);
    return;
  }

  const auto [i, inserted] =
      refreshes_.try_emplace(node_id, RefreshState::Queued);
  if (!inserted) {
    if (i->second == RefreshState::Running)
      i->second = RefreshState::RunningAndChangedAgain;
    return;
  }

  refresh_queue_.push_back(node_id);
  StartQueuedRefreshes();
}

void NodeServiceImpl::StartQueuedRefreshes() {
  while (running_refresh_count_ < kRefreshWindow && !refresh_queue_.empty()) {
    const scada::NodeId node_id = std::move(refresh_queue_.front());
    refresh_queue_.pop_front();

    std::shared_ptr<NodeModelImpl> model = FindNodeModel(node_id);
    if (!model || !IsRefreshable(*model)) {
      refreshes_.erase(node_id);
      continue;
    }

    refreshes_[node_id] = RefreshState::Running;
    ++running_refresh_count_;
    CoSpawn(executor_,
            [this, alive = std::weak_ptr<bool>{alive_}, node_id,
             pin = std::move(model)]() mutable -> Awaitable<void> {
              // The slot is given back also when a fetch throws, or a few such
              // would stop every later refresh. CoSpawn logs the exception.
              std::exception_ptr exception;
              try {
                co_await RefreshNode(std::move(pin));
              } catch (...) {
                exception = std::current_exception();
              }
              if (!alive.expired())
                OnRefreshFinished(node_id);
              if (exception)
                std::rethrow_exception(exception);
            });
  }
}

void NodeServiceImpl::OnRefreshFinished(const scada::NodeId& node_id) {
  --running_refresh_count_;
  const auto i = refreshes_.find(node_id);
  const bool changed_again = i->second == RefreshState::RunningAndChangedAgain;
  refreshes_.erase(i);
  if (changed_again)
    RequestRefresh(node_id);
  StartQueuedRefreshes();
}

Awaitable<void> NodeServiceImpl::FetchNewNodes(
    scada::ReferenceDescriptions references) {
  const std::weak_ptr<bool> alive = alive_;

  std::vector<scada::NodeId> node_ids;
  std::set<scada::NodeId> seen;
  for (const auto& ref : references) {
    for (const scada::NodeId& id : {ref.node_id, ref.reference_type_id}) {
      if (!seen.insert(id).second)
        continue;
      const std::shared_ptr<NodeModelImpl> model = FindNodeModel(id);
      if (!model ||
          !Includes(model->GetFetchStatus(), NodeFetchStatus::NodeOnly)) {
        node_ids.push_back(id);
      }
    }
  }

  for (size_t begin = 0; begin < node_ids.size(); begin += kRefreshWindow) {
    const size_t end = std::min(begin + kRefreshWindow, node_ids.size());
    for (size_t i = begin; i < end; ++i)
      StartFetch(node_ids[i], NodeFetchStatus::NodeOnly);
    for (size_t i = begin; i < end; ++i) {
      if (!node_fetch_in_flight_.contains(node_ids[i]))
        continue;
      const scada::base::AsyncCompletion ended =
          node_fetch_waiters_.try_emplace(node_ids[i], executor_).first->second;
      co_await ended.Wait();
      if (alive.expired())
        co_return;
    }
  }
}

Awaitable<void> NodeServiceImpl::RefreshNode(
    std::shared_ptr<NodeModelImpl> model) {
  const std::weak_ptr<bool> alive = alive_;
  const std::shared_ptr<NodeFetcher> fetcher = node_fetcher_;
  const scada::NodeId node_id = model->node_id();

  // What cannot be read stays as it was: old, but of a node known to be there.
  // One that is gone is reported by its own event.
  const auto on_error = [&](const scada::Status& status) {
    if (status.code() == scada::StatusCode::Bad_Disconnected)
      disconnected_refreshes_.insert(node_id);
  };

  const int deletion_count = model->deletion_count();
  auto node_state = co_await fetcher->RefetchNode(model->node_state());
  // It may also have been deleted meanwhile, here and below.
  if (alive.expired() || !IsRefreshable(*model))
    co_return;
  if (!node_state.ok()) {
    on_error(node_state.status());
    co_return;
  }

  std::optional<scada::ReferenceDescriptions> children;
  if (AreChildrenRefreshable(*model)) {
    auto references = co_await fetcher->RefetchChildren(node_id);
    if (alive.expired())
      co_return;
    if (references.ok()) {
      children = std::move(*references);
      // Whoever is told of a new child can read it.
      co_await FetchNewNodes(*children);
      if (alive.expired())
        co_return;
    } else {
      on_error(references.status());
    }
  }

  // A change of a property is reported for the node that has it.
  struct Property {
    std::shared_ptr<NodeModelImpl> model;
    int state_version = 0;
  };
  std::vector<scada::NodeId> property_ids;
  std::vector<Property> properties;
  for (scada::NodeId& property_id : model->GetPropertyIds()) {
    std::shared_ptr<NodeModelImpl> property = FindNodeModel(property_id);
    if (property && IsRefreshable(*property)) {
      const int state_version = property->state_version();
      properties.push_back({std::move(property), state_version});
      property_ids.push_back(std::move(property_id));
    }
  }
  std::vector<std::optional<scada::Variant>> values;
  if (!property_ids.empty()) {
    auto fetched_values =
        co_await fetcher->FetchValues(std::move(property_ids));
    if (alive.expired())
      co_return;
    if (fetched_values.ok())
      values = std::move(*fetched_values);
    else
      on_error(fetched_values.status());
  }

  // Created again since, it is another node.
  if (!IsRefreshable(*model) || model->deletion_count() != deletion_count)
    co_return;

  // All is applied before anyone is told, so that a handler of any of these
  // notifications reads the new state of the node and of its properties.
  model->OnRefreshed(std::move(*node_state), std::move(children));
  std::vector<std::shared_ptr<NodeModelImpl>> refreshed;
  bool properties_changed = false;
  for (size_t i = 0; i < std::min(values.size(), properties.size()); ++i) {
    Property& property = properties[i];
    // Unread, deleted, or read again on its own since: that value is newer.
    if (!values[i] || !IsRefreshable(*property.model) ||
        property.model->state_version() != property.state_version) {
      continue;
    }
    properties_changed |=
        property.model->OnValueRefreshed(std::move(*values[i]));
    refreshed.push_back(std::move(property.model));
  }
  if (properties_changed)
    model->OnPropertiesRefreshed();
  refreshed.push_back(std::move(model));

  for (const std::shared_ptr<NodeModelImpl>& node : refreshed)
    node->OnFetchCompleted();
}

void NodeServiceImpl::ProcessFetchedNodes(
    std::vector<scada::NodeState>&& node_states) {
  // Must update all nodes at first, then notify all together.
  // TODO: Simplify

  // Fetch results apply only to resident models; hold them across both loops
  // so the OnFetched/OnFetchCompleted pairing stays balanced even if a
  // notification drops the last external pin.
  std::vector<std::shared_ptr<NodeModelImpl>> nodes;
  nodes.reserve(node_states.size());
  for (auto& node_state : node_states)
    nodes.push_back(FindNodeModel(node_state.node_id));

  for (size_t i = 0; i < node_states.size(); ++i) {
    if (nodes[i])
      nodes[i]->OnFetched(node_states[i]);
  }

  for (size_t i = 0; i < node_states.size(); ++i) {
    if (nodes[i])
      nodes[i]->OnFetchCompleted();
  }
}

void NodeServiceImpl::ProcessFetchError(const scada::NodeId& node_id,
                                        NodeFetchStatus part,
                                        scada::Status status) {
  // Only resident models can have requested a fetch; never create a model
  // just to record an error for it.
  const std::shared_ptr<NodeModelImpl> model = FindNodeModel(node_id);
  if (!model)
    return;
  model->OnFetchError(part, std::move(status));
}

void NodeServiceImpl::ProcessFetchedChildren(
    const scada::NodeId& node_id,
    scada::ReferenceDescriptions&& references) {
  if (auto node = FindNodeModel(node_id)) {
    // OnChildrenFetched owns the in-flight guard from here: its tail calls
    // ChildrenFetchSettled once the ChildrenOnly status is applied.
    node->OnChildrenFetched(std::move(references));
  } else {
    // No resident model to apply the children to, so no tail will settle the
    // guard — release it here.
    ChildrenFetchSettled(node_id);
  }
}

void NodeServiceImpl::OnChannelOpened() {
  scada::base::Check(!channel_opened_);
  channel_opened_ = true;

  auto pending_fetch_nodes = std::move(pending_fetch_nodes_);
  pending_fetch_nodes_.clear();

  for (auto& [node_id, pending] : pending_fetch_nodes)
    SpawnFetch(node_id, pending.status, std::move(pending.model));

  // What failed as the connection went.
  RetryDisconnectedFetches();
}

void NodeServiceImpl::RetryDisconnectedFetches() {
  auto parked = std::move(disconnected_fetch_nodes_);
  disconnected_fetch_nodes_.clear();
  for (auto& [node_id, pending] : parked) {
    SpawnFetch(node_id, pending.status, pending.model);
    // Its children may have failed for the same reason.
    pending.model->RereadOnReconnect();
  }

  const auto refreshes = std::exchange(disconnected_refreshes_, {});
  for (const scada::NodeId& node_id : refreshes)
    RequestRefresh(node_id);
}

void NodeServiceImpl::OnChannelClosed() {
  scada::base::Check(channel_opened_);
  scada::base::Check(pending_fetch_nodes_.empty());

  channel_opened_ = false;
}

size_t NodeServiceImpl::GetPendingTaskCount() const {
  return pending_fetch_nodes_.size();
}

}  // namespace v3
