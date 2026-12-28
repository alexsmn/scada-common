#include "timed_data/expression_timed_data.h"

#include "base/check.h"
#include "common/scada_expression.h"
#include "common/timed_data_util.h"
#include "timed_data/timed_data_property.h"
#include "timed_data/timed_data_service.h"
#include "timed_data/timed_data_spec.h"
#include "timed_data/timed_data_util.h"

#include <algorithm>

ExpressionTimedData::ExpressionTimedData(
    std::unique_ptr<ScadaExpression> expression,
    std::vector<std::shared_ptr<TimedData>> operands)
    : expression_{std::move(expression)}, operands_{std::move(operands)} {
  for (const auto& operand : operands_) {
    operand->AddObserver(*this);
    operand->AddViewObserver(*this, {from_, kTimedDataCurrentOnly});
  }
  CalculateCurrent();
}

ExpressionTimedData::~ExpressionTimedData() {
  for (const auto& operand : operands_) {
    operand->RemoveObserver(*this);
    operand->RemoveViewObserver(*this);
  }
}

std::string ExpressionTimedData::GetFormula(bool aliases) const {
  return expression_->Format(aliases);
}

scada::LocalizedText ExpressionTimedData::GetTitle() const {
  return scada::ToLocalizedText(expression_->Format(true));
}

void ExpressionTimedData::OnObservedRangesChanged() {
  // History from the earliest time a view asks for, read from the operands'
  // history over the same span.
  const std::vector<scada::TimeRange>& observed = buffer_.observed_ranges();
  from_ = observed.empty() ? kTimedDataCurrentOnly : observed.front().first;
  // The buffer has dropped what no view asks for, its ready ranges included,
  // so what is still computed starts no earlier than `from_`.
  ready_from_ = from_ == kTimedDataCurrentOnly ? kTimedDataCurrentOnly
                                               : std::max(ready_from_, from_);

  for (const auto& operand : operands_) {
    operand->AddObserver(*this);
    operand->AddViewObserver(*this, {from_, kTimedDataCurrentOnly});
  }

  if (historical()) {
    UpdateReadyRange();
  }

  CalculateCurrent();
}

void ExpressionTimedData::Acknowledge() {
  for (size_t i = 0; i < operands_.size(); ++i)
    operands_[i]->Acknowledge();
}

scada::Time ExpressionTimedData::GetOperandsReadyFrom() const {
  scada::Time ready_from = scada::kNullTime;

  scada::TimeRange range{from_, kTimedDataCurrentOnly};
  for (size_t i = 0; i < operands_.size(); ++i) {
    const auto& operand = *operands_[i];
    scada::Time operand_ready_from =
        GetReadyFrom(operand.GetReadyRanges(), range);

    if (operand_ready_from == kTimedDataCurrentOnly)
      return kTimedDataCurrentOnly;

    scada::base::Check(!scada::IsNull(operand_ready_from));
    if (operand_ready_from > ready_from)
      ready_from = operand_ready_from;
  }

  return scada::IsNull(ready_from) ? kTimedDataCurrentOnly : ready_from;
}

namespace {

// Adds an `operand` of a formula to the time the formula's outage was noticed,
// null if there is none yet. The formula is unknown from the first of them on.
void AddOutage(scada::Time& outage_time, const scada::DataValue& operand) {
  if (!operand.qualifier.offline() || scada::IsNull(operand.server_timestamp))
    return;
  if (scada::IsNull(outage_time) || operand.server_timestamp < outage_time)
    outage_time = operand.server_timestamp;
}

}  // namespace

void ExpressionTimedData::CalculateValuesInRange(
    const scada::TimeRange& range) {
  scada::base::Check(!scada::IsNull(range.first));
  scada::base::Check(scada::IsNull(range.second) ||
                     range.first <= range.second);

  // Coalesce the per-value inserts below into a single observer notification.
  auto batch = buffer_.BeginUpdate();

  // A value at every time an operand changes inside the range, from the
  // value each operand held then: its operands' samples merged in time order.
  const size_t num_operands = operands_.size();
  std::vector<size_t> next(num_operands);
  for (size_t i = 0; i < num_operands; ++i) {
    const std::span<const scada::DataValue> values = operands_[i]->GetValues();
    next[i] = LowerBound(values, range.first);
    // What it held when the range starts: its last sample before, if any.
    expression_->items[i].value =
        next[i] > 0 ? values[next[i] - 1] : scada::DataValue{};
  }

  for (;;) {
    // The next time an operand changes.
    scada::Time time = scada::kNullTime;
    for (size_t i = 0; i < num_operands; ++i) {
      const std::span<const scada::DataValue> values =
          operands_[i]->GetValues();
      if (next[i] == values.size())
        continue;
      const scada::Time& sample_time = values[next[i]].source_timestamp;
      if (!scada::IsNull(range.second) && sample_time > range.second)
        continue;
      if (scada::IsNull(time) || sample_time < time)
        time = sample_time;
    }
    if (scada::IsNull(time))
      break;

    scada::Qualifier total_qualifier;
    scada::Time outage_time = scada::kNullTime;
    for (size_t i = 0; i < num_operands; ++i) {
      const std::span<const scada::DataValue> values =
          operands_[i]->GetValues();
      ScadaExpression::Item& item = expression_->items[i];
      while (next[i] < values.size() &&
             values[next[i]].source_timestamp <= time) {
        item.value = values[next[i]];
        ++next[i];
      }
      total_qualifier.InheritDoubt(item.value.qualifier);
      AddOutage(outage_time, item.value);
    }

    // An operand with no value yet leaves the formula without one.
    scada::StatusOr<scada::Variant> total_value =
        expression_->CalculateStatus();
    if (total_value.ok() && !total_value->is_null()) {
      // A recomputed historical sample has no server timestamp of its own:
      // kNullTime, not a default-constructed scada::Time (the Unix epoch).
      // The insert may be rejected in favor of an existing value with the
      // same timestamp; that is data-dependent, not an invariant.
      buffer_.InsertOrUpdate(scada::DataValue{
          std::move(*total_value), total_qualifier, time, outage_time});
    }
  }
}

void ExpressionTimedData::UpdateReadyRange() {
  scada::base::Check(historical());

  // Computed so far: from `ready_from_` on. The operands may now have history
  // further back.
  const scada::Time operands_ready_from = GetOperandsReadyFrom();
  if (operands_ready_from == kTimedDataCurrentOnly ||
      operands_ready_from >= ready_from_) {
    return;
  }

  scada::base::Check(!scada::IsNull(operands_ready_from));

  CalculateValuesInRange({operands_ready_from, ready_from_});
  ready_from_ = operands_ready_from;
  buffer_.AddReadyRange({ready_from_, kTimedDataCurrentOnly});
}

bool ExpressionTimedData::CalculateCurrent() {
  scada::Qualifier total_qualifier;

  size_t num_operands = operands_.size();

  scada::Time max_update_time = scada::kNullTime;
  scada::Time outage_time = scada::kNullTime;
  for (size_t i = 0; i < num_operands; ++i) {
    const auto& operand = *operands_[i];

    expression_->items[i].value = scada::DataValue();

    const auto& cur = operand.GetDataValue();
    if (scada::IsNull(cur.source_timestamp))
      continue;

    // calculate value
    expression_->items[i].value = cur;

    // find maximal change and update times
    const scada::Time& update_time = cur.source_timestamp;
    if (!scada::IsNull(update_time)) {
      if (scada::IsNull(max_update_time) || update_time > max_update_time)
        max_update_time = update_time;
    }

    // update flags
    total_qualifier.InheritDoubt(cur.qualifier);
    AddOutage(outage_time, cur);
  }

  scada::Variant total_value;
  if (auto calculated = expression_->CalculateStatus(); calculated.ok()) {
    total_value = std::move(*calculated);
  }

  auto now = scada::Now();
  if (num_operands == 0)
    max_update_time = now;

  scada::DataValue data_value{std::move(total_value), total_qualifier,
                              max_update_time,
                              scada::IsNull(outage_time) ? now : outage_time};
  return UpdateCurrent(data_value);
}

void ExpressionTimedData::OnTimedDataUpdates(
    std::span<const scada::DataValue> values) {
  // An operand's buffer tells every observer of each change, whatever range
  // each asked for (TimedDataBuffer::NotifyRange), so this hears an operand
  // that another view keeps history of -- a node in a table beside a formula
  // over it -- while it keeps none itself, and samples from before its own
  // ready range. Their timestamps are the server's, so neither is an
  // invariant: only the computed range, from |ready_from_| on, is recomputed.
  if (!historical() || values.empty() ||
      values.back().source_timestamp < ready_from_) {
    return;
  }
  // A changed sample changes every value computed after it, up to the
  // operand's next sample, so everything from it on is recomputed.
  scada::TimeRange range{std::max(values.front().source_timestamp, ready_from_),
                         kTimedDataCurrentOnly};

  // Clear then recompute the affected range as one logical change, told to
  // the views once.
  auto batch = buffer_.BeginUpdate();
  buffer_.ClearRange(range);
  CalculateValuesInRange(range);
}

void ExpressionTimedData::OnPropertyChanged(const PropertySet& properties) {
  if (properties.is_current_changed() && CalculateCurrent()) {
    NotifyPropertyChanged(PropertySet(PROPERTY_CURRENT));
  }
}

void ExpressionTimedData::OnTimedDataReady() {
  // Heard from an operand whose history another view reads, too, while no
  // view asks this formula for history (see OnTimedDataUpdates).
  if (!historical())
    return;

  UpdateReadyRange();
}

const EventSet* ExpressionTimedData::GetEvents() const {
  return nullptr;
}
