#pragma once

#include "events/event_observer.h"
#include "events/node_event_provider.h"

#include <cstdint>
#include <map>
#include <memory>
#include <set>

// One alarm list over several servers: each server's own NodeEventProvider
// (an EventFetcher) behind one NodeEventProvider the views read. The children
// must hand out distinct event ids, which EventFetcherContext::event_id_tag_
// arranges.
//
// - `current_events()` is every child's current events, kept in one container
//   that is updated in place, so an entry keeps its address while its event
//   stays current, as a single fetcher's would.
// - An acknowledgement goes to the child that holds the event, or to the
//   first child (the primary) when none does, as a single list would send
//   it; acknowledging an item or everything goes to every child, each acting
//   on its own.
// - Observers hear every child. "All acknowledged" is passed on only when
//   every child has nothing left to acknowledge; otherwise it is passed on as
//   a change to the events.
//
// With one child it behaves as that child.
class MultiNodeEventProvider final : public NodeEventProvider,
                                     private EventObserver {
 public:
  using Key = std::uint32_t;

  MultiNodeEventProvider();
  ~MultiNodeEventProvider() override;

  MultiNodeEventProvider(const MultiNodeEventProvider&) = delete;
  MultiNodeEventProvider& operator=(const MultiNodeEventProvider&) = delete;

  // Adds `provider` under `key`, replacing any provider the key had. The
  // first one added sets the severity threshold reported before any is set.
  void AddProvider(Key key, std::shared_ptr<NodeEventProvider> provider);

  // Removes the provider under `key`; its events leave the list.
  void RemoveProvider(Key key);

  // NodeEventProvider
  scada::EventSeverity severity_min() const override;
  void SetSeverityMin(scada::EventSeverity severity) override;
  const EventContainer& current_events() const override;
  const EventSet* GetItemUnackedEvents(
      const scada::NodeId& item_id) const override;
  void AcknowledgeEvent(scada::EventId event_id) override;
  void AcknowledgeItemEvents(const scada::NodeId& item_id) override;
  void AcknowledgeAllEvents() override;
  bool IsAcking() const override;
  bool IsAlerting(const scada::NodeId& item_id) const override;
  void AddObserver(EventObserver& observer) override;
  void RemoveObserver(EventObserver& observer) override;
  void AddItemObserver(const scada::NodeId& item_id,
                       EventObserver& observer) override;
  void RemoveItemObserver(const scada::NodeId& item_id,
                          EventObserver& observer) override;

 private:
  // EventObserver, hearing every child.
  void OnEvents(std::span<const scada::Event* const> events) override;
  void OnAllEventsAcknowledged() override;
  void OnAckingChanged() override;
  void OnDeviceFrame(const scada::DeviceFrameEvent& event) override;
  void OnModelChanged(const scada::ModelChangeEvent& event) override;
  void OnSemanticChanged(const scada::SemanticChangeEvent& event) override;

  // Brings `events_` in line with the children's current events, in place.
  void Sync();

  std::map<Key, std::shared_ptr<NodeEventProvider>> providers_;
  EventContainer events_;
  std::set<EventObserver*> observers_;
  // Item observers, so a provider added later gets them too.
  std::multimap<scada::NodeId, EventObserver*> item_observers_;
  scada::EventSeverity severity_min_ = scada::kSeverityMin;
};
