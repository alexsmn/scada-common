#include "timed_data/timed_data_util.h"

#include <gmock/gmock.h>

#include <chrono>
#include <vector>

using namespace testing;

TEST(TimedDataUtil, FindLastGap1) {
  std::vector<Interval<int>> ranges = {
      {20, 50},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 50},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 20);
  EXPECT_EQ(gap->second, 30);
}

TEST(TimedDataUtil, FindLastGap2) {
  std::vector<Interval<int>> ranges = {
      {20, 50},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 40},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 40);
  EXPECT_EQ(gap->second, 50);
}

TEST(TimedDataUtil, FindLastGap3) {
  std::vector<Interval<int>> ranges = {
      {20, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 50},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 20);
  EXPECT_EQ(gap->second, 30);
}

TEST(TimedDataUtil, FindLastGap4) {
  std::vector<Interval<int>> ranges = {
      {20, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 50},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_FALSE(gap);
}

TEST(TimedDataUtil, FindLastGap5) {
  std::vector<Interval<int>> ranges = {
      {10, 20},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 20},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_FALSE(gap);
}

TEST(TimedDataUtil, FindLastGap6) {
  std::vector<Interval<int>> ranges = {
      {10, 20},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 40},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 10);
  EXPECT_EQ(gap->second, 20);
}

TEST(TimedDataUtil, FindLastGap7) {
  std::vector<Interval<int>> ranges = {
      {30, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 20},
  };
  auto gap = FindLastGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 30);
  EXPECT_EQ(gap->second, 40);
}

TEST(TimedDataUtil, FindFirstGap1) {
  std::vector<Interval<int>> ranges = {
      {20, 50},
  };
  std::vector<Interval<int>> ready_ranges = {
      {20, 40},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 40);
  EXPECT_EQ(gap->second, 50);
}

TEST(TimedDataUtil, FindFirstGap2) {
  std::vector<Interval<int>> ranges = {
      {20, 50},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 40},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 20);
  EXPECT_EQ(gap->second, 30);
}

TEST(TimedDataUtil, FindFirstGap3) {
  std::vector<Interval<int>> ranges = {
      {20, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 30},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 30);
  EXPECT_EQ(gap->second, 40);
}

TEST(TimedDataUtil, FindFirstGap4) {
  std::vector<Interval<int>> ranges = {
      {20, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 50},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_FALSE(gap);
}

TEST(TimedDataUtil, FindFirstGap5) {
  std::vector<Interval<int>> ranges = {
      {10, 20},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 20},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_FALSE(gap);
}

TEST(TimedDataUtil, FindFirstGap6) {
  std::vector<Interval<int>> ranges = {
      {10, 20},
  };
  std::vector<Interval<int>> ready_ranges = {
      {30, 40},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 10);
  EXPECT_EQ(gap->second, 20);
}

TEST(TimedDataUtil, FindFirstGap7) {
  std::vector<Interval<int>> ranges = {
      {30, 40},
  };
  std::vector<Interval<int>> ready_ranges = {
      {10, 20},
  };
  auto gap = FindFirstGap(ranges, ready_ranges);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->first, 30);
  EXPECT_EQ(gap->second, 40);
}

// GetReadyFrom answers from when `range` is ready up to its end, so a view
// knows how far back its data is complete. A range observed up to now ends at
// kTimedDataCurrentOnly, as does a ready range whose history was read up to
// now (TimedDataFetcher).
class GetReadyFromTest : public Test {
 protected:
  const scada::Time t0 = scada::Now();
  const scada::Time t1 = t0 + std::chrono::minutes{1};
  const scada::Time t2 = t0 + std::chrono::minutes{2};
};

TEST_F(GetReadyFromTest, ARangeInsideAReadyRangeIsReadyFromItsStart) {
  const std::vector<scada::TimeRange> ready = {{t0, kTimedDataCurrentOnly}};
  EXPECT_EQ(GetReadyFrom(ready, {t1, kTimedDataCurrentOnly}), t1);
}

TEST_F(GetReadyFromTest, ARangeStartingEarlierIsReadyFromTheReadyRange) {
  const std::vector<scada::TimeRange> ready = {{t1, kTimedDataCurrentOnly}};
  EXPECT_EQ(GetReadyFrom(ready, {t0, kTimedDataCurrentOnly}), t1);
}

TEST_F(GetReadyFromTest, OnlyTheReadyRangeReachingTheEndCounts) {
  const std::vector<scada::TimeRange> ready = {{t0, t1},
                                               {t2, kTimedDataCurrentOnly}};
  EXPECT_EQ(GetReadyFrom(ready, {t0, kTimedDataCurrentOnly}), t2);
}

TEST_F(GetReadyFromTest, AReadyRangeEndingBeforeTheEndIsNotReady) {
  const std::vector<scada::TimeRange> ready = {{t0, t1}};
  EXPECT_EQ(GetReadyFrom(ready, {t0, kTimedDataCurrentOnly}),
            kTimedDataCurrentOnly);
  EXPECT_EQ(GetReadyFrom(ready, {t2, kTimedDataCurrentOnly}),
            kTimedDataCurrentOnly);
}

TEST_F(GetReadyFromTest, NothingReadyIsNotReady) {
  EXPECT_EQ(GetReadyFrom({}, {t0, kTimedDataCurrentOnly}),
            kTimedDataCurrentOnly);
}

TEST_F(GetReadyFromTest, AClosedRangeIsReadyWhenItsEndIsCovered) {
  const std::vector<scada::TimeRange> ready = {{t0, t2}};
  EXPECT_EQ(GetReadyFrom(ready, {t1, t2}), t1);
}
