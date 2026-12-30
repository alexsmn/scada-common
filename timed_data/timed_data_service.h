#pragma once

#include "scada/aggregate_filter.h"

#include <memory>
#include <string>
#include <string_view>

class TimedData;
struct TimedDataContext;

class TimedDataService {
 public:
  virtual ~TimedDataService() {}

  virtual std::shared_ptr<TimedData> GetNodeTimedData(
      const scada::NodeId& node_id,
      const scada::AggregateFilter& aggregation) = 0;

  virtual std::shared_ptr<TimedData> GetFormulaTimedData(
      std::string_view formula,
      const scada::AggregateFilter& aggregation) = 0;

  // `address` with the project's short names replaced by what they stand for.
  // They may still be on their way from the server: they are known once the
  // timed data of an address using one has found its node.
  virtual std::string ExpandShortNames(std::string_view address) const {
    return std::string{address};
  }
};
