#include "events/multi_node_event_provider.h"

#include "events/event_set.h"

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <vector>

namespace {

// One server's alarm list: events by id, and a record of what was
// acknowledged through it.
class FakeProvider final : public NodeEventProvider {
 public:
  void Put(scada::EventId id, scada::NodeId node, bool acked = false) {
    scada::Event& stored = events_[id];
    stored.event_id = id;
    stored.source_node_id = node;
    stored.acked = acked;
    const scada::Event* event = &events_[id];
    for (EventObserver* observer : observers_)
      observer->OnEvents({&event, 1});
  }

  void Erase(scada::EventId id) {
    events_.erase(id);
    for (EventObserver* observer : observers_)
      observer->OnEvents({});
  }

  void AcknowledgeEverything() {
    for (auto& [id, event] : events_)
      event.acked = true;
    for (EventObserver* observer : observers_)
      observer->OnAllEventsAcknowledged();
  }

  std::vector<scada::EventId> acked;
  int ack_all_calls = 0;
  scada::EventSeverity severity = scada::kSeverityMin;

  scada::EventSeverity severity_min() const override { return severity; }
  void SetSeverityMin(scada::EventSeverity value) override { severity = value; }
  const EventContainer& current_events() const override { return events_; }
  const EventSet* GetItemUnackedEvents(const scada::NodeId&) const override {
    return nullptr;
  }
  void AcknowledgeEvent(scada::EventId id) override { acked.push_back(id); }
  void AcknowledgeItemEvents(const scada::NodeId&) override {}
  void AcknowledgeAllEvents() override { ++ack_all_calls; }
  bool IsAcking() const override { return false; }
  bool IsAlerting(const scada::NodeId&) const override { return false; }
  void AddObserver(EventObserver& observer) override {
    observers_.insert(&observer);
  }
  void RemoveObserver(EventObserver& observer) override {
    observers_.erase(&observer);
  }
  void AddItemObserver(const scada::NodeId&, EventObserver&) override {}
  void RemoveItemObserver(const scada::NodeId&, EventObserver&) override {}

 private:
  EventContainer events_;
  std::set<EventObserver*> observers_;
};

// Counts what an observer of the merged list hears.
struct CountingObserver final : EventObserver {
  void OnEvents(std::span<const scada::Event* const>) override { ++events; }
  void OnAllEventsAcknowledged() override { ++all_acknowledged; }
  int events = 0;
  int all_acknowledged = 0;
};

class MultiNodeEventProviderTest : public testing::Test {
 protected:
  MultiNodeEventProviderTest() {
    provider_.AddProvider(0, a_);
    provider_.AddProvider(1, b_);
    provider_.AddObserver(observer_);
  }
  ~MultiNodeEventProviderTest() override {
    provider_.RemoveObserver(observer_);
  }

  std::shared_ptr<FakeProvider> a_ = std::make_shared<FakeProvider>();
  std::shared_ptr<FakeProvider> b_ = std::make_shared<FakeProvider>();
  MultiNodeEventProvider provider_;
  CountingObserver observer_;
};

TEST_F(MultiNodeEventProviderTest, TheListHoldsEveryServersEvents) {
  a_->Put(1, scada::NodeId{10u, 1});
  b_->Put(2, scada::NodeId{10u, 40});
  EXPECT_EQ(provider_.current_events().size(), 2u);
  EXPECT_EQ(CountUnackedEvents(provider_), 2u);
  EXPECT_GE(observer_.events, 2);
}

TEST_F(MultiNodeEventProviderTest, AnEventKeepsItsAddressWhileItStays) {
  a_->Put(1, scada::NodeId{10u, 1});
  const scada::Event* first = &provider_.current_events().at(1);
  b_->Put(2, scada::NodeId{10u, 40});
  a_->Put(1, scada::NodeId{10u, 1}, /*acked=*/true);
  EXPECT_EQ(&provider_.current_events().at(1), first);
  EXPECT_TRUE(first->acked);
}

TEST_F(MultiNodeEventProviderTest, AnAcknowledgementGoesToItsServer) {
  a_->Put(1, scada::NodeId{10u, 1});
  b_->Put(2, scada::NodeId{10u, 40});
  provider_.AcknowledgeEvent(2);
  EXPECT_TRUE(a_->acked.empty());
  EXPECT_EQ(b_->acked, std::vector<scada::EventId>{2});
  provider_.AcknowledgeAllEvents();
  EXPECT_EQ(a_->ack_all_calls, 1);
  EXPECT_EQ(b_->ack_all_calls, 1);
}

TEST_F(MultiNodeEventProviderTest, AnIdNoServerHoldsGoesToThePrimary) {
  provider_.AcknowledgeEvent(17);
  EXPECT_EQ(a_->acked, std::vector<scada::EventId>{17});
  EXPECT_TRUE(b_->acked.empty());
}

TEST_F(MultiNodeEventProviderTest, OneServerClearedIsNotAllAcknowledged) {
  a_->Put(1, scada::NodeId{10u, 1});
  b_->Put(2, scada::NodeId{10u, 40});
  a_->AcknowledgeEverything();
  EXPECT_EQ(observer_.all_acknowledged, 0);
  b_->AcknowledgeEverything();
  EXPECT_EQ(observer_.all_acknowledged, 1);
}

TEST_F(MultiNodeEventProviderTest, AGoneEventOrServerLeavesTheList) {
  a_->Put(1, scada::NodeId{10u, 1});
  b_->Put(2, scada::NodeId{10u, 40});
  a_->Erase(1);
  EXPECT_FALSE(provider_.current_events().contains(1));
  provider_.RemoveProvider(1);
  EXPECT_TRUE(provider_.current_events().empty());
}

TEST_F(MultiNodeEventProviderTest, TheThresholdReachesEveryServer) {
  provider_.SetSeverityMin(static_cast<scada::EventSeverity>(500));
  EXPECT_EQ(a_->severity, 500u);
  EXPECT_EQ(b_->severity, 500u);
  auto c = std::make_shared<FakeProvider>();
  provider_.AddProvider(2, c);
  EXPECT_EQ(c->severity, 500u);
}

}  // namespace
