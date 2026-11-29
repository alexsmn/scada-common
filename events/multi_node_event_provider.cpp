#include "events/multi_node_event_provider.h"

#include "events/event_set.h"

#include <vector>

MultiNodeEventProvider::MultiNodeEventProvider() = default;

MultiNodeEventProvider::~MultiNodeEventProvider() {
  for (const auto& [key, provider] : providers_) {
    provider->RemoveObserver(*this);
    for (const auto& [item_id, observer] : item_observers_)
      provider->RemoveItemObserver(item_id, *observer);
  }
}

void MultiNodeEventProvider::AddProvider(
    Key key,
    std::shared_ptr<NodeEventProvider> provider) {
  RemoveProvider(key);
  if (providers_.empty())
    severity_min_ = provider->severity_min();
  else
    provider->SetSeverityMin(severity_min_);
  provider->AddObserver(*this);
  for (const auto& [item_id, observer] : item_observers_)
    provider->AddItemObserver(item_id, *observer);
  providers_.emplace(key, std::move(provider));
  Sync();
}

void MultiNodeEventProvider::RemoveProvider(Key key) {
  const auto it = providers_.find(key);
  if (it == providers_.end())
    return;
  it->second->RemoveObserver(*this);
  for (const auto& [item_id, observer] : item_observers_)
    it->second->RemoveItemObserver(item_id, *observer);
  providers_.erase(it);
  Sync();
  // The removed provider's events are gone; tell the views.
  OnEvents({});
}

scada::EventSeverity MultiNodeEventProvider::severity_min() const {
  return severity_min_;
}

void MultiNodeEventProvider::SetSeverityMin(scada::EventSeverity severity) {
  severity_min_ = severity;
  for (const auto& [key, provider] : providers_)
    provider->SetSeverityMin(severity);
  Sync();
}

const NodeEventProvider::EventContainer&
MultiNodeEventProvider::current_events() const {
  return events_;
}

const EventSet* MultiNodeEventProvider::GetItemUnackedEvents(
    const scada::NodeId& item_id) const {
  // An item is one server's node, so at most one child has events for it.
  for (const auto& [key, provider] : providers_) {
    const EventSet* events = provider->GetItemUnackedEvents(item_id);
    if (events && !events->empty())
      return events;
  }
  return nullptr;
}

void MultiNodeEventProvider::AcknowledgeEvent(scada::EventId event_id) {
  for (const auto& [key, provider] : providers_) {
    if (provider->current_events().contains(event_id)) {
      provider->AcknowledgeEvent(event_id);
      return;
    }
  }
  // An id no list holds goes where a single server's list would have sent
  // it: to the first provider, the primary.
  if (!providers_.empty())
    providers_.begin()->second->AcknowledgeEvent(event_id);
}

void MultiNodeEventProvider::AcknowledgeItemEvents(
    const scada::NodeId& item_id) {
  for (const auto& [key, provider] : providers_)
    provider->AcknowledgeItemEvents(item_id);
}

void MultiNodeEventProvider::AcknowledgeAllEvents() {
  for (const auto& [key, provider] : providers_)
    provider->AcknowledgeAllEvents();
}

bool MultiNodeEventProvider::IsAcking() const {
  for (const auto& [key, provider] : providers_) {
    if (provider->IsAcking())
      return true;
  }
  return false;
}

bool MultiNodeEventProvider::IsAlerting(const scada::NodeId& item_id) const {
  for (const auto& [key, provider] : providers_) {
    if (provider->IsAlerting(item_id))
      return true;
  }
  return false;
}

void MultiNodeEventProvider::AddObserver(EventObserver& observer) {
  observers_.insert(&observer);
}

void MultiNodeEventProvider::RemoveObserver(EventObserver& observer) {
  observers_.erase(&observer);
}

void MultiNodeEventProvider::AddItemObserver(const scada::NodeId& item_id,
                                             EventObserver& observer) {
  item_observers_.emplace(item_id, &observer);
  for (const auto& [key, provider] : providers_)
    provider->AddItemObserver(item_id, observer);
}

void MultiNodeEventProvider::RemoveItemObserver(const scada::NodeId& item_id,
                                                EventObserver& observer) {
  auto [first, last] = item_observers_.equal_range(item_id);
  for (auto it = first; it != last; ++it) {
    if (it->second == &observer) {
      item_observers_.erase(it);
      break;
    }
  }
  for (const auto& [key, provider] : providers_)
    provider->RemoveItemObserver(item_id, observer);
}

void MultiNodeEventProvider::Sync() {
  // Drop what no child holds any more, then add or update the rest in place,
  // so an entry that stays keeps its address.
  for (auto it = events_.begin(); it != events_.end();) {
    bool held = false;
    for (const auto& [key, provider] : providers_) {
      if (provider->current_events().contains(it->first)) {
        held = true;
        break;
      }
    }
    it = held ? std::next(it) : events_.erase(it);
  }
  for (const auto& [key, provider] : providers_) {
    for (const auto& [event_id, event] : provider->current_events())
      events_.insert_or_assign(event_id, event);
  }
}

void MultiNodeEventProvider::OnEvents(
    std::span<const scada::Event* const> events) {
  Sync();
  // A copy: an observer may remove itself while being told.
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end()))
    observer->OnEvents(events);
}

void MultiNodeEventProvider::OnAllEventsAcknowledged() {
  Sync();
  bool all = true;
  for (const auto& [event_id, event] : events_) {
    if (!event.acked) {
      all = false;
      break;
    }
  }
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end())) {
    if (all)
      observer->OnAllEventsAcknowledged();
    else
      observer->OnEvents({});
  }
}

void MultiNodeEventProvider::OnAckingChanged() {
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end()))
    observer->OnAckingChanged();
}

void MultiNodeEventProvider::OnDeviceFrame(
    const scada::DeviceFrameEvent& event) {
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end()))
    observer->OnDeviceFrame(event);
}

void MultiNodeEventProvider::OnModelChanged(
    const scada::ModelChangeEvent& event) {
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end()))
    observer->OnModelChanged(event);
}

void MultiNodeEventProvider::OnSemanticChanged(
    const scada::SemanticChangeEvent& event) {
  for (EventObserver* observer :
       std::vector(observers_.begin(), observers_.end()))
    observer->OnSemanticChanged(event);
}
