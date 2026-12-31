#pragma once

#include "scada/data_value.h"
#include "scada/status.h"
#include "scada/status_or.h"

#include <string>
#include <string_view>
#include <vector>

namespace expression {
class Expression;
}

// A formula over the values of named items.
class ScadaExpression {
 public:
  ScadaExpression();
  ~ScadaExpression();

  struct Item {
    std::string name;
    scada::DataValue value;
  };

  // Calculate node count of expression tree.
  size_t GetNodeCount() const;
  // Check expression consists from single item and return item name.
  bool IsSingleName(std::string& item_name) const;
  static bool IsSingleName(std::string_view formula, std::string& item_name);

  // Bad_CantParseString, and an empty expression, when `formula` is malformed.
  [[nodiscard]] scada::Status ParseStatus(std::string_view formula);

  // The number that the formula makes of the values of `items`, or null while
  // any of them has none. Bad when it makes no number, such as of a string.
  scada::StatusOr<scada::Variant> CalculateStatus() const;

  std::string Format(bool aliases = false) const;

  void Clear();

  using ItemList = std::vector<Item>;

  ItemList items;

 protected:
  std::unique_ptr<expression::Expression> expression_;
};
