#pragma once

#include "timed_data/base_timed_data.h"
#include "timed_data/timed_data_observer.h"

#include <memory>
#include <vector>

class ScadaExpression;

class ExpressionTimedData final : public BaseTimedData,
                                  private TimedDataObserver,
                                  private TimedDataViewObserver {
 public:
  ExpressionTimedData(std::unique_ptr<ScadaExpression> expression,
                      std::vector<std::shared_ptr<TimedData>> operands);
  ~ExpressionTimedData();

  // TimedData
  virtual std::string GetFormula(bool aliases) const override;
  virtual scada::LocalizedText GetTitle() const override;
  virtual std::span<const std::shared_ptr<TimedData>> GetOperands()
      const override {
    return operands_;
  }
  virtual const EventSet* GetEvents() const override;
  virtual void Acknowledge() override;

 private:
  // Get earliest time from which all operands are ready.
  // Returns |kTimedDataCurrentOnly| if one of operands is not ready.
  scada::Time GetOperandsReadyFrom() const;

  // Computes the history the operands have become ready for since the last
  // call, back to the earliest time all of them are ready from, and marks it
  // ready.
  void UpdateReadyRange();

  // Computes expression values across `range` from the operands and inserts
  // them into the buffer (coalescing the inserts into one notification).
  void CalculateValuesInRange(const scada::TimeRange& range);
  bool CalculateCurrent();

  // TimedData
  virtual void OnObservedRangesChanged() override;

  // TimedDataObserver
  virtual void OnPropertyChanged(const PropertySet& properties) override;

  // TimedDataViewObserver
  virtual void OnTimedDataUpdates(
      std::span<const scada::DataValue> values) override;
  virtual void OnTimedDataReady() override;

  std::unique_ptr<ScadaExpression> expression_;
  std::vector<std::shared_ptr<TimedData>> operands_;

  // The earliest time a view asks for history from, and the operands are
  // watched from; kTimedDataCurrentOnly when no view asks for history.
  scada::Time from_ = kTimedDataCurrentOnly;
  // History is computed from this time up to now; kTimedDataCurrentOnly
  // while nothing is. Never earlier than `from_`.
  scada::Time ready_from_ = kTimedDataCurrentOnly;
};
