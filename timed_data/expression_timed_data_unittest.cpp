#include "timed_data/expression_timed_data.h"

#include "common/scada_expression.h"
#include "timed_data/timed_data_property.h"
#include "timed_data/timed_data_view_observer.h"

#include <chrono>

#include <gmock/gmock.h>

using namespace testing;

namespace {

class TestTimedData : public BaseTimedData {
 public:
  using BaseTimedData::UpdateCurrent;

  // A new current value, told to the observers as the service's timed data
  // tells them.
  void Change(const scada::DataValue& value) {
    if (UpdateCurrent(value))
      NotifyPropertyChanged(PropertySet(PROPERTY_CURRENT));
  }

  // A history read of `ready` that returned `values`, stored as
  // TimedDataFetcher stores one.
  void ReadHistory(std::vector<scada::DataValue> values,
                   const scada::TimeRange& ready) {
    buffer_.ReplaceRange(values);
    buffer_.AddReadyRange(ready);
  }

  // BaseTimedData
  virtual std::string GetFormula(bool aliases) const { return "x"; }
  virtual scada::LocalizedText GetTitle() const override { return u"x"; }
};

// A view that asks for an hour of history and ignores what it is given, as a
// table row's trend does.
class HistoryView : public TimedDataViewObserver {
 public:
  HistoryView(TimedData& timed_data, scada::Time now)
      : timed_data_{timed_data} {
    timed_data_.AddViewObserver(
        *this, {now - std::chrono::hours{1}, kTimedDataCurrentOnly});
  }
  ~HistoryView() { timed_data_.RemoveViewObserver(*this); }

 private:
  TimedData& timed_data_;
};

// A view over a time range that counts the times it is told the range has
// become ready, as a graph or a table row's trend is.
class ReadyCountingView : public TimedDataViewObserver {
 public:
  ReadyCountingView(TimedData& timed_data, const scada::TimeRange& range)
      : timed_data_{timed_data} {
    timed_data_.AddViewObserver(*this, range);
  }
  ~ReadyCountingView() { timed_data_.RemoveViewObserver(*this); }

  int ready_count() const { return ready_count_; }

  // TimedDataViewObserver
  void OnTimedDataReady() override { ++ready_count_; }

 private:
  TimedData& timed_data_;
  int ready_count_ = 0;
};

scada::DataValue Sample(double value, scada::Time time) {
  return scada::DataValue{value, {}, time, time};
}

// The samples a timed data holds, as (time, value) pairs.
std::vector<std::pair<scada::Time, double>> Samples(
    const TimedData& timed_data) {
  std::vector<std::pair<scada::Time, double>> samples;
  for (const scada::DataValue& value : timed_data.GetValues()) {
    double number = 0;
    if (value.value.get(number))
      samples.emplace_back(value.source_timestamp, number);
  }
  return samples;
}

std::unique_ptr<ScadaExpression> ParseExpression(const char* formula) {
  auto expression = std::make_unique<ScadaExpression>();
  EXPECT_TRUE(expression->ParseStatus(formula));
  return expression;
}

}  // namespace

TEST(ExpressionTimedData, Test) {
  auto time = scada::Now();

  auto expression = std::make_unique<ScadaExpression>();
  ASSERT_TRUE(expression->ParseStatus("x + 5"));

  auto operand = std::make_shared<TestTimedData>();
  ASSERT_TRUE(operand->UpdateCurrent(scada::DataValue{10, {}, time, time}));

  auto timed_data = std::make_shared<ExpressionTimedData>(
      std::move(expression), std::vector<std::shared_ptr<TimedData>>{operand});

  EXPECT_THAT(
      timed_data->GetDataValue(),
      FieldsAre(15, scada::Qualifier{}, time, _, scada::StatusCode::Good));
}

// A table holding a node and a formula over it: both rows watch history, so
// the node's timed data keeps samples and tells every observer of each new
// one, the formula included, whatever range the formula asked for. A sample
// the formula holds no history for must not fail a check: the timestamp is the
// server's.
TEST(ExpressionTimedData, AHistoricalFormulaOverAHistoricalOperandUpdates) {
  const scada::Time time = scada::Now();
  auto operand = std::make_shared<TestTimedData>();
  ASSERT_TRUE(operand->UpdateCurrent(scada::DataValue{10, {}, time, time}));
  HistoryView operand_view{*operand, time};
  auto formula = std::make_shared<ExpressionTimedData>(
      ParseExpression("x + 5"),
      std::vector<std::shared_ptr<TimedData>>{operand});
  HistoryView formula_view{*formula, time};

  const scada::Time later = time + std::chrono::seconds{1};
  operand->Change(scada::DataValue{20, {}, later, later});

  EXPECT_THAT(formula->GetDataValue(), FieldsAre(25, scada::Qualifier{}, later,
                                                 _, scada::StatusCode::Good));
}

// A formula watched only for its current value (a schematic's shape) over a
// node another view watches history of.
TEST(ExpressionTimedData, ACurrentFormulaOverAHistoricalOperandUpdates) {
  const scada::Time time = scada::Now();
  auto operand = std::make_shared<TestTimedData>();
  ASSERT_TRUE(operand->UpdateCurrent(scada::DataValue{10, {}, time, time}));
  HistoryView operand_view{*operand, time};
  auto formula = std::make_shared<ExpressionTimedData>(
      ParseExpression("x + 5"),
      std::vector<std::shared_ptr<TimedData>>{operand});

  const scada::Time later = time + std::chrono::seconds{1};
  operand->Change(scada::DataValue{20, {}, later, later});

  EXPECT_THAT(formula->GetDataValue(), FieldsAre(25, scada::Qualifier{}, later,
                                                 _, scada::StatusCode::Good));
}

// A formula in a graph or a table row's trend shows its past, computed from
// its operands' history: at each time one of them changes, from the values
// each held then.
class ExpressionTimedDataHistoryTest : public Test {
 protected:
  ExpressionTimedDataHistoryTest() {
    // Both nodes read their history only once the formula's view asks.
    a_->ReadHistory({Sample(1, at(1)), Sample(3, at(3))},
                    {from_, kTimedDataCurrentOnly});
    b_->ReadHistory({Sample(10, at(2))}, {from_, kTimedDataCurrentOnly});
  }

  scada::Time at(int minutes) const {
    return from_ + std::chrono::minutes{minutes};
  }

  const scada::Time from_ = scada::Now() - std::chrono::hours{1};
  std::shared_ptr<TestTimedData> a_ = std::make_shared<TestTimedData>();
  std::shared_ptr<TestTimedData> b_ = std::make_shared<TestTimedData>();
  std::shared_ptr<ExpressionTimedData> formula_ =
      std::make_shared<ExpressionTimedData>(
          ParseExpression("a + b"),
          std::vector<std::shared_ptr<TimedData>>{a_, b_});
  ReadyCountingView view_{*formula_, {from_, kTimedDataCurrentOnly}};
};

TEST_F(ExpressionTimedDataHistoryTest, ItsPastIsComputedFromItsOperands) {
  // At 1 minute b has no value yet, so the formula has none either.
  EXPECT_THAT(Samples(*formula_),
              ElementsAre(Pair(at(2), 11.0), Pair(at(3), 13.0)));
  EXPECT_THAT(formula_->GetReadyRanges(),
              Contains(scada::TimeRange{from_, kTimedDataCurrentOnly}));
  EXPECT_GE(view_.ready_count(), 1);
}

TEST_F(ExpressionTimedDataHistoryTest, ALiveValueExtendsIt) {
  const scada::Time now = scada::Now();
  a_->Change(Sample(5, now));

  EXPECT_THAT(
      Samples(*formula_),
      ElementsAre(Pair(at(2), 11.0), Pair(at(3), 13.0), Pair(now, 15.0)));
}

TEST_F(ExpressionTimedDataHistoryTest, AnOperandsLateSampleIsRecomputed) {
  // History arriving for a time already computed, as a fetch filling a gap.
  b_->ReadHistory({Sample(20, at(1))}, {from_, kTimedDataCurrentOnly});

  EXPECT_THAT(
      Samples(*formula_),
      ElementsAre(Pair(at(1), 21.0), Pair(at(2), 11.0), Pair(at(3), 13.0)));
}

// A graph shows the outage of an operand on the formula's line too.
TEST_F(ExpressionTimedDataHistoryTest, AnOperandsOutageIsTheFormulasOutage) {
  scada::DataValue offline = Sample(3, at(4));
  offline.qualifier = scada::Qualifier::OFFLINE;
  offline.server_timestamp = at(5);
  a_->ReadHistory({Sample(1, at(1)), offline, Sample(6, at(7))},
                  {from_, kTimedDataCurrentOnly});

  std::vector<scada::DataValue> values{formula_->GetValues().begin(),
                                       formula_->GetValues().end()};
  const auto outage =
      std::ranges::find(values, at(4), &scada::DataValue::source_timestamp);
  ASSERT_NE(outage, values.end());
  EXPECT_EQ(outage->qualifier, scada::Qualifier{scada::Qualifier::OFFLINE});
  // When it was noticed: the formula held until then.
  EXPECT_EQ(outage->server_timestamp, at(5));
  EXPECT_EQ(values.back().qualifier, scada::Qualifier{});
}

// The current value comes first when a graph opens during an outage. It must
// not move the beginning of the outage to the moment the graph was opened.
TEST(ExpressionTimedData, ACurrentOutageKeepsTheTimeItWasNoticed) {
  const scada::Time from = scada::Now() - std::chrono::hours{1};
  const auto at = [&](int minutes) {
    return from + std::chrono::minutes{minutes};
  };
  auto a = std::make_shared<TestTimedData>();
  auto b = std::make_shared<TestTimedData>();
  auto formula = std::make_shared<ExpressionTimedData>(
      ParseExpression("a + b"), std::vector<std::shared_ptr<TimedData>>{a, b});
  scada::DataValue offline_a = Sample(1, at(10));
  offline_a.qualifier = scada::Qualifier::OFFLINE;
  offline_a.server_timestamp = at(15);
  scada::DataValue offline_b = Sample(2, at(20));
  offline_b.qualifier = scada::Qualifier::OFFLINE;
  offline_b.server_timestamp = at(25);
  a->Change(offline_a);
  b->Change(offline_b);
  // Unknown since the first of the two outages.
  EXPECT_EQ(formula->GetDataValue().server_timestamp, at(15));

  ReadyCountingView view{*formula, {from, kTimedDataCurrentOnly}};
  a->ReadHistory({Sample(1, at(1)), offline_a}, {from, kTimedDataCurrentOnly});
  b->ReadHistory({Sample(2, at(2)), offline_b}, {from, kTimedDataCurrentOnly});

  for (const scada::DataValue& value : formula->GetValues()) {
    if (value.qualifier.offline()) {
      EXPECT_EQ(value.server_timestamp, at(15));
    }
  }
  EXPECT_TRUE(formula->GetValues().back().qualifier.offline());
}

TEST_F(ExpressionTimedDataHistoryTest, AStaleOperandMakesTheFormulaStale) {
  const scada::Time now = scada::Now();
  scada::DataValue stale = Sample(5, now);
  stale.qualifier = scada::Qualifier::STALE;
  a_->Change(stale);

  EXPECT_EQ(formula_->GetDataValue().qualifier,
            scada::Qualifier{scada::Qualifier::STALE});
}

// Closing every view drops the formula's history with it; a view opened again
// gets it back, computed afresh, as a graph reopened on the same formula does.
TEST(ExpressionTimedData, ItsHistoryComesBackWhenAViewOpensAgain) {
  const scada::Time from = scada::Now() - std::chrono::hours{1};
  const auto at = [&](int minutes) {
    return from + std::chrono::minutes{minutes};
  };
  auto a = std::make_shared<TestTimedData>();
  auto formula = std::make_shared<ExpressionTimedData>(
      ParseExpression("a * 2"), std::vector<std::shared_ptr<TimedData>>{a});
  // The node keeps its history meanwhile, for a view of its own.
  HistoryView node_view{*a, from};
  a->ReadHistory({Sample(1, at(1)), Sample(2, at(2))},
                 {from - std::chrono::hours{1}, kTimedDataCurrentOnly});

  auto view = std::make_unique<ReadyCountingView>(
      *formula, scada::TimeRange{from, kTimedDataCurrentOnly});
  ASSERT_THAT(Samples(*formula),
              ElementsAre(Pair(at(1), 2.0), Pair(at(2), 4.0)));
  view.reset();
  EXPECT_THAT(Samples(*formula), IsEmpty());

  view = std::make_unique<ReadyCountingView>(
      *formula, scada::TimeRange{from, kTimedDataCurrentOnly});
  EXPECT_THAT(Samples(*formula),
              ElementsAre(Pair(at(1), 2.0), Pair(at(2), 4.0)));
  EXPECT_EQ(view->ready_count(), 1);
}
