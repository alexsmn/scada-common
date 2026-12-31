#include "attribute_service_impl.h"
#include "base/check.h"

#include "address_space/address_space.h"
#include "address_space/address_space_util.h"
#include "address_space/node.h"
#include "address_space/node_utils.h"
#include "address_space/type_definition.h"
#include "address_space/variable.h"
#include "base/range_util.h"
#include "scada/authorization.h"
#include "scada/co_result.h"
#include "scada/role_permission_encoding.h"

#include <optional>
#include <ranges>
#include <vector>

namespace {

// Whether the caller may call the method `method`, as the router decides when
// it is called: by the node's own RolePermissions when it carries some, else by
// the defaults. The Roles themselves come from the router
// (ServiceContext::role_ids); without one, from the caller's rights.
bool MayCall(const scada::ServiceContext& context, const scada::Node& method) {
  if (!method.role_permissions()) {
    return scada::IsPermitted(context.user_rights(), context.is_anonymous(),
                              scada::Permission::kCall);
  }
  const scada::Permission permissions =
      context.role_ids().empty()
          ? scada::PermissionsForUserFrom(*method.role_permissions(),
                                          context.user_rights(),
                                          context.is_anonymous())
          : scada::PermissionsForRoles(*method.role_permissions(),
                                       context.role_ids());
  return scada::Contains(permissions, scada::Permission::kCall);
}

// ValueRank values: OPC UA Part 3 §5.6.2 Variable NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2
constexpr scada::Int32 kAny = -2;
constexpr scada::Int32 kScalar = -1;
constexpr scada::Int32 kOneDimension = 1;

// The ValueRank of a node: the one the model declares, which is all there is to
// go by when the value is served live and the node holds a placeholder. Failing
// that, the rank of `value`: one dimension for an array (a scada::Variant is
// never multi-dimensional), otherwise `otherwise`.
scada::Int32 ValueRankOf(std::optional<scada::Int32> declared,
                         const scada::Variant& value,
                         scada::Int32 otherwise) {
  return declared.value_or(value.is_array() ? kOneDimension : otherwise);
}

// The ArrayDimensions of a node of `value_rank`: "the maximum supported length
// of each dimension. If the maximum is unknown the value shall be 0", and
// "this Attribute shall be null if the Value is not an array" (Part 3 §5.6.2;
// for a VariableType, §5.6.5,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.5). A rank
// declared without dimensions has one unknown maximum per dimension.
scada::Variant ArrayDimensionsOf(scada::Int32 value_rank,
                                 const std::vector<scada::UInt32>& declared) {
  if (value_rank <= 0)
    return {};
  if (!declared.empty())
    return scada::Variant{declared};
  return scada::Variant{
      std::vector<scada::UInt32>(static_cast<size_t>(value_rank), 0)};
}

}  // namespace

SyncAttributeServiceImpl::SyncAttributeServiceImpl(
    AttributeServiceImplContext&& context)
    : AttributeServiceImplContext{std::move(context)} {}

AttributeServiceImpl::AttributeServiceImpl(
    SyncAttributeService& sync_attribute_service)
    : sync_attribute_service_{sync_attribute_service} {}

scada::CoStatusOr<std::vector<scada::DataValue>> AttributeServiceImpl::Read(
    scada::ServiceContext context,
    std::vector<scada::ReadValueId> inputs) {
  auto results = sync_attribute_service_.Read(context, inputs);
  scada::base::Check(results.size() == inputs.size());

  co_return results;
}

scada::CoStatusOr<std::vector<scada::StatusCode>> AttributeServiceImpl::Write(
    scada::ServiceContext context,
    std::vector<scada::WriteValue> inputs) {
  auto results = sync_attribute_service_.Write(context, inputs);
  co_return results;
}

std::vector<scada::DataValue> SyncAttributeServiceImpl::Read(
    const scada::ServiceContext& context,
    std::span<const scada::ReadValueId> inputs) {
  return inputs |
         std::views::transform(
             [this, &context](const scada::ReadValueId& input) {
               return Read(context, input);
             }) |
         to_vector;
}

scada::DataValue SyncAttributeServiceImpl::Read(
    const scada::ServiceContext& context,
    const scada::ReadValueId& input) {
  std::string_view nested_name;
  auto* node = scada::GetNestedNode(address_space_, input.node_id, nested_name);
  if (!node)
    return {scada::StatusCode::Bad_WrongNodeId, scada::Now()};

  if (nested_name.empty())
    return ReadNode(context, *node, input.attribute_id);

  return {scada::StatusCode::Bad_WrongNodeId, scada::Now()};
}

std::vector<scada::StatusCode> SyncAttributeServiceImpl::Write(
    const scada::ServiceContext& context,
    std::span<const scada::WriteValue> inputs) {
  return std::vector<scada::StatusCode>(inputs.size(),
                                        scada::StatusCode::Bad_WrongNodeId);
}

scada::DataValue SyncAttributeServiceImpl::ReadNode(
    const scada::ServiceContext& context,
    const scada::Node& node,
    scada::AttributeId attribute_id) {
  switch (attribute_id) {
    case scada::AttributeId::NodeClass:
      return scada::MakeReadResult(static_cast<int>(node.GetNodeClass()));

    case scada::AttributeId::BrowseName:
      scada::base::Check(!node.GetBrowseName().empty());
      return scada::MakeReadResult(node.GetBrowseName());

    case scada::AttributeId::DisplayName:
      return scada::MakeReadResult(node.GetDisplayName());

    // UserRolePermissions: the caller's own effective role permissions, always
    // readable by the session (OPC UA Part 3 §5.2.10). Narrowed from the node's
    // RolePermissions override when it carries one, else from the defaults.
    // The Roles themselves come from the router (ServiceContext::role_ids);
    // without one, from the caller's rights.
    case scada::AttributeId::UserRolePermissions:
      if (!context.role_ids().empty()) {
        return scada::MakeReadResult(
            scada::EncodeRolePermissions(scada::UserRolePermissionsFrom(
                node.role_permissions() ? *node.role_permissions()
                                        : scada::DefaultRolePermissions(),
                context.role_ids())));
      }
      return scada::MakeReadResult(scada::EncodeRolePermissions(
          node.role_permissions()
              ? scada::UserRolePermissionsFrom(*node.role_permissions(),
                                               context.user_rights(),
                                               context.is_anonymous())
              : scada::UserRolePermissions(context.user_rights(),
                                           context.is_anonymous())));

    // RolePermissions: the node's full role/permission map, readable only with
    // the ReadRolePermissions permission (OPC UA Part 3 §5.2.9). A node may
    // carry a per-node override; otherwise it publishes the server defaults.
    case scada::AttributeId::RolePermissions:
      if (!scada::IsPermitted(context.user_rights(), context.is_anonymous(),
                              scada::Permission::kReadRolePermissions)) {
        return {scada::StatusCode::Bad_UserAccessDenied, scada::Now()};
      }
      return scada::MakeReadResult(scada::EncodeRolePermissions(
          node.role_permissions() ? *node.role_permissions()
                                  : scada::DefaultRolePermissions()));
  }

  if (auto* variable = scada::AsVariable(&node)) {
    switch (attribute_id) {
      case scada::AttributeId::DataType:
        return scada::MakeReadResult(variable->GetDataType().id());
      case scada::AttributeId::Value:
        return variable->GetValue();
      // Mandatory VariableNode attributes (OPC UA Part 3 §5.6.2,
      // https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2). The
      // node model carries only a declared ValueRank and ArrayDimensions (else
      // they follow the value the node holds), so the rest are conformant
      // defaults: current-read access (these static nodes are not writable
      // through this service), no historizing, and no minimum sampling
      // interval. Clients (and the CTT) require these to be readable rather
      // than Bad_AttributeIdInvalid.
      case scada::AttributeId::ValueRank:
        return scada::MakeReadResult(ValueRankOf(
            variable->value_rank(), variable->GetValue().value, kScalar));
      case scada::AttributeId::ArrayDimensions:
        return scada::MakeReadResult(
            ArrayDimensionsOf(ValueRankOf(variable->value_rank(),
                                          variable->GetValue().value, kScalar),
                              variable->array_dimensions()));
      case scada::AttributeId::AccessLevel:
        return scada::MakeReadResult(
            scada::UInt8{scada::access_level::kCurrentRead});
      // UserAccessLevel narrows AccessLevel by the caller's permissions
      // (OPC UA Part 3 §5.6.2). The caller's rights ride on the ServiceContext.
      case scada::AttributeId::UserAccessLevel:
        return scada::MakeReadResult(scada::UInt8{scada::UserAccessLevel(
            scada::access_level::kCurrentRead, context.user_rights(),
            context.is_anonymous())});
      case scada::AttributeId::Historizing:
        return scada::MakeReadResult(false);
      case scada::AttributeId::MinimumSamplingInterval:
        return scada::MakeReadResult(0.0);
    }
  }

  if (auto* variable_type = scada::AsVariableType(&node)) {
    switch (attribute_id) {
      case scada::AttributeId::DataType:
        return scada::MakeReadResult(variable_type->data_type().id());
      case scada::AttributeId::Value:
        return scada::MakeReadResult(variable_type->default_value());
      // ValueRank is mandatory on a VariableType too (OPC UA Part 3 §5.6.5,
      // https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.5). A type
      // that declares none and has no default value constrains nothing: Any.
      case scada::AttributeId::ValueRank:
        return scada::MakeReadResult(ValueRankOf(
            variable_type->value_rank(), variable_type->default_value(), kAny));
      case scada::AttributeId::ArrayDimensions:
        return scada::MakeReadResult(
            ArrayDimensionsOf(ValueRankOf(variable_type->value_rank(),
                                          variable_type->default_value(), kAny),
                              variable_type->array_dimensions()));
    }
  }

  if (auto* reference_type = scada::AsReferenceType(&node)) {
    switch (attribute_id) {
      // InverseName is required for non-symmetric ReferenceTypes (OPC UA
      // Part 3 §5.3.2,
      // https://reference.opcfoundation.org/Core/Part3/v105/docs/5.3.2); a
      // symmetric type carries none and reads as Bad_WrongAttributeId.
      case scada::AttributeId::InverseName:
        if (reference_type->inverse_name().empty())
          break;
        return scada::MakeReadResult(reference_type->inverse_name());
    }
  }

  if (node.GetNodeClass() == scada::NodeClass::Method) {
    switch (attribute_id) {
      // A method node is executable; UserExecutable narrows it to callers that
      // hold the Call permission (OPC UA Part 3 §5.6.2, UserExecutable is the
      // user-specific value of Executable).
      case scada::AttributeId::Executable:
        return scada::MakeReadResult(true);
      case scada::AttributeId::UserExecutable:
        return scada::MakeReadResult(MayCall(context, node));
    }
  }

  return {scada::StatusCode::Bad_WrongAttributeId, scada::Now()};
}
