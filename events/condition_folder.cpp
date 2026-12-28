#include "events/condition_folder.h"

scada::Event ConditionFolder::Fold(const scada::Event& notification,
                                   AckScope ack_scope) {
  if (notification.condition_id.is_null())
    return notification;

  auto [i, inserted] = entries_.try_emplace(notification.condition_id);
  Entry& entry = i->second;
  if (inserted) {
    entry.local_id = notification.event_id;
    entry.latest = notification;
    condition_by_local_id_[entry.local_id] = notification.condition_id;
  } else if (IsNewer(notification, entry.latest, ack_scope)) {
    entry.latest = notification;
  }

  if (notification.acked) {
    if (ack_scope == AckScope::kCondition)
      entry.unacked.clear();
    else
      entry.unacked.erase(notification.event_id);
    if (!scada::IsNull(notification.acknowledged_time)) {
      entry.ack_time = notification.acknowledged_time;
      entry.ack_user_id = notification.acknowledged_user_id;
    }
  } else {
    entry.unacked.insert(notification.event_id);
  }

  scada::Event current = CurrentEvent(entry);
  ForgetIfDone(notification.condition_id, current);
  return current;
}

std::vector<scada::EventId> ConditionFolder::UnackedNotifications(
    scada::EventId local_id) const {
  auto c = condition_by_local_id_.find(local_id);
  if (c == condition_by_local_id_.end())
    return {local_id};
  const Entry& entry = entries_.at(c->second);
  return {entry.unacked.begin(), entry.unacked.end()};
}

std::optional<scada::Event> ConditionFolder::AcknowledgeLocally(
    scada::EventId local_id,
    scada::Time ack_time) {
  auto c = condition_by_local_id_.find(local_id);
  if (c == condition_by_local_id_.end())
    return std::nullopt;
  const scada::NodeId condition_id = c->second;
  Entry& entry = entries_.at(condition_id);
  entry.unacked.clear();
  entry.ack_time = ack_time;
  scada::Event current = CurrentEvent(entry);
  ForgetIfDone(condition_id, current);
  return current;
}

void ConditionFolder::Clear() {
  entries_.clear();
  condition_by_local_id_.clear();
}

// static
bool ConditionFolder::IsNewer(const scada::Event& candidate,
                              const scada::Event& latest,
                              AckScope ack_scope) {
  // The same notification again — typically its acknowledged copy — updates
  // in place; an acknowledged copy of an OLDER notification must not wind the
  // row back to a state the Condition has left.
  if (candidate.event_id == latest.event_id)
    return true;
  // Whether `field` orders the two: a null time is unknown, not the oldest.
  const auto orders = [&](scada::Time scada::Event::* field) {
    return !scada::IsNull(candidate.*field) && !scada::IsNull(latest.*field) &&
           candidate.*field != latest.*field;
  };
  // A third-party server's Time may be missing from some of a Condition's
  // notifications, and our proxy then fills it in from its own clock, so two
  // Times may come from two clocks. ReceiveTime comes from one: each Server
  // applies its own (OPC UA Part 5 §6.4.2 BaseEventType,
  // https://reference.opcfoundation.org/Core/Part5/v105/docs/6.4.2).
  const bool third_party = ack_scope == AckScope::kCondition;
  if (third_party && orders(&scada::Event::receive_time))
    return candidate.receive_time > latest.receive_time;
  if (orders(&scada::Event::time))
    return candidate.time > latest.time;
  if (orders(&scada::Event::receive_time))
    return candidate.receive_time > latest.receive_time;
  // open62541 1.5 leaves ReceiveTime null, and Time on some notifications but
  // not on others (measured 2026-12-27 at 1.5.11). Read as the oldest, a null
  // time hid a new alarm behind the notification that had enabled its
  // Condition. A subscription delivers in order, so the one that arrived last
  // is the newer.
  if (scada::IsNull(candidate.time) || scada::IsNull(latest.time) ||
      scada::IsNull(candidate.receive_time) ||
      scada::IsNull(latest.receive_time)) {
    return true;
  }
  // A third-party server's EventIds are hashes of its bytes, which order
  // nothing; ours grow.
  return candidate.event_id > latest.event_id;
}

// static
scada::Event ConditionFolder::CurrentEvent(const Entry& entry) {
  scada::Event current = entry.latest;
  current.event_id = entry.local_id;
  current.acked = entry.unacked.empty();
  if (current.acked) {
    current.acknowledged_time =
        scada::IsNull(entry.ack_time) ? entry.latest.time : entry.ack_time;
    current.acknowledged_user_id = entry.ack_user_id;
  } else {
    current.acknowledged_time = scada::kNullTime;
    current.acknowledged_user_id = {};
  }
  return current;
}

void ConditionFolder::ForgetIfDone(const scada::NodeId& condition_id,
                                   const scada::Event& current) {
  if (scada::IsRetained(current))
    return;
  auto i = entries_.find(condition_id);
  if (i == entries_.end())
    return;
  condition_by_local_id_.erase(i->second.local_id);
  entries_.erase(i);
}
