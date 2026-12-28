#include "events/condition_folder.h"

#include <gtest/gtest.h>

#include <chrono>

namespace {

scada::Event MakeNotification(scada::EventId event_id,
                              const scada::NodeId& condition_id,
                              bool active,
                              scada::Time time) {
  scada::Event event;
  event.event_id = event_id;
  event.time = time;
  event.receive_time = time;
  event.source_node_id = condition_id;
  event.condition_id = condition_id;
  event.active = active;
  return event;
}

scada::Event Acked(scada::Event event) {
  event.acked = true;
  event.acknowledged_time = event.time;
  return event;
}

TEST(ConditionFolderTest, PlainEventPassesThrough) {
  ConditionFolder folder;
  scada::Event plain;
  plain.event_id = 5;
  EXPECT_EQ(folder.Fold(plain), plain);
  EXPECT_EQ(folder.UnackedNotifications(5), std::vector<scada::EventId>{5});
}

// Once a Condition is acknowledged and back to normal its row is gone, so the
// next activation is a new row with a new identity — a fresh alarm to read.
TEST(ConditionFolderTest, ReactivationAfterTheRowLeftStartsANewRow) {
  ConditionFolder folder;
  const scada::NodeId item{7, 1};
  const scada::Time t0 = scada::Now();

  folder.Fold(Acked(MakeNotification(1, item, true, t0)));
  const scada::Event done = folder.Fold(
      Acked(MakeNotification(2, item, false, t0 + std::chrono::minutes(1))));
  EXPECT_FALSE(scada::IsRetained(done));

  const scada::Event again = folder.Fold(
      MakeNotification(3, item, true, t0 + std::chrono::minutes(2)));
  EXPECT_EQ(again.event_id, 3u);
  EXPECT_TRUE(again.active);
  EXPECT_FALSE(again.acked);
}

// A third-party server's AckedState is the Condition's: one acknowledged
// notification settles every state before it.
TEST(ConditionFolderTest, ConditionScopeAcknowledgesEveryEarlierState) {
  ConditionFolder folder{ConditionFolder::AckScope::kCondition};
  const scada::NodeId item{7, 1};
  const scada::Time t0 = scada::Now();

  folder.Fold(MakeNotification(1, item, true, t0));
  const scada::Event current = folder.Fold(
      Acked(MakeNotification(2, item, true, t0 + std::chrono::minutes(1))));
  EXPECT_TRUE(current.acked);
  EXPECT_TRUE(current.is_valid());
}

// open62541 sends its Conditions' notifications with a null Time; the later
// one, by the server's ReceiveTime, is the row's state even when its EventId,
// a hash of a third-party server's bytes, is the smaller (backlog 1055).
TEST(ConditionFolderTest, ANullTimeIsOrderedByReceiveTime) {
  ConditionFolder folder{ConditionFolder::AckScope::kCondition};
  const scada::NodeId condition{scada::String{"HighTemperature"}, 5};
  const scada::Time t0 = scada::Now();

  scada::Event first =
      MakeNotification(900, condition, false, scada::kNullTime);
  first.receive_time = t0;
  first.message = scada::LocalizedText{u"The alarm severity has increased"};
  scada::Event second =
      MakeNotification(100, condition, true, scada::kNullTime);
  second.receive_time = t0 + std::chrono::microseconds(45);
  second.message = scada::LocalizedText{u"Coolant low"};

  folder.Fold(first);
  const scada::Event current = folder.Fold(second);
  EXPECT_TRUE(current.active);
  EXPECT_EQ(current.message.text, u"Coolant low");
}

// open62541 1.5 dates the notification that enables a Condition and neither
// Time nor ReceiveTime of the alarm that follows it. Unknown is not oldest:
// the alarm arrived later, so it is the row's state, whichever EventId hash
// is the greater.
TEST(ConditionFolderTest, AnUndatedNotificationIsNewerThanWhatArrivedBefore) {
  ConditionFolder folder{ConditionFolder::AckScope::kCondition};
  const scada::NodeId condition{scada::String{"HighTemperature"}, 5};

  scada::Event enabled = MakeNotification(900, condition, false, scada::Now());
  enabled.receive_time = scada::kNullTime;
  folder.Fold(enabled);

  const scada::Event raised =
      folder.Fold(MakeNotification(800, condition, true, scada::kNullTime));
  EXPECT_TRUE(raised.active);

  const scada::Event cleared =
      folder.Fold(MakeNotification(700, condition, false, scada::kNullTime));
  EXPECT_FALSE(cleared.active);
}

// Two notifications may carry one Time, as an acknowledgement after a comment
// does; without a ReceiveTime the later arrival is the newer, whichever
// EventId hash is the greater.
TEST(ConditionFolderTest, EqualTimesWithoutReceiveTimeKeepArrivalOrder) {
  ConditionFolder folder{ConditionFolder::AckScope::kCondition};
  const scada::NodeId condition{scada::String{"HighTemperature"}, 5};
  const scada::Time time = scada::Now();

  scada::Event first = MakeNotification(900, condition, false, time);
  first.receive_time = scada::kNullTime;
  scada::Event second = MakeNotification(100, condition, true, time);
  second.receive_time = scada::kNullTime;

  folder.Fold(first);
  EXPECT_TRUE(folder.Fold(second).active);
}

// Behind the proxy, a third-party server's dated notification carries that
// server's Time and an undated one the proxy's. The two clocks differ, so the
// proxy's ReceiveTime orders them.
TEST(ConditionFolderTest, ReceiveTimeOrdersAThirdPartyConditionAcrossClocks) {
  ConditionFolder folder{ConditionFolder::AckScope::kCondition};
  const scada::NodeId condition{scada::String{"HighTemperature"}, 5};
  const scada::Time now = scada::Now();

  scada::Event enabled =
      MakeNotification(900, condition, false, now + std::chrono::seconds(60));
  enabled.receive_time = now;
  scada::Event raised =
      MakeNotification(100, condition, true, now + std::chrono::seconds(5));
  raised.receive_time = raised.time;

  folder.Fold(enabled);
  EXPECT_TRUE(folder.Fold(raised).active);
}

}  // namespace
