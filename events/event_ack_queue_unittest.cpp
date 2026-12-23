#include "events/event_ack_queue.h"

#include "base/async_completion.h"
#include "base/boost_log.h"
#include "base/test/awaitable_test.h"
#include "scada/co_result.h"
#include "scada/method_service_mock.h"
#include "scada/standard_node_ids.h"

#include <boost/asio/redirect_error.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>

#include <chrono>
#include <memory>
#include <optional>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>

using namespace testing;

namespace {

class EventAckQueueTest : public Test {
 protected:
  EventAckQueue MakeQueue(EventAckFailedHandler ack_failed_handler = {}) {
    return EventAckQueue{EventAckQueueContext{
        .logger_ = std::make_shared<BoostLogger>(LOG_NAME("Test")),
        .executor_ = executor_,
        .method_service_ = method_service_,
        .ack_failed_handler_ = std::move(ack_failed_handler)}};
  }

  void DrainExecutor() { Drain(executor_); }

  TestExecutor executor_;
  StrictMock<scada::MockMethodService> method_service_;
};

// The parameter: whether the event is a third-party server's.
class EventAckQueueGoneTest : public EventAckQueueTest,
                              public WithParamInterface<bool> {};

scada::CoStatus MakeStatusAwaitable(
    scada::Status status = scada::StatusCode::Good) {
  co_return std::move(status);
}

scada::CoStatusOr<scada::CallResult> RefuseWhenComplete(
    scada::base::AsyncCompletion answer) {
  co_await answer.Wait();
  co_return scada::StatusCode::Bad;
}

// Refuses once `gate` is cancelled, counting the answer in `answered`.
scada::CoStatusOr<scada::CallResult> RefuseAfter(
    boost::asio::steady_timer* gate,
    int* answered) {
  boost::system::error_code ec;
  co_await gate->async_wait(
      boost::asio::redirect_error(boost::asio::use_awaitable, ec));
  ++*answered;
  co_return scada::Status{scada::StatusCode::Bad_Disconnected};
}

MATCHER_P(ArgumentsContainEventIds, event_ids, "") {
  std::vector<scada::EventId> actual;
  if (arg.empty() || !arg[0].get(actual))
    return false;
  return actual == event_ids;
}

MATCHER_P(ContextHasUserId, user_id, "") {
  return arg.user_id() == user_id;
}

}  // namespace

TEST_F(EventAckQueueTest, AckDispatchesMethodCallFromCoroutineTask) {
  auto queue = MakeQueue();
  const scada::NodeId user_id{scada::id::Server};
  queue.OnChannelOpened(scada::ServiceContext{}.with_user_id(user_id));

  EXPECT_CALL(
      method_service_,
      Call(scada::NodeId{scada::id::Server},
           scada::NodeId{scada::id::AcknowledgeableConditionType_Acknowledge},
           ArgumentsContainEventIds(std::vector<scada::EventId>{11}),
           ContextHasUserId(user_id)))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(11);
  DrainExecutor();
}

TEST_F(EventAckQueueTest, AckKeepsAtMostFiveRunningAndSchedulesRemainder) {
  auto queue = MakeQueue();
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  EXPECT_CALL(
      method_service_,
      Call(_, _,
           ArgumentsContainEventIds(std::vector<scada::EventId>{1, 2, 3, 4, 5}),
           _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  for (scada::EventId event_id = 1; event_id <= 6; ++event_id)
    queue.Ack(event_id);
  DrainExecutor();

  EXPECT_TRUE(queue.IsAcking());

  EXPECT_CALL(
      method_service_,
      Call(_, _, ArgumentsContainEventIds(std::vector<scada::EventId>{6}), _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.OnAcked(1);
  DrainExecutor();
}

TEST_F(EventAckQueueTest, DuplicateAckIsIgnoredWhilePending) {
  auto queue = MakeQueue();
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  EXPECT_CALL(
      method_service_,
      Call(_, _, ArgumentsContainEventIds(std::vector<scada::EventId>{42}), _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(42);
  queue.Ack(42);
  DrainExecutor();
}

TEST_F(EventAckQueueTest, DestroyedQueueSuppressesPendingAckDispatch) {
  {
    auto queue = MakeQueue();
    queue.OnChannelOpened(
        scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));
    queue.Ack(11);
  }

  DrainExecutor();
}

// Backlog 848: a refused acknowledgement used to be discarded, so the operator
// saw nothing and the event just stayed unacknowledged. The refusal is now
// reported, and the event is released so a retry is actually sent.
TEST_F(EventAckQueueTest, RefusedAckIsReportedAndCanBeRetried) {
  std::vector<scada::EventId> refused_ids;
  scada::Status refused_status{scada::StatusCode::Good};
  auto queue = MakeQueue([&](std::span<const scada::EventId> event_ids,
                             const scada::Status& status) {
    refused_ids.assign(event_ids.begin(), event_ids.end());
    refused_status = status;
  });
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  EXPECT_CALL(
      method_service_,
      Call(_, _, ArgumentsContainEventIds(std::vector<scada::EventId>{7}), _))
      .WillOnce([](auto, auto, auto, auto) {
        return scada::MakeMethodCallResult(
            scada::StatusCode::Bad_UserAccessDenied);
      })
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(7);
  DrainExecutor();

  EXPECT_THAT(refused_ids, ElementsAre(7));
  EXPECT_EQ(refused_status.code(), scada::StatusCode::Bad_UserAccessDenied);
  EXPECT_FALSE(queue.IsAcking());

  queue.Ack(7);
  DrainExecutor();
}

// Acknowledge all on a third-party server that refuses each event, as an
// S7-1500 may: one Call per Condition, but one report to the operator, with
// every event in it.
TEST_F(EventAckQueueTest, RefusalsOfOneStatusAreReportedOnce) {
  std::vector<std::pair<std::vector<scada::EventId>, scada::StatusCode>>
      reports;
  auto queue = MakeQueue([&](std::span<const scada::EventId> event_ids,
                             const scada::Status& status) {
    reports.push_back({{event_ids.begin(), event_ids.end()}, status.code()});
  });
  queue.SetForeignAcknowledge(
      [](scada::EventId event_id) {
        return ForeignAckTarget{
            .condition_id =
                scada::NodeId{static_cast<scada::NumericId>(event_id), 5}};
      },
      [](scada::EventId) {});

  const scada::NodeId other{12, 5};
  EXPECT_CALL(method_service_, Call(Ne(other), _, _, _))
      .Times(11)
      .WillRepeatedly([](auto, auto, auto, auto) {
        return scada::MakeMethodCallResult(scada::StatusCode::Bad_NotSupported);
      });
  EXPECT_CALL(method_service_, Call(other, _, _, _))
      .WillOnce([](auto, auto, auto, auto) {
        return scada::MakeMethodCallResult(
            scada::StatusCode::Bad_UserAccessDenied);
      });

  for (scada::EventId event_id = 1; event_id <= 12; ++event_id)
    queue.Ack(event_id);
  DrainExecutor();

  EXPECT_FALSE(queue.IsAcking());
  EXPECT_THAT(
      reports,
      UnorderedElementsAre(
          Pair(UnorderedElementsAre(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11),
               scada::StatusCode::Bad_NotSupported),
          Pair(ElementsAre(12), scada::StatusCode::Bad_UserAccessDenied)));
}

// Behind a proxy an event of our own server and a third-party server's are
// acknowledged together. Ours is accepted but its acknowledged notification is
// still to come; the other's refusal does not wait for it.
TEST_F(EventAckQueueTest, ARefusalDoesNotWaitForAnotherEventsNotification) {
  std::vector<std::vector<scada::EventId>> reports;
  auto queue = MakeQueue(
      [&](std::span<const scada::EventId> event_ids, const scada::Status&) {
        reports.push_back({event_ids.begin(), event_ids.end()});
      });
  const scada::NodeId condition{7, 5};
  queue.SetForeignAcknowledge(
      [&](scada::EventId event_id) {
        return event_id == 7
                   ? std::optional{ForeignAckTarget{.condition_id = condition}}
                   : std::nullopt;
      },
      [](scada::EventId) {});

  EXPECT_CALL(method_service_,
              Call(scada::NodeId{scada::id::Server}, _,
                   ArgumentsContainEventIds(std::vector<scada::EventId>{6}), _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });
  EXPECT_CALL(method_service_, Call(condition, _, _, _))
      .WillOnce([](auto, auto, auto, auto) {
        return scada::MakeMethodCallResult(scada::StatusCode::Bad_NotSupported);
      });

  queue.Ack(6);
  queue.Ack(7);
  DrainExecutor();

  EXPECT_TRUE(queue.IsAcking());
  EXPECT_THAT(reports, ElementsAre(ElementsAre(7)));
}

// The Qt client's journal shows "[Loading]" while it acknowledges, and since
// task 155 nothing polls IsAcking() for it: a transition the queue does not
// report stays on screen until the next one.
TEST_F(EventAckQueueTest, ReportsAckingWhenItStartsAndWhenItFinishes) {
  auto queue = MakeQueue();
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  std::vector<bool> reported;
  queue.SetAckingChangedHandler([&] { reported.push_back(queue.IsAcking()); });

  EXPECT_CALL(method_service_, Call(_, _, _, _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(7);
  // A second Ack while already acking is not a change.
  queue.Ack(8);
  DrainExecutor();
  EXPECT_THAT(reported, ElementsAre(true));

  queue.OnAcked(7);
  EXPECT_THAT(reported, ElementsAre(true));

  queue.OnAcked(8);
  EXPECT_THAT(reported, ElementsAre(true, false));
}

TEST_F(EventAckQueueTest, ReportsAckingFinishedWhenTheServerRefuses) {
  auto queue = MakeQueue();
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  std::vector<bool> reported;
  queue.SetAckingChangedHandler([&] { reported.push_back(queue.IsAcking()); });

  EXPECT_CALL(method_service_, Call(_, _, _, _))
      .WillOnce([](auto, auto, auto, auto) {
        return scada::MakeMethodCallResult(
            scada::StatusCode::Bad_UserAccessDenied);
      });

  queue.Ack(7);
  DrainExecutor();

  EXPECT_THAT(reported, ElementsAre(true, false));
}

TEST_F(EventAckQueueTest, ResetReportsAckingFinished) {
  auto queue = MakeQueue();
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  std::vector<bool> reported;
  queue.SetAckingChangedHandler([&] { reported.push_back(queue.IsAcking()); });

  EXPECT_CALL(method_service_, Call(_, _, _, _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(7);
  DrainExecutor();
  queue.Reset();

  EXPECT_THAT(reported, ElementsAre(true, false));
}

// Signing out destroys the queue while the server may still be answering
// (backlog 727). A third-party server's event takes a call of its own.
TEST_P(EventAckQueueGoneTest, AnAnswerAfterwardsReportsNothing) {
  int failures = 0;
  auto queue = std::unique_ptr<EventAckQueue>{new EventAckQueue(
      MakeQueue([&failures](const auto&...) { ++failures; }))};
  queue->OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  if (GetParam()) {
    queue->SetForeignAcknowledge(
        [](scada::EventId) {
          return ForeignAckTarget{.condition_id = scada::NodeId{1, 2}};
        },
        [&failures](scada::EventId) { ++failures; });
  }

  scada::base::AsyncCompletion answer{executor_};
  EXPECT_CALL(method_service_, Call(_, _, _, _))
      .WillOnce([answer](auto, auto, auto, auto) {
        return RefuseWhenComplete(answer);
      });
  queue->Ack(7);
  DrainExecutor();

  queue.reset();
  answer.Complete();
  DrainExecutor();
  EXPECT_EQ(failures, 0);
}

INSTANTIATE_TEST_SUITE_P(OwnAndThirdPartyServer, EventAckQueueGoneTest, Bool());

// A tagged queue (one server among several in one alarm list) holds the
// tagged id but sends its server the server's own id.
TEST_F(EventAckQueueTest, ATaggedIdIsSentAsTheServersOwn) {
  constexpr scada::EventId kTag = scada::EventId{2} << 56;
  EventAckQueue queue{EventAckQueueContext{
      .logger_ = std::make_shared<BoostLogger>(LOG_NAME("Test")),
      .executor_ = executor_,
      .method_service_ = method_service_,
      .event_id_tag_ = kTag}};
  queue.OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));

  EXPECT_CALL(
      method_service_,
      Call(_, _, ArgumentsContainEventIds(std::vector<scada::EventId>{42}), _))
      .WillOnce(
          [](auto, auto, auto, auto) { return scada::MakeMethodCallResult(); });

  queue.Ack(42 ^ kTag);
  DrainExecutor();
  EXPECT_TRUE(queue.IsAcking());
  queue.OnAcked(42 ^ kTag);
  EXPECT_FALSE(queue.IsAcking());
}

// A connection removed while its acknowledgements are unanswered takes the
// queue with it; the late answers must not touch it.
TEST_F(EventAckQueueTest, AnswersAfterTheQueueIsGoneAreIgnored) {
  boost::asio::steady_timer gate{executor_, std::chrono::hours{1}};
  int answered = 0;
  EXPECT_CALL(method_service_, Call(_, _, _, _))
      .Times(2)
      .WillRepeatedly([&](auto, auto, auto, auto) {
        return RefuseAfter(&gate, &answered);
      });

  int reported = 0;
  auto queue = std::make_unique<EventAckQueue>(EventAckQueueContext{
      .logger_ = std::make_shared<BoostLogger>(LOG_NAME("Test")),
      .executor_ = executor_,
      .method_service_ = method_service_,
      .ack_failed_handler_ = [&](auto, const auto&) { ++reported; }});
  queue->SetForeignAcknowledge(
      [](scada::EventId id) -> std::optional<ForeignAckTarget> {
        if (id == 7)
          return std::nullopt;
        return ForeignAckTarget{.condition_id = scada::NodeId{1, 40},
                                .event_id = scada::ByteString{1}};
      },
      nullptr);
  queue->OnChannelOpened(
      scada::ServiceContext{}.with_user_id(scada::NodeId{scada::id::Server}));
  queue->Ack(7);
  queue->Ack(8);
  DrainExecutor();

  queue.reset();
  gate.cancel();
  DrainExecutor();
  EXPECT_EQ(answered, 2);
  EXPECT_EQ(reported, 0);
}
