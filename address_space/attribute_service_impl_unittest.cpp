#include "attribute_service_impl.h"

#include "address_space/test/test_address_space.h"
#include "base/test/awaitable_test.h"
#include "scada/access_rights.h"
#include "scada/authorization.h"
#include "scada/data_value.h"
#include "scada/extension_object.h"
#include "scada/role_permission_encoding.h"
#include "scada/service_context.h"
#include "scada/test/status_matchers.h"

#include <cstdint>

#include <gmock/gmock.h>

using namespace testing;

namespace {

TEST(AttributeServiceImpl, CoroutineReadReturnsSyncResults) {
  TestAddressSpace address_space;
  TestExecutor executor;

  std::vector<scada::ReadValueId> inputs{
      {.node_id = address_space.kTestNode1Id,
       .attribute_id = scada::AttributeId::DisplayName},
      {.node_id = address_space.MakeNestedNodeId(address_space.kTestNode1Id,
                                                 address_space.kTestProp1Id),
       .attribute_id = scada::AttributeId::Value}};

  ASSERT_OK_AND_ASSIGN(
      auto results,
      WaitAwaitable(executor, address_space.attribute_service_impl.Read(
                                  scada::ServiceContext{}, inputs)));

  ASSERT_EQ(results.size(), 2u);
  EXPECT_EQ(results[0].status_code, scada::StatusCode::Good);
  EXPECT_EQ(results[0].value,
            scada::Variant{scada::LocalizedText{u"TestNode1DisplayName"}});
  EXPECT_EQ(results[1].status_code, scada::StatusCode::Good);
  EXPECT_EQ(results[1].value, scada::Variant{"TestNode1.TestProp1.Value"});
}

TEST(AttributeServiceImpl, CoroutineWriteReturnsSyncResults) {
  TestAddressSpace address_space;
  TestExecutor executor;

  std::vector<scada::WriteValue> inputs{
      {.node_id = address_space.kTestNode1Id,
       .attribute_id = scada::AttributeId::Value,
       .value = scada::Variant{scada::Int32{42}}}};

  ASSERT_OK_AND_ASSIGN(
      auto results,
      WaitAwaitable(executor, address_space.attribute_service_impl.Write(
                                  scada::ServiceContext{}, inputs)));

  ASSERT_EQ(results.size(), 1u);
  EXPECT_EQ(results[0], scada::StatusCode::Bad_WrongNodeId);
}

TEST(AttributeServiceImpl, ReadsMandatoryVariableAttributes) {
  TestAddressSpace address_space;

  const std::vector<scada::ReadValueId> inputs{
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::ValueRank},
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::AccessLevel},
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::UserAccessLevel},
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::Historizing},
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::MinimumSamplingInterval}};

  const auto results = address_space.sync_attribute_service_impl.Read(
      scada::ServiceContext{}, inputs);

  ASSERT_EQ(results.size(), 5u);
  for (const auto& result : results)
    EXPECT_EQ(result.status_code, scada::StatusCode::Good);
  EXPECT_EQ(results[0].value, scada::Variant{scada::Int32{-1}});
  EXPECT_EQ(results[1].value, scada::Variant{scada::UInt8{0x01}});
  EXPECT_EQ(results[2].value, scada::Variant{scada::UInt8{0x01}});
  EXPECT_EQ(results[3].value, scada::Variant{false});
  EXPECT_EQ(results[4].value, scada::Variant{0.0});
}

// ValueRank and ArrayDimensions describe the value the node holds: a scalar is
// ValueRank Scalar with null ArrayDimensions; an array is one dimension of
// unknown maximum length. OPC UA Part 3 §5.6.2 Variable NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2
TEST(AttributeServiceImpl, ValueRankAndArrayDimensionsFollowTheValue) {
  TestAddressSpace address_space;
  const scada::NodeId array_id{701, TestAddressSpace::kNamespaceIndex};
  address_space.CreateNode(
      {.node_id = array_id,
       .node_class = scada::NodeClass::Variable,
       .type_definition_id = scada::id::BaseVariableType,
       .parent_id = address_space.kTestNode1Id,
       .reference_type_id = scada::id::HasComponent,
       .attributes = scada::NodeAttributes{
           .browse_name = "TestArray",
           .display_name = u"TestArray",
           .value = scada::Variant{std::vector<scada::Int32>{1, 2, 3}}}});

  const auto read = [&](const scada::NodeId& node_id,
                        scada::AttributeId attribute_id) {
    const std::vector<scada::ReadValueId> inputs{
        {.node_id = node_id, .attribute_id = attribute_id}};
    return address_space.sync_attribute_service_impl
        .Read(scada::ServiceContext{}, inputs)
        .at(0);
  };

  const auto scalar_dimensions =
      read(address_space.kTestProp1Id, scada::AttributeId::ArrayDimensions);
  EXPECT_EQ(scalar_dimensions.status_code, scada::StatusCode::Good);
  EXPECT_TRUE(scalar_dimensions.value.is_null());

  const auto array_rank = read(array_id, scada::AttributeId::ValueRank);
  EXPECT_EQ(array_rank.status_code, scada::StatusCode::Good);
  EXPECT_EQ(array_rank.value, scada::Variant{scada::Int32{1}});
  const auto array_dimensions =
      read(array_id, scada::AttributeId::ArrayDimensions);
  EXPECT_EQ(array_dimensions.status_code, scada::StatusCode::Good);
  EXPECT_EQ(array_dimensions.value,
            (scada::Variant{std::vector<scada::UInt32>{0}}));
}

// A node whose value is served live holds no value of its own, so the ValueRank
// it declares is what it answers. OPC UA Part 3 §5.6.2 Variable NodeClass,
// https://reference.opcfoundation.org/Core/Part3/v105/docs/5.6.2
TEST(AttributeServiceImpl, DeclaredValueRankWinsOverAPlaceholderValue) {
  TestAddressSpace address_space;
  const auto create = [&](scada::NumericId id, std::string_view name,
                          scada::Int32 value_rank,
                          std::vector<scada::UInt32> array_dimensions) {
    const scada::NodeId node_id{id, TestAddressSpace::kNamespaceIndex};
    address_space.CreateNode(
        {.node_id = node_id,
         .node_class = scada::NodeClass::Variable,
         .type_definition_id = scada::id::BaseVariableType,
         .parent_id = address_space.kTestNode1Id,
         .reference_type_id = scada::id::HasComponent,
         .attributes = scada::NodeAttributes{
             .browse_name = std::string{name},
             .display_name = u"Placeholder",
             .value_rank = value_rank,
             .array_dimensions = std::move(array_dimensions),
             .value = scada::Variant{}}});
    return node_id;
  };
  const auto read = [&](const scada::NodeId& node_id,
                        scada::AttributeId attribute_id) {
    const std::vector<scada::ReadValueId> inputs{
        {.node_id = node_id, .attribute_id = attribute_id}};
    return address_space.sync_attribute_service_impl
        .Read(scada::ServiceContext{}, inputs)
        .at(0)
        .value;
  };

  const auto bounded = create(701, "Bounded", 1, {346});
  EXPECT_EQ(read(bounded, scada::AttributeId::ValueRank),
            scada::Variant{scada::Int32{1}});
  EXPECT_EQ(read(bounded, scada::AttributeId::ArrayDimensions),
            (scada::Variant{std::vector<scada::UInt32>{346}}));
  // The declaration does not invent a value.
  EXPECT_TRUE(read(bounded, scada::AttributeId::Value).is_null());

  // Dimensions left undeclared are one unknown maximum per dimension.
  const auto matrix = create(702, "Matrix", 2, {});
  EXPECT_EQ(read(matrix, scada::AttributeId::ValueRank),
            scada::Variant{scada::Int32{2}});
  EXPECT_EQ(read(matrix, scada::AttributeId::ArrayDimensions),
            (scada::Variant{std::vector<scada::UInt32>{0, 0}}));

  // Any (-2) is not an array declaration.
  const auto any = create(703, "Any", -2, {});
  EXPECT_EQ(read(any, scada::AttributeId::ValueRank),
            scada::Variant{scada::Int32{-2}});
  EXPECT_TRUE(read(any, scada::AttributeId::ArrayDimensions).is_null());
}

TEST(AttributeServiceImpl, UserAccessLevelIsBoundedByNodeAccessLevel) {
  TestAddressSpace address_space;

  // The static node advertises only CurrentRead, so even a fully entitled
  // caller sees UserAccessLevel == CurrentRead: a user cannot gain write access
  // the node itself does not offer (OPC UA Part 3 §5.6.2).
  const std::uint32_t root_rights =
      scada::AccessRightBit(scada::AccessRight::kConfigure) |
      scada::AccessRightBit(scada::AccessRight::kControl);
  const scada::ServiceContext context = scada::ServiceContext{}
                                            .with_user_id(scada::NodeId{1, 1})
                                            .with_user_rights(root_rights);

  const std::vector<scada::ReadValueId> inputs{
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::AccessLevel},
      {.node_id = address_space.kTestProp1Id,
       .attribute_id = scada::AttributeId::UserAccessLevel}};

  const auto results =
      address_space.sync_attribute_service_impl.Read(context, inputs);

  ASSERT_EQ(results.size(), 2u);
  EXPECT_EQ(results[0].value, scada::Variant{scada::UInt8{0x01}});
  EXPECT_EQ(results[1].value, scada::Variant{scada::UInt8{0x01}});
}

TEST(AttributeServiceImpl, MethodUserExecutableFollowsCallPermission) {
  TestAddressSpace address_space;

  const scada::NodeId method_id{700, TestAddressSpace::kNamespaceIndex};
  address_space.CreateNode(
      {.node_id = method_id,
       .node_class = scada::NodeClass::Method,
       .parent_id = address_space.kTestNode1Id,
       .reference_type_id = scada::id::HasComponent,
       .attributes = scada::NodeAttributes{.browse_name = "TestMethod",
                                           .display_name = u"TestMethod"}});

  const std::uint32_t control_rights =
      scada::AccessRightBit(scada::AccessRight::kControl);

  const auto read = [&](scada::AttributeId attribute_id,
                        const scada::ServiceContext& context) {
    const std::vector<scada::ReadValueId> inputs{
        {.node_id = method_id, .attribute_id = attribute_id}};
    return address_space.sync_attribute_service_impl.Read(context, inputs)
        .at(0);
  };

  // Executable is always true for a method.
  EXPECT_EQ(read(scada::AttributeId::Executable, scada::ServiceContext{}).value,
            scada::Variant{true});

  // UserExecutable tracks the Call permission: an Operator (Control) may call;
  // a plain authenticated Observer and an anonymous caller may not.
  const scada::ServiceContext operator_context =
      scada::ServiceContext{}
          .with_user_id(scada::NodeId{1, 1})
          .with_user_rights(control_rights);
  const scada::ServiceContext observer_context =
      scada::ServiceContext{}.with_user_id(scada::NodeId{1, 1});

  EXPECT_EQ(read(scada::AttributeId::UserExecutable, operator_context).value,
            scada::Variant{true});
  EXPECT_EQ(read(scada::AttributeId::UserExecutable, observer_context).value,
            scada::Variant{false});
  EXPECT_EQ(
      read(scada::AttributeId::UserExecutable, scada::ServiceContext{}).value,
      scada::Variant{false});
}

// Backlog 1273: a method's own RolePermissions decide who may call it, so they
// decide UserExecutable too.
TEST(AttributeServiceImpl, UserExecutableFollowsTheMethodsOwnPermissions) {
  TestAddressSpace address_space;
  const scada::NodeId method_id{700, TestAddressSpace::kNamespaceIndex};
  address_space.CreateNode(
      {.node_id = method_id,
       .node_class = scada::NodeClass::Method,
       .parent_id = address_space.kTestNode1Id,
       .reference_type_id = scada::id::HasComponent,
       .attributes = scada::NodeAttributes{.browse_name = "TestMethod",
                                           .display_name = u"TestMethod"}});
  const scada::NodeId engineer =
      scada::WellKnownRoleId(scada::WellKnownRole::kEngineer);
  const scada::NodeId operator_role =
      scada::WellKnownRoleId(scada::WellKnownRole::kOperator);

  const auto executable = [&](const scada::ServiceContext& context) {
    return address_space.sync_attribute_service_impl
        .Read(context,
              std::vector<scada::ReadValueId>{
                  {.node_id = method_id,
                   .attribute_id = scada::AttributeId::UserExecutable}})
        .at(0)
        .value;
  };
  const auto user = [](scada::AccessRight right) {
    return scada::ServiceContext{}
        .with_user_id(scada::NodeId{1, 1})
        .with_user_rights(scada::AccessRightBit(right));
  };
  const scada::ServiceContext configurer = user(scada::AccessRight::kConfigure);
  const scada::ServiceContext controller = user(scada::AccessRight::kControl);
  EXPECT_EQ(executable(configurer), scada::Variant{true});

  address_space.GetMutableNode(method_id)->SetRolePermissions(
      {{.role_id = operator_role, .permissions = scada::Permission::kCall},
       {.role_id = engineer, .permissions = scada::Permission::kBrowse}});
  EXPECT_EQ(executable(configurer), scada::Variant{false});
  EXPECT_EQ(executable(controller), scada::Variant{true});
  // The Roles the session holds go before what its rights suggest.
  EXPECT_EQ(
      executable(user(scada::AccessRight::kControl).with_role_ids({engineer})),
      scada::Variant{false});
}

TEST(AttributeServiceImpl, ServesUserRolePermissionsAndGatesRolePermissions) {
  TestAddressSpace address_space;

  const std::uint32_t control_rights =
      scada::AccessRightBit(scada::AccessRight::kControl);
  const scada::ServiceContext operator_context =
      scada::ServiceContext{}
          .with_user_id(scada::NodeId{1, 1})
          .with_user_rights(control_rights);

  const auto read = [&](scada::AttributeId attribute_id,
                        const scada::ServiceContext& context) {
    const std::vector<scada::ReadValueId> inputs{
        {.node_id = address_space.kTestNode1Id, .attribute_id = attribute_id}};
    return address_space.sync_attribute_service_impl.Read(context, inputs)
        .at(0);
  };

  // UserRolePermissions is always readable and reflects the caller's roles: an
  // operator holds AuthenticatedUser + Observer + Operator (3 entries).
  const auto user_roles =
      read(scada::AttributeId::UserRolePermissions, operator_context);
  EXPECT_EQ(user_roles.status_code, scada::StatusCode::Good);
  ASSERT_TRUE(user_roles.value.is_array());
  EXPECT_EQ(user_roles.value.get<std::vector<scada::ExtensionObject>>().size(),
            3u);

  // RolePermissions requires the ReadRolePermissions permission: an operator
  // has it (8 well-known roles), an anonymous caller does not.
  const auto role_perms =
      read(scada::AttributeId::RolePermissions, operator_context);
  EXPECT_EQ(role_perms.status_code, scada::StatusCode::Good);
  EXPECT_EQ(role_perms.value.get<std::vector<scada::ExtensionObject>>().size(),
            8u);

  const auto denied =
      read(scada::AttributeId::RolePermissions, scada::ServiceContext{});
  EXPECT_EQ(denied.status_code, scada::StatusCode::Bad_UserAccessDenied);
}

// Backlog 1241: an Engineer is not listed as an administrator, although both
// Roles carry the Configure right.
TEST(AttributeServiceImpl, UserRolePermissionsListsTheSessionsRoles) {
  TestAddressSpace address_space;
  const scada::NodeId engineer =
      scada::WellKnownRoleId(scada::WellKnownRole::kEngineer);
  const auto context = scada::ServiceContext{}
                           .with_user_id(scada::NodeId{1, 1})
                           .with_user_rights(scada::AccessRightBit(
                               scada::AccessRight::kConfigure))
                           .with_role_ids({engineer});
  const std::vector<scada::ReadValueId> inputs{
      {.node_id = address_space.kTestNode1Id,
       .attribute_id = scada::AttributeId::UserRolePermissions}};

  EXPECT_EQ(scada::DecodeRolePermissions(
                address_space.sync_attribute_service_impl.Read(context, inputs)
                    .at(0)
                    .value),
            (std::vector<scada::RolePermissionType>{
                {.role_id = engineer,
                 .permissions = scada::DefaultPermissionsForRole(
                     scada::WellKnownRole::kEngineer)}}));
}

TEST(AttributeServiceImpl, PerNodeRolePermissionsOverride) {
  TestAddressSpace address_space;

  // A per-node override on TestNode1: Observer may only browse, Operator may
  // also write (OPC UA Part 3 §5.2.9).
  const std::vector<scada::RolePermissionType> override_permissions = {
      {.role_id = scada::WellKnownRoleId(scada::WellKnownRole::kObserver),
       .permissions = scada::Permission::kBrowse},
      {.role_id = scada::WellKnownRoleId(scada::WellKnownRole::kOperator),
       .permissions = scada::Permission::kBrowse | scada::Permission::kWrite}};
  address_space.GetMutableNode(address_space.kTestNode1Id)
      ->SetRolePermissions(override_permissions);

  const std::uint32_t control_rights =
      scada::AccessRightBit(scada::AccessRight::kControl);
  const scada::ServiceContext operator_context =
      scada::ServiceContext{}
          .with_user_id(scada::NodeId{1, 1})
          .with_user_rights(control_rights);

  const auto read = [&](scada::AttributeId attribute_id,
                        const scada::ServiceContext& context) {
    const std::vector<scada::ReadValueId> inputs{
        {.node_id = address_space.kTestNode1Id, .attribute_id = attribute_id}};
    return address_space.sync_attribute_service_impl.Read(context, inputs)
        .at(0);
  };

  // RolePermissions returns the override (2 entries), not the 8 defaults.
  const auto role_perms =
      read(scada::AttributeId::RolePermissions, operator_context);
  EXPECT_EQ(role_perms.status_code, scada::StatusCode::Good);
  EXPECT_EQ(role_perms.value.get<std::vector<scada::ExtensionObject>>().size(),
            2u);

  // The operator holds Observer + Operator, so its UserRolePermissions narrows
  // to both matching override entries.
  const auto user_roles =
      read(scada::AttributeId::UserRolePermissions, operator_context);
  EXPECT_EQ(user_roles.value.get<std::vector<scada::ExtensionObject>>().size(),
            2u);

  // An anonymous caller matches no entry in this override.
  const auto anon_roles =
      read(scada::AttributeId::UserRolePermissions, scada::ServiceContext{});
  EXPECT_TRUE(
      anon_roles.value.get<std::vector<scada::ExtensionObject>>().empty());
}

TEST(AttributeServiceImpl, ReadNestedNodeWithSinglePartName) {
  TestAddressSpace address_space;

  std::vector<scada::ReadValueId> inputs{
      {.node_id = address_space.MakeNestedNodeId(address_space.kTestNode1Id,
                                                 address_space.kTestProp1Id),
       .attribute_id = scada::AttributeId::Value}};

  auto results = address_space.sync_attribute_service_impl.Read(
      scada::ServiceContext{}, inputs);

  ASSERT_EQ(results.size(), 1u);
  EXPECT_EQ(results[0].status_code, scada::StatusCode::Good);
  EXPECT_EQ(results[0].value, scada::Variant{"TestNode1.TestProp1.Value"});
}

}  // namespace
