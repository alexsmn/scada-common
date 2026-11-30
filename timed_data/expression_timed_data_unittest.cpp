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

std::unique_ptr<ScadaExpression> ParseExpression(const char* formula) {
  auto expression = std::make_unique<ScadaExpression>();
  expression->Parse(formula);
  return expression;
}

}  // namespace

TEST(ExpressionTimedData, Test) {
  auto time = scada::Now();

  auto expression = std::make_unique<ScadaExpression>();
  expression->Parse("x + 5");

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
