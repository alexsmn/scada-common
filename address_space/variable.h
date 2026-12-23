#pragma once

#include "address_space/node.h"
#include "base/lifetime.h"
#include "base/time/time.h"
#include "scada/attribute_service.h"
#include "scada/date_time.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace scada {

class AddressSpace;
class DataType;
class NodeVariableHandle;
class VariableHandle;
class VariableType;
class WriteFlags;
struct AggregateFilter;

class Variable : public Node {
 public:
  Variable();
  virtual ~Variable();

  // Can by any subtype of type definition's data-type.
  virtual const DataType& GetDataType() const;

  // The ValueRank and ArrayDimensions the model declares for this node, for a
  // value that does not show them; unset and empty when it declares none.
  // OPC UA Part 3 §5.6.2 Variable NodeClass,
  // https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2
  std::optional<Int32> value_rank() const { return value_rank_; }
  const std::vector<UInt32>& array_dimensions() const SCADA_LIFETIME_BOUND {
    return array_dimensions_;
  }
  void SetValueRank(std::optional<Int32> value_rank,
                    std::vector<UInt32> array_dimensions) {
    value_rank_ = value_rank;
    array_dimensions_ = std::move(array_dimensions);
  }

  virtual DataValue GetValue() const = 0;
  virtual Status SetValue(const DataValue& data_value) = 0;

  virtual Time GetChangeTime() const = 0;

  virtual std::shared_ptr<VariableHandle> GetVariableHandle() const;

  virtual void Write(
      const scada::ServiceContext& context,
      const scada::WriteValue& input,
      const scada::StatusCallback& callback);

  // TODO: Move to Object.
  virtual void Call(const ServiceContext& context,
                    const NodeId& method_id,
                    const std::vector<Variant>& arguments,
                    const StatusCallback& callback);

  // Node
  virtual NodeClass GetNodeClass() const override final {
    return NodeClass::Variable;
  }
  virtual void Shutdown() override;

 protected:
  mutable std::weak_ptr<NodeVariableHandle> variable_handle_;

 private:
  std::optional<Int32> value_rank_;
  std::vector<UInt32> array_dimensions_;
};

class BaseVariable : public Variable {
 public:
  BaseVariable(const DataType& data_type);

  // Variable
  virtual const DataType& GetDataType() const override { return data_type_; }
  virtual DataValue GetValue() const override { return value_; }
  virtual Status SetValue(const DataValue& data_value) override;
  virtual Time GetChangeTime() const override { return change_time_; }

 protected:
  const DataType& data_type_;
  DataValue value_;
  Time change_time_ = scada::kNullTime;
};

class GenericVariable : public Variable {
 public:
  GenericVariable(const DataType& data_type);
  GenericVariable(NodeId id,
                  QualifiedName browse_name,
                  LocalizedText display_name,
                  const DataType& data_type,
                  Variant default_value = Variant());

  // Variable
  virtual const DataType& GetDataType() const override { return data_type_; }
  virtual DataValue GetValue() const override { return value_; }
  virtual Status SetValue(const DataValue& data_value) override;
  virtual Time GetChangeTime() const override { return change_time_; }

 protected:
  const DataType& data_type_;
  DataValue value_;
  Time change_time_ = scada::kNullTime;
};

}  // namespace scada
