#include "opcua_bridge/conversion.h"
#include "opcua_bridge/service_conversion.h"

#include "scada/authorization.h"
#include "scada/extension_object.h"
#include "scada/identity_mapping_rule_encoding.h"
#include "scada/range_encoding.h"
#include "scada/user_management_encoding.h"

#include "opcua/events/event_filter.h"
#include "opcua/monitored/monitored_item.h"
#include "opcua/transport/binary/codec_utils.h"
#include "opcua/ua/ua_extension_object_any.h"
#include "opcua/ua/ua_types.h"

#include <boost/json/value.hpp>

#include <any>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace scada::opcua_bridge {
namespace {

// Round-trips a scada value through opcua and back; the result must equal the
// original. This simultaneously exercises both conversion directions and
// proves the two type universes coexist in one translation unit.
template <class T>
void ExpectRoundTrip(const T& original) {
  EXPECT_EQ(ToScada(ToOpcua(original)), original);
}

TEST(ConversionTest, NodeId) {
  ExpectRoundTrip(scada::NodeId{42u});
  ExpectRoundTrip(scada::NodeId{1234u, 3});
  ExpectRoundTrip(scada::NodeId{scada::String{"the.node"}, 2});
  ExpectRoundTrip(scada::NodeId{scada::ByteString{'a', 'b', 'c'}, 1});
  ExpectRoundTrip(scada::NodeId{});
}

// A Guid id from a third-party server survives the bridge in both directions
// (backlog 826); it used to become the null scada::NodeId.
TEST(ConversionTest, GuidNodeIdRoundTrips) {
  const opcua::Guid guid =
      *opcua::Guid::FromString("C496578A-0DFE-4B8F-870A-745238C6AEAE");
  const opcua::NodeId opcua_id{guid, 2};

  const scada::NodeId converted = ToScada(opcua_id);

  ASSERT_EQ(converted.type(), scada::NodeIdType::Guid);
  EXPECT_EQ(converted.namespace_index(), 2);
  EXPECT_EQ(converted.guid_id().ToString(),
            "C496578A-0DFE-4B8F-870A-745238C6AEAE");
  EXPECT_EQ(ToOpcua(converted), opcua_id);
  ExpectRoundTrip(converted);
}

TEST(ConversionTest, RolePermissionTypeExtensionObjectEncodesBinaryBody) {
  const scada::RolePermissionType role{
      .role_id = scada::NodeId{15680u, 0},  // WellKnownRole_Operator
      .permissions = scada::Permission::kRead | scada::Permission::kWrite};
  const scada::ExtensionObject scada_object{
      scada::ExpandedNodeId{scada::NodeId{96u, 0}}, std::any{role}};

  const opcua::ExtensionObject opcua_object = ToOpcua(scada_object);

  // The wire encoding id is RolePermissionType_Encoding_DefaultBinary (i=128).
  EXPECT_EQ(opcua_object.data_type_id().node_id().numeric_id(), 128u);

  // The body decodes back to the original role id and permission bits.
  const auto* body = std::any_cast<std::vector<char>>(&opcua_object.value());
  ASSERT_NE(body, nullptr);
  opcua::binary::Decoder decoder{*body};
  opcua::NodeId decoded_role_id;
  std::uint32_t decoded_permissions = 0;
  ASSERT_TRUE(decoder.Decode(decoded_role_id));
  ASSERT_TRUE(decoder.Decode(decoded_permissions));
  EXPECT_EQ(decoded_role_id.numeric_id(), 15680u);
  EXPECT_EQ(decoded_permissions,
            static_cast<std::uint32_t>(scada::Permission::kRead |
                                       scada::Permission::kWrite));
}

// An IdentityMappingRuleType payload survives the boundary in BOTH directions:
// the encode side emits the DefaultBinary body (CriteriaType Int32 + Criteria
// String per the official 1.05 Opc.Ua.Types.bsd.xml), and the decode side
// reconstructs the typed rule from that body — so AddIdentity/RemoveIdentity
// method arguments (OPC UA Part 18 §4.4.5/§4.4.6) arrive structured.
TEST(ConversionTest, IdentityMappingRuleExtensionObjectRoundTrips) {
  const scada::IdentityMappingRule rule{
      .criteria_type = scada::IdentityCriteriaType::kUserName,
      .criteria = "svc-site-a"};
  const scada::ExtensionObject scada_object =
      scada::MakeIdentityMappingRuleObject(rule);

  const opcua::ExtensionObject opcua_object = ToOpcua(scada_object);

  // The wire encoding id is IdentityMappingRuleType_Encoding_DefaultBinary.
  EXPECT_EQ(opcua_object.data_type_id().node_id().numeric_id(),
            scada::kIdentityMappingRuleTypeDefaultBinaryId);

  const scada::ExtensionObject decoded = ToScada(opcua_object);
  EXPECT_EQ(decoded.data_type_id().node_id().numeric_id(),
            scada::kIdentityMappingRuleTypeDataTypeId);
  const auto decoded_rule = scada::DecodeIdentityMappingRule(decoded);
  ASSERT_TRUE(decoded_rule.has_value());
  EXPECT_EQ(*decoded_rule, rule);
}

// A client on the UA-JSON transport may send the rule with a JSON body, which
// OPC UA Part 6 §5.4.2.16 allows as well as a binary one.
TEST(ConversionTest, IdentityMappingRuleWithAJsonBodyIsRead) {
  const opcua::ExtensionObject object{
      opcua::ExpandedNodeId{opcua::NodeId{
          opcua::ua::JsonEncodingId<opcua::ua::IdentityMappingRuleType>::value,
          0}},
      std::any{
          boost::json::value{{"CriteriaType", 1}, {"Criteria", "petrov"}}}};

  const auto rule = scada::DecodeIdentityMappingRule(ToScada(object));
  ASSERT_TRUE(rule.has_value());
  EXPECT_EQ(*rule, (scada::IdentityMappingRule{
                       .criteria_type = scada::IdentityCriteriaType::kUserName,
                       .criteria = "petrov"}));
}

// A UserManagementDataType payload survives the boundary in BOTH directions:
// the encode side emits the DefaultBinary body (UserName String +
// UserConfiguration UInt32 + Description String, in the field order of the
// official 1.05 Opc.Ua.Types.bsd.xml) and the decode side reconstructs the
// typed record — so an OPC UA client reading the UserManagement object's Users
// property (OPC UA Part 18 §5.2.2) gets structured accounts, not opaque bytes.
TEST(ConversionTest, UserManagementUserExtensionObjectRoundTrips) {
  const scada::UserManagementDataType user{
      .user_name = "ivanov",
      .user_configuration = scada::UserConfiguration::kDisabled,
      .description = "Dispatcher, north"};
  const scada::ExtensionObject scada_object =
      scada::MakeUserManagementObject(user);

  const opcua::ExtensionObject opcua_object = ToOpcua(scada_object);

  // The wire encoding id is UserManagementDataType_Encoding_DefaultBinary.
  EXPECT_EQ(opcua_object.data_type_id().node_id().numeric_id(),
            scada::kUserManagementDataTypeDefaultBinaryId);

  const scada::ExtensionObject decoded = ToScada(opcua_object);
  EXPECT_EQ(decoded.data_type_id().node_id().numeric_id(),
            scada::kUserManagementDataTypeId);
  const auto decoded_user = scada::DecodeUserManagementObject(decoded);
  ASSERT_TRUE(decoded_user.has_value());
  EXPECT_EQ(*decoded_user, user);
}

// The description is the one free-text field an operator types, so it must
// survive non-ASCII content: the body encodes it as a UA String (UTF-8), and a
// byte-length mistake here would truncate or corrupt every following field.
TEST(ConversionTest, UserManagementUserCarriesNonAsciiDescription) {
  const scada::UserManagementDataType user{.user_name = "ivanov",
                                           .description = "Диспетчер, север"};

  const auto decoded = scada::DecodeUserManagementObject(
      ToScada(ToOpcua(scada::MakeUserManagementObject(user))));

  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->description, user.description);
  EXPECT_EQ(decoded->user_name, user.user_name);
}

// The UserManagement object's PasswordLength is a Range (OPC UA Part 18
// §5.2.2), so a client can only apply the server's password policy if the
// low/high pair survives the boundary.
TEST(ConversionTest, RangeExtensionObjectRoundTrips) {
  const scada::Range range{.low = 8, .high = 64};

  const opcua::ExtensionObject opcua_object =
      ToOpcua(scada::MakeRangeObject(range));
  EXPECT_EQ(opcua_object.data_type_id().node_id().numeric_id(),
            scada::kRangeDefaultBinaryId);

  const auto decoded = scada::DecodeRangeObject(ToScada(opcua_object));
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(*decoded, range);
}

TEST(ConversionTest, QualifiedName) {
  ExpectRoundTrip(scada::QualifiedName{"Temperature", 4});
  ExpectRoundTrip(scada::QualifiedName{});
}

TEST(ConversionTest, ExpandedNodeId) {
  ExpectRoundTrip(scada::ExpandedNodeId{scada::NodeId{7u, 1}});
}

TEST(ConversionTest, StatusAndCode) {
  EXPECT_EQ(ToScada(ToOpcua(scada::StatusCode::Bad_WrongNodeId)),
            scada::StatusCode::Bad_WrongNodeId);
  ExpectRoundTrip(scada::Status{scada::StatusCode::Good});
  ExpectRoundTrip(scada::Status{scada::StatusCode::Bad_WrongLoginCredentials});
  ExpectRoundTrip(scada::Status{scada::StatusCode::Bad_LicenseExpired});
}

// The boundary translates SCADA-internal status codes to the standard OPC UA
// StatusCode values that opcuapp puts on the wire (Opc.Ua.StatusCodes.csv).
TEST(ConversionTest, StatusCodeMapsToStandardOpcUaWireValue) {
  const auto wire = [](scada::StatusCode code) {
    return opcua::Status{ToOpcua(code)}.full_code();
  };
  EXPECT_EQ(wire(scada::StatusCode::Bad_NothingToDo), 0x800F0000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_TooManyOperations), 0x80100000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongNodeId),
            0x80340000u);  // NodeIdUnknown
  EXPECT_EQ(wire(scada::StatusCode::Bad_ViewIdUnknown), 0x806B0000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_TimestampsToReturnInvalid),
            0x802B0000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_NoSubscription), 0x80790000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_HistoryOperationInvalid), 0x80710000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_UserAccessDenied),
            0x801F0000u);  // BadUserAccessDenied
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongLoginCredentials),
            0x80210000u);  // BadIdentityTokenRejected
  EXPECT_EQ(wire(scada::StatusCode::Bad_NotSupported),
            0x803D0000u);  // BadNotSupported
  EXPECT_EQ(wire(scada::StatusCode::Bad_LicenseExpired),
            0x810E0000u);  // BadLicenseExpired
  EXPECT_EQ(wire(scada::StatusCode::Bad_WaitingForInitialData),
            0x80320000u);  // BadWaitingForInitialData
  // Regression: Bad_NotWritable had no map entry, so the default cast sent
  // its internal value, Bad | 53 -- which is 0x80350000, BadAttributeIdInvalid.
  EXPECT_EQ(wire(scada::StatusCode::Bad_NotWritable),
            0x803B0000u);  // BadNotWritable
  EXPECT_EQ(wire(scada::StatusCode::Bad_ResponseTooLarge),
            0x80B90000u);  // BadResponseTooLarge
  EXPECT_EQ(wire(scada::StatusCode::Bad_InvalidState),
            0x80AF0000u);  // BadInvalidState
  EXPECT_EQ(wire(scada::StatusCode::Bad_NotReadable),
            0x803A0000u);  // BadNotReadable
  EXPECT_EQ(wire(scada::StatusCode::Bad_TooManySessions),
            0x80560000u);  // BadTooManySessions
  EXPECT_EQ(wire(scada::StatusCode::Bad_TooManySubscriptions),
            0x80770000u);  // BadTooManySubscriptions
  EXPECT_EQ(wire(scada::StatusCode::Bad_TooManyPublishRequests),
            0x80780000u);  // BadTooManyPublishRequests
  EXPECT_EQ(wire(scada::StatusCode::Bad_CertificateHostNameInvalid),
            0x80160000u);  // BadCertificateHostNameInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_CertificateUriInvalid),
            0x80170000u);  // BadCertificateUriInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_CertificateUntrusted),
            0x801A0000u);  // BadCertificateUntrusted
  EXPECT_EQ(wire(scada::StatusCode::Bad_CertificateInvalid),
            0x80120000u);  // BadCertificateInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_CertificateTimeInvalid),
            0x80140000u);  // BadCertificateTimeInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_SecurityModeInsufficient),
            0x80E60000u);  // BadSecurityModeInsufficient
  EXPECT_EQ(wire(scada::StatusCode::Bad_IdentityChangeNotSupported),
            0x80C60000u);  // BadIdentityChangeNotSupported
  EXPECT_EQ(wire(scada::StatusCode::Bad_BrowseNameDuplicated),
            0x80610000u);  // BadBrowseNameDuplicated
  EXPECT_EQ(wire(scada::StatusCode::Bad_IndexRangeInvalid),
            0x80360000u);  // BadIndexRangeInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_IndexRangeNoData),
            0x80370000u);  // BadIndexRangeNoData
  EXPECT_EQ(wire(scada::StatusCode::Bad_IndexRangeDataMismatch),
            0x80EA0000u);  // BadIndexRangeDataMismatch
  EXPECT_EQ(wire(scada::StatusCode::Bad_FilterNotAllowed),
            0x80450000u);  // BadFilterNotAllowed
  EXPECT_EQ(wire(scada::StatusCode::Bad_DeadbandFilterInvalid),
            0x808E0000u);  // BadDeadbandFilterInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_WriteNotSupported),
            0x80730000u);  // BadWriteNotSupported
  EXPECT_EQ(wire(scada::StatusCode::Bad_Disconnected),
            0x80310000u);  // BadNoCommunication
  EXPECT_EQ(wire(scada::StatusCode::Bad_SessionForcedLogoff),
            0x80260000u);  // BadSessionClosed
  EXPECT_EQ(wire(scada::StatusCode::Bad_DuplicateNodeId),
            0x805E0000u);  // BadNodeIdExists
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongParentId),
            0x805B0000u);  // BadParentNodeIdInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongTypeId),
            0x80630000u);  // BadTypeDefinitionInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongNodeClass),
            0x805F0000u);  // BadNodeClassInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongReferenceId),
            0x804C0000u);  // BadReferenceTypeIdInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_WrongTargetId),
            0x80650000u);  // BadTargetNodeIdInvalid
  EXPECT_EQ(wire(scada::StatusCode::Bad_CantParseString),
            0x80740000u);  // BadTypeMismatch
  // Both core codes for "the Server will not store this value" go out as the
  // one standard code — OPC UA Part 4 §7.38.2 Bad_OutOfRange.
  EXPECT_EQ(wire(scada::StatusCode::Bad_TooLongString),
            0x803C0000u);  // BadOutOfRange
  EXPECT_EQ(wire(scada::StatusCode::Bad_OutOfRange),
            0x803C0000u);  // BadOutOfRange
  EXPECT_EQ(wire(scada::StatusCode::Bad_UnsupportedProtocolVersion),
            0x80BE0000u);  // BadProtocolVersionUnsupported
  // Good is unchanged.
  EXPECT_EQ(wire(scada::StatusCode::Good), 0x00000000u);
}

// Neither encoding carries the qualifier, so an offline value arrives with the
// quality in its status alone.
TEST(ConversionTest, DataValueQualityIsRestoredFromTheStatus) {
  opcua::DataValue received;
  received.value = opcua::Variant{1.5};
  received.status_code = opcua::StatusCode::Uncertain_Disconnected;
  EXPECT_EQ(ToScada(received).qualifier,
            scada::Qualifier{scada::Qualifier::OFFLINE});

  received.status_code = opcua::StatusCode::Uncertain_NotUpdated;
  EXPECT_EQ(ToScada(received).qualifier,
            scada::Qualifier{scada::Qualifier::STALE});

  received.status_code = opcua::StatusCode::Good;
  EXPECT_EQ(ToScada(received).qualifier, scada::Qualifier{});
}

// The codes `Qualifier::ToStatus()` produces now reach standard OPC UA clients
// as the DataValue StatusCode, so their wire values are pinned here.
//
// Good_Manual goes out as the standard GoodLocalOverride (OPC UA Part 8 §7.3
// Data Access status codes,
// https://reference.opcfoundation.org/Core/Part8/v105/docs/7.3). None of the
// other SCADA quality subcodes is defined by the standard (verified against
// `opcua/ua/ua_status_codes.h`, generated from the OPC Foundation table): a
// conforming client therefore falls back to the severity bits rather
// than misreading them as an unrelated standard code — the same rule the Bad
// codes follow via the 0x2000+ vendor range. Severity is the load-bearing part
// and is asserted explicitly.
TEST(ConversionTest, QualityProjectionWireValues) {
  const auto wire = [](scada::StatusCode code) {
    return opcua::Status{ToOpcua(code)}.full_code();
  };
  const auto severity = [](scada::StatusCode code) {
    return static_cast<int>(opcua::GetSeverity(ToOpcua(code)));
  };
  constexpr int kGood = static_cast<int>(opcua::StatusSeverity::Good);
  constexpr int kUncertain = static_cast<int>(opcua::StatusSeverity::Uncertain);
  constexpr int kBad = static_cast<int>(opcua::StatusSeverity::Bad);

  EXPECT_EQ(wire(scada::StatusCode::Uncertain_DeviceFlag), 0x40010000u);
  EXPECT_EQ(severity(scada::StatusCode::Uncertain_DeviceFlag), kUncertain);
  EXPECT_EQ(wire(scada::StatusCode::Uncertain_Misconfigured), 0x40020000u);
  EXPECT_EQ(severity(scada::StatusCode::Uncertain_Misconfigured), kUncertain);
  EXPECT_EQ(wire(scada::StatusCode::Uncertain_Disconnected), 0x40030000u);
  EXPECT_EQ(severity(scada::StatusCode::Uncertain_Disconnected), kUncertain);
  EXPECT_EQ(wire(scada::StatusCode::Uncertain_NotUpdated), 0x40040000u);
  EXPECT_EQ(severity(scada::StatusCode::Uncertain_NotUpdated), kUncertain);

  EXPECT_EQ(wire(scada::StatusCode::Good_Sporadic), 0x00020000u);
  EXPECT_EQ(severity(scada::StatusCode::Good_Sporadic), kGood);
  EXPECT_EQ(wire(scada::StatusCode::Good_Backup), 0x00030000u);
  EXPECT_EQ(severity(scada::StatusCode::Good_Backup), kGood);
  EXPECT_EQ(wire(scada::StatusCode::Good_Manual), 0x00960000u);
  EXPECT_EQ(severity(scada::StatusCode::Good_Manual), kGood);
  EXPECT_EQ(wire(scada::StatusCode::Good_Simulated), 0x00050000u);
  EXPECT_EQ(severity(scada::StatusCode::Good_Simulated), kGood);

  // The three Bad quality codes are standard ones (Part 8 §7.3.2), so a
  // third-party client can name them too.
  EXPECT_EQ(wire(scada::StatusCode::Bad_ConfigurationError), 0x80890000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_DeviceFailure), 0x808B0000u);
  EXPECT_EQ(wire(scada::StatusCode::Bad_OutOfService), 0x808D0000u);

  // A FAILED qualifier projects onto plain Bad, which IS the standard `Bad`.
  EXPECT_EQ(wire(scada::StatusCode::Bad), 0x80000000u);
  EXPECT_EQ(severity(scada::StatusCode::Bad), kBad);
}

// Every core status code must survive the OPC UA wire crossing losslessly
// (tier-to-tier links carry device and quality codes through opcuapp), and no
// Bad code may leak a core-internal value that collides with an unrelated
// standard code: whatever goes on the wire is either the matching standard
// code or a vendor-extension SubCode (>= 0x2000) that the standard leaves
// undefined.
TEST(ConversionTest, AllStatusCodesRoundTripAndAvoidStandardCollisions) {
  using scada::StatusCode;
  // Built from the conversion tables rather than listed here: ToOpcua refuses
  // to compile unless those tables name every core code, so this is every
  // core code that round-trips (the one-way MAP_TO_WIRE codes are below).
  constexpr StatusCode kAllCodes[] = {
#define SAME(name) StatusCode::name,
      SCADA_OPCUA_STATUS_CODE_SAME(SAME)
#undef SAME
#define MAP(scada_name, opcua_name) StatusCode::scada_name,
          SCADA_OPCUA_STATUS_CODE_MAP(MAP)
#undef MAP
  };
  // Core codes that deliberately collapse onto a wire code another core code
  // owns (SCADA_OPCUA_STATUS_CODE_MAP_TO_WIRE). They cannot round-trip — that
  // is the point of the second table — so what is asserted is the half that
  // matters for conformance: they reach the wire as the standard code rather
  // than leaking their internal enumerator value through the default cast.
  EXPECT_EQ(ToOpcua(StatusCode::Bad_TooLongString),
            opcua::StatusCode::Bad_OutOfRange);
  EXPECT_EQ(ToScada(opcua::StatusCode::Bad_OutOfRange),
            StatusCode::Bad_OutOfRange);

  for (const auto code : kAllCodes) {
    EXPECT_EQ(ToScada(ToOpcua(code)), code) << ToString(code);
    // Severity must survive the mapping.
    EXPECT_EQ(static_cast<int>(scada::GetSeverity(code)),
              static_cast<int>(opcua::GetSeverity(ToOpcua(code))))
        << ToString(code);
  }
  // The core-internal sequential values (SubCode < 0x100 in the Bad range but
  // not equal to a deliberate standard mapping) must never appear on the wire
  // for codes the bridge knows: the wire SubCode is either a standard value
  // (< 0x2000, asserted per-code above and in
  // StatusCodeMapsToStandardOpcUaWireValue) or in the vendor-extension range.
  for (const auto code :
       {StatusCode::Bad_UserIsAlreadyLoggedOn, StatusCode::Bad_WrongDeviceId,
        StatusCode::Bad_CantDeleteOwnUser, StatusCode::Bad_WrongPropertyId,
        StatusCode::Bad_Iec60870UnknownType, StatusCode::Bad_Iec60870UnknownCot,
        StatusCode::Bad_Iec60870UnknownDevice,
        StatusCode::Bad_Iec60870UnknownAddress,
        StatusCode::Bad_Iec60870UnknownError, StatusCode::Bad_Iec61850Error}) {
    const unsigned sub_code =
        (opcua::Status{ToOpcua(code)}.full_code() >> 16) & 0x3FFF;
    EXPECT_GE(sub_code, 0x2000u) << ToString(code);
  }
}

// A standard wire code opcuapp does not name must never come back as an
// unrelated core code. open62541 answers a request with a null RequestHeader
// timestamp with BadInvalidTimestamp (0x80230000), whose SubCode is core's
// Bad_BrowseNameInvalid (Bad | 35); the client reported that until 2026-11-15
// (backlog 1052).
TEST(ConversionTest, UnnamedWireCodeCollidingWithACoreCodeKeepsOnlySeverity) {
  const auto bad_invalid_timestamp = static_cast<opcua::StatusCode>(0x8023);
  ASSERT_TRUE(IsNamedScadaStatusCode(
      static_cast<scada::StatusCode>(bad_invalid_timestamp)))
      << "the fixture no longer collides; pick another unnamed wire code";
  EXPECT_EQ(ToScada(bad_invalid_timestamp), scada::StatusCode::Bad);
  EXPECT_EQ(ToScada(opcua::Status::FromFullCode(0x80230000u)).code(),
            scada::StatusCode::Bad);
}

// A wire code that names nothing on either side still crosses unchanged, both
// ways, which is what lets the proxy forward a downstream's code it does not
// know.
TEST(ConversionTest, UnnamedWireCodeWithNoCoreTwinPassesThrough) {
  const auto unnamed = static_cast<opcua::StatusCode>(0x80FF);
  ASSERT_FALSE(IsNamedScadaStatusCode(static_cast<scada::StatusCode>(unnamed)));
  EXPECT_EQ(ToOpcua(ToScada(unnamed)), unnamed);
}

TEST(ConversionTest, Time) {
  const auto scada_time = base::DecodeWireTime(123456789);
  EXPECT_EQ(ToOpcua(scada_time).ToInternalValue(), 1234567890);
  ExpectRoundTrip(scada_time);
  ExpectRoundTrip(scada::Time{});
  ExpectRoundTrip(scada::kMinTime);
  ExpectRoundTrip(scada::kMaxTime);
}

TEST(ConversionTest, Duration) {
  const auto scada_duration = std::chrono::microseconds(1250);
  EXPECT_DOUBLE_EQ(ToOpcua(scada_duration).ToInternalValue(), 1.25);
  ExpectRoundTrip(scada_duration);
  ExpectRoundTrip(scada::Duration::min());
  ExpectRoundTrip(scada::Duration::max());
}

TEST(ConversionTest, VariantScalars) {
  ExpectRoundTrip(scada::Variant{true});
  ExpectRoundTrip(scada::Variant{scada::Int32{-7}});
  ExpectRoundTrip(scada::Variant{scada::UInt64{99}});
  ExpectRoundTrip(scada::Variant{scada::Double{3.5}});
  ExpectRoundTrip(scada::Variant{scada::String{"hello"}});
  ExpectRoundTrip(scada::Variant{scada::NodeId{55u, 2}});
  ExpectRoundTrip(scada::Variant{scada::QualifiedName{"q", 1}});
  ExpectRoundTrip(scada::Variant{});
}

TEST(ConversionTest, VariantArrays) {
  ExpectRoundTrip(scada::Variant{std::vector<scada::Int32>{1, 2, 3}});
  ExpectRoundTrip(scada::Variant{std::vector<scada::String>{"a", "b"}});
  ExpectRoundTrip(scada::Variant{
      std::vector<scada::NodeId>{scada::NodeId{1u}, scada::NodeId{2u}}});
}

TEST(ConversionTest, ReadValueId) {
  ExpectRoundTrip(
      scada::ReadValueId{.node_id = scada::NodeId{9u, 1},
                         .attribute_id = scada::AttributeId::DisplayName});
}

TEST(ConversionTest, BrowseDescriptionAndResult) {
  ExpectRoundTrip(
      scada::BrowseDescription{.node_id = scada::NodeId{84u},
                               .direction = scada::BrowseDirection::Forward,
                               .reference_type_id = scada::NodeId{33u},
                               .include_subtypes = true});

  scada::BrowseResult br;
  br.status_code = scada::StatusCode::Good;
  br.references.push_back(
      scada::ReferenceDescription{.reference_type_id = scada::NodeId{35u},
                                  .forward = true,
                                  .node_id = scada::NodeId{2253u},
                                  .node_class = scada::NodeClass::Object});
  ExpectRoundTrip(br);
}

TEST(ConversionTest, DataValue) {
  scada::DataValue dv;
  dv.value = scada::Variant{scada::Double{42.0}};
  dv.status_code = scada::StatusCode::Good;
  dv.source_timestamp = base::DecodeWireTime(1000);
  dv.server_timestamp = base::DecodeWireTime(2000);
  ExpectRoundTrip(dv);
}

// OPC UA carries no Qualifier, so a value that crossed it has its quality only
// in the StatusCode. It comes back as the flag, at Good status: a Bad status in
// core ends the monitored item (`monitored_item::state::handle_status`), and a
// device link that drops must not (backlog 1138).
TEST(ConversionTest, DataValueQualityComesBackAsItsFlag) {
  for (const unsigned flag :
       {scada::Qualifier::BAD, scada::Qualifier::OFFLINE,
        scada::Qualifier::MISCONFIGURED, scada::Qualifier::STALE,
        scada::Qualifier::MANUAL, scada::Qualifier::BACKUP,
        scada::Qualifier::SIMULATED}) {
    scada::DataValue sent{scada::Variant{42}, scada::Qualifier{flag},
                          base::DecodeWireTime(1000),
                          base::DecodeWireTime(2000)};
    sent.status_code = scada::ReportedStatusCode(sent);
    opcua::DataValue wire = ToOpcua(sent);
    wire.qualifier = {};

    const scada::DataValue received = ToScada(wire);
    EXPECT_EQ(received.value, scada::Variant{42});
    EXPECT_EQ(received.status_code, scada::StatusCode::Good);
    EXPECT_EQ(received.qualifier, scada::Qualifier{flag});
    // The next hop publishes the same code.
    EXPECT_EQ(ToOpcua(scada::ReportedStatusCode(received)), wire.status_code);
  }
}

// With no value there is no quality to state: the status is the answer.
TEST(ConversionTest, DataValueWithoutAValueKeepsItsStatus) {
  opcua::DataValue wire;
  wire.status_code = opcua::StatusCode::Bad_OutOfService;
  const scada::DataValue received = ToScada(wire);
  EXPECT_EQ(received.status_code, scada::StatusCode::Bad_OutOfService);
  EXPECT_EQ(received.qualifier, scada::Qualifier{});
}

// The wire MonitoringFilter has no typed event/aggregate slot, so the bridge
// serializes core event/aggregate filters to a self-describing json blob and
// back. These round-trips guard that path (the typed filter must survive).
TEST(ConversionTest, MonitoringFilterEventRoundTrip) {
  scada::EventFilter ef;
  ef.types = scada::EventFilter::ACKED | scada::EventFilter::UNACKED;
  ef.of_type = {scada::NodeId{2041u},
                scada::NodeId{scada::String{"AlarmType"}, 1}};
  ef.child_of = {scada::NodeId{85u}};
  scada::MonitoringParameters params;
  params.filter = ef;

  const scada::MonitoringFilter round = ToScada(ToOpcua(params)).filter;
  ASSERT_TRUE(std::holds_alternative<scada::EventFilter>(round));
  EXPECT_EQ(std::get<scada::EventFilter>(round), ef);
}

TEST(ConversionTest, MonitoringFilterAggregateRoundTrip) {
  scada::AggregateFilter af;
  af.start_time = base::DecodeWireTime(123456789);
  af.interval = std::chrono::milliseconds(500);
  af.aggregate_type = scada::NodeId{2342u};
  scada::MonitoringParameters params;
  params.filter = af;

  const scada::MonitoringFilter round = ToScada(ToOpcua(params)).filter;
  ASSERT_TRUE(std::holds_alternative<scada::AggregateFilter>(round));
  EXPECT_EQ(std::get<scada::AggregateFilter>(round), af);
}

// A monitored item's initial status report carries no event. It must stay
// distinguishable from a real event across the wire: reassembling it into a
// default-constructed event yields event_id 0, which is not a legal event
// (OPC UA Part 5 §6.4.2 BaseEventType requires a non-null EventId,
// https://reference.opcfoundation.org/Core/Part5/v105/docs/6.4.2) and which
// the aggregating proxy used to relay onward until its gRPC projection
// panicked.
TEST(ConversionTest, EventFieldListAllNullFieldsCarriesNoEvent) {
  opcua::EventFieldList list;
  list.client_handle = 7;
  list.event_fields.resize(opcua::DefaultEventFieldPaths().size());

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});

  const auto* event = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(event->client_handle, 7u);
  EXPECT_FALSE(event->event.has_value());
}

TEST(ConversionTest, EventFieldListEmptyCarriesNoEvent) {
  opcua::EventFieldList list;
  list.client_handle = 7;

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});

  const auto* event = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(event, nullptr);
  EXPECT_FALSE(event->event.has_value());
}

// The guard above must not cost fidelity for a real event: the default
// full-fidelity projection still reassembles with its identity intact.
TEST(ConversionTest, EventFieldListDefaultProjectionKeepsEventId) {
  opcua::Event source;
  source.event_id = 0x0123456789abcdefull;
  source.event_type_id = opcua::NodeId{opcua::id::SystemEventType};
  source.time = opcua::DateTime::Now();
  source.receive_time = source.time;
  source.severity = 500;
  source.message = opcua::LocalizedText{u"pump tripped"};

  opcua::EventFieldList list;
  list.client_handle = 9;
  list.event_fields = opcua::ProjectEventFields(opcua::DefaultEventFieldPaths(),
                                                std::any{source});

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});

  const auto* notified = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(notified, nullptr);
  const auto* event = std::any_cast<scada::Event>(&notified->event);
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(event->event_id, source.event_id);
  EXPECT_EQ(event->severity, source.severity);
}

// Our server's limit Condition crosses the live notification path with its
// ConditionId and ActiveState intact, decoded by count from the named list the
// client asked for (backlog 1117).
TEST(ConversionTest, ScadaConditionNotificationKeepsItsState) {
  opcua::Event source;
  source.event_id = 0x0123456789abcdefull;
  source.event_type_id = opcua::NodeId{opcua::id::SystemEventType};
  source.time = opcua::DateTime::Now();
  source.receive_time = source.time;
  source.severity = 800;
  source.source_node_id = opcua::NodeId{7, 1};
  source.condition_id = source.source_node_id;
  source.active = true;

  opcua::EventFieldList list;
  list.client_handle = 9;
  list.event_fields = opcua::ProjectEventFields(
      opcua::ScadaConditionEventFieldPaths(), std::any{source});

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});

  const auto* notified = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(notified, nullptr);
  const auto* event = std::any_cast<scada::Event>(&notified->event);
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(event->condition_id, (scada::NodeId{7, 1}));
  EXPECT_TRUE(event->active);
  EXPECT_TRUE(scada::IsRetained(*event));
}

// A third-party server is asked for named fields; the field selection must
// survive the bridge both ways (backlog 1055).
TEST(ConversionTest, MonitoringFilterEventFieldsRoundTrip) {
  for (const auto fields : {scada::EventFilter::Fields::kStandard,
                            scada::EventFilter::Fields::kStandardWithConditions,
                            scada::EventFilter::Fields::kScadaWithConditions}) {
    scada::MonitoringParameters params;
    params.filter = scada::EventFilter{.fields = fields};
    const scada::MonitoringFilter round = ToScada(ToOpcua(params)).filter;
    ASSERT_TRUE(std::holds_alternative<scada::EventFilter>(round));
    EXPECT_EQ(std::get<scada::EventFilter>(round).fields, fields);
  }
}

// What reaches opcuapp is the explicit standard list, not the SCADA default
// opcuapp substitutes for a filter that names nothing.
TEST(ConversionTest, ForeignEventFilterNamesOnlyStandardFields) {
  scada::MonitoringParameters params;
  params.filter = scada::EventFilter{
      .fields = scada::EventFilter::Fields::kStandardWithConditions};
  const opcua::MonitoringParameters wire = ToOpcua(params);
  ASSERT_TRUE(wire.filter.has_value());
  const auto* json = std::get_if<boost::json::value>(&*wire.filter);
  ASSERT_NE(json, nullptr);
  EXPECT_EQ(opcua::ParseEventFilterFieldPaths(*json),
            opcua::ConditionEventFieldPaths());

  params.filter = scada::EventFilter{};
  const opcua::MonitoringParameters ours = ToOpcua(params);
  const auto* ours_json = std::get_if<boost::json::value>(&*ours.filter);
  ASSERT_NE(ours_json, nullptr);
  EXPECT_FALSE(ours_json->as_object().contains("Body"));
}

// open62541's events, as the Condition list brings them: a 16-byte EventId
// and, from a Condition-capable server, a ConditionId and AckedState/Id. The
// event used to be dropped as a phantom because its EventId was not 8 bytes.
TEST(ConversionTest, ForeignConditionNotificationKeepsItsIdentity) {
  const auto& paths = opcua::ConditionEventFieldPaths();
  const opcua::ByteString foreign_id(16, '\x5a');
  opcua::EventFieldList list;
  list.client_handle = 3;
  list.event_fields.resize(paths.size());
  list.event_fields[0] = opcua::Variant{foreign_id};
  list.event_fields[1] = opcua::Variant{opcua::NodeId{2001, 2}};
  list.event_fields[6] = opcua::Variant{opcua::LocalizedText{u"Overheat"}};
  list.event_fields[7] = opcua::Variant{static_cast<opcua::UInt16>(700)};
  list.event_fields[8] =
      opcua::Variant{opcua::NodeId{opcua::String{"Plant.HighTemperature"}, 2}};
  list.event_fields[9] = opcua::Variant{false};

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});

  const auto* notified = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(notified, nullptr);
  const auto* event = std::any_cast<scada::Event>(&notified->event);
  ASSERT_NE(event, nullptr) << "the foreign event was dropped";
  EXPECT_NE(event->event_id, 0u);
  EXPECT_EQ(event->foreign_event_id, scada::ByteString(16, '\x5a'));
  EXPECT_EQ(event->condition_id,
            (scada::NodeId{scada::String{"Plant.HighTemperature"}, 2}));
  EXPECT_FALSE(event->acked);
  EXPECT_EQ(event->severity, 700u);
}

// An event item names a queue unless its caller did: for an event item a
// queueSize of 1 means only the server's minimum (OPC UA Part 4 §7.21), and of
// two events in one publishing interval a server then keeps one. A data item
// keeps 1.
TEST(ConversionTest, AnEventItemAsksForAQueue) {
  scada::MonitoringParameters events;
  events.filter = scada::EventFilter{};
  EXPECT_GT(ToOpcua(events).queue_size, 1u);

  events.queue_size = 5;
  EXPECT_EQ(ToOpcua(events).queue_size, 5u);

  EXPECT_EQ(ToOpcua(scada::MonitoringParameters{}).queue_size, 1u);
}

// The alarm list asks a third-party server for ActiveState/Id too, and its
// notification is told apart by length (backlog 1055).
TEST(ConversionTest, ForeignAlarmNotificationKeepsItsActiveState) {
  scada::MonitoringParameters params;
  params.filter = scada::EventFilter{
      .fields = scada::EventFilter::Fields::kStandardWithAlarms};
  const opcua::MonitoringParameters wire = ToOpcua(params);
  ASSERT_TRUE(wire.filter.has_value());
  const auto* json = std::get_if<boost::json::value>(&*wire.filter);
  ASSERT_NE(json, nullptr);
  EXPECT_EQ(opcua::ParseEventFilterFieldPaths(*json),
            opcua::AlarmEventFieldPaths());

  const auto& paths = opcua::AlarmEventFieldPaths();
  opcua::EventFieldList list;
  list.client_handle = 3;
  list.event_fields.resize(paths.size());
  list.event_fields[0] = opcua::Variant{opcua::ByteString(16, '\x5a')};
  list.event_fields[1] = opcua::Variant{opcua::NodeId{2001, 2}};
  list.event_fields[8] =
      opcua::Variant{opcua::NodeId{opcua::String{"Plant.HighTemperature"}, 2}};
  list.event_fields[9] = opcua::Variant{true};
  list.event_fields[10] = opcua::Variant{true};

  const scada::MonitoredItemNotification notification =
      ToScada(opcua::ItemNotification{list});
  const auto* notified = std::get_if<scada::EventNotification>(&notification);
  ASSERT_NE(notified, nullptr);
  const auto* event = std::any_cast<scada::Event>(&notified->event);
  ASSERT_NE(event, nullptr);
  EXPECT_TRUE(event->acked);
  EXPECT_TRUE(event->active);
}

// --- Locale negotiation across the bridge ---------------------------------
//
// The two ServiceContexts and the two SessionConnectParams are separate types
// with hand-written converters, so a field added to one side reaches the other
// only because somebody wrote a line. These pin the locale line in all four
// directions. OPC UA Part 4 §5.4 Locale Negotiation,
// https://reference.opcfoundation.org/Core/Part4/v105/docs/5.4

TEST(ServiceContextConversionTest, LocaleIdsReachTheOpcuaContext) {
  const scada::ServiceContext source =
      scada::ServiceContext{}.with_locale_ids({"en-GB", "en"});
  EXPECT_EQ((std::vector<std::string>{"en-GB", "en"}),
            ToOpcua(source).locale_ids());
}

TEST(ServiceContextConversionTest, LocaleIdsReachTheScadaContext) {
  const opcua::ServiceContext source =
      opcua::ServiceContext{}.with_locale_ids({"ru"});
  EXPECT_EQ((std::vector<std::string>{"ru"}), ToScada(source).locale_ids());
}

TEST(ServiceContextConversionTest, TheConfigurationIsTheSessionsScope) {
  const scada::ServiceContext source =
      scada::ServiceContext{}.with_configuration("a");
  EXPECT_EQ(ToOpcua(source).session_scope(), "a");
  EXPECT_EQ(ToScada(ToOpcua(source)).configuration(), "a");
  EXPECT_EQ(
      ToOpcua(scada::AuthenticationResult{.configuration = "a"}).session_scope,
      "a");
  EXPECT_EQ(
      ToScada(opcua::AuthenticationResult{.session_scope = "a"}).configuration,
      "a");
}

// What an assistant's session may not do is known by this alone.
TEST(ServiceContextConversionTest, AnAssistantsKeyIsTheSessionsScope) {
  const scada::ServiceContext source =
      scada::ServiceContext{}.with_assistant_key("k1");
  const scada::ServiceContext received = ToScada(ToOpcua(source));
  EXPECT_EQ(received.assistant_key(), "k1");
  EXPECT_EQ(received.configuration(), "");

  const scada::AuthenticationResult signed_in =
      ToScada(ToOpcua(scada::AuthenticationResult{.assistant_key = "k1"}));
  EXPECT_EQ(signed_in.assistant_key, "k1");
  EXPECT_EQ(signed_in.configuration, "");
  // Apart from the sessions of the key's user, and from those in a
  // configuration.
  EXPECT_NE(ToOpcua(source).session_scope(), "");
  EXPECT_NE(ToSessionScope("k1", ""), ToSessionScope("", "k1"));
  EXPECT_EQ(ToScada(ToOpcua(scada::ServiceContext{}.with_configuration("a")))
                .assistant_key(),
            "");
}

TEST(ServiceContextConversionTest, LocaleIdsRoundTripBothWays) {
  const std::vector<std::string> locales{"en", "ru", "de"};
  EXPECT_EQ(locales,
            ToScada(ToOpcua(scada::ServiceContext{}.with_locale_ids(locales)))
                .locale_ids());
}

TEST(ServiceContextConversionTest, AnEmptyLocaleListStaysEmpty) {
  // Empty means "any locale you have" (§5.4); the bridge must not invent one.
  EXPECT_TRUE(ToOpcua(scada::ServiceContext{}).locale_ids().empty());
  EXPECT_TRUE(ToScada(opcua::ServiceContext{}).locale_ids().empty());
}

TEST(SessionConnectParamsConversionTest, LocaleIdsRoundTrip) {
  // The client half: what a tier asks its upstream for. The tier links ask
  // for "mul" so they can resolve per client session themselves.
  scada::SessionConnectParams source;
  source.locale_ids = {"mul"};
  EXPECT_EQ((std::vector<std::string>{"mul"}), ToOpcua(source).locale_ids);
  EXPECT_EQ((std::vector<std::string>{"mul"}),
            ToScada(ToOpcua(source)).locale_ids);
}

// scada::Variant has no DateTime array; a peer's one degrades to null. The
// scalar get<> it used to call on the array threw in the request path.
TEST(VariantConversionTest, ADateTimeArrayFromAPeerBecomesNull) {
  const opcua::Variant array{
      std::vector<opcua::DateTime>{opcua::DateTime::Now()}};
  EXPECT_TRUE(ToScada(array).is_null());
}

// With the bridge's encoder installed, equal payloads compare equal, which is
// what makes a re-read RolePermissions array equal to the last one.
TEST(ExtensionObjectEncoderTest, EqualRolePermissionsCompareEqual) {
  InstallExtensionObjectEncoder();
  const auto make = [](scada::Permission permissions) {
    return scada::ExtensionObject{
        scada::ExpandedNodeId{scada::NodeId{96u, 0}},
        std::any{scada::RolePermissionType{.role_id = scada::NodeId{15680u, 0},
                                           .permissions = permissions}}};
  };
  const scada::Variant a{
      std::vector<scada::ExtensionObject>{make(scada::Permission::kRead)}};
  const scada::Variant same{
      std::vector<scada::ExtensionObject>{make(scada::Permission::kRead)}};
  const scada::Variant different{
      std::vector<scada::ExtensionObject>{make(scada::Permission::kWrite)}};
  EXPECT_EQ(a, same);
  EXPECT_NE(a, different);
  scada::SetExtensionObjectEncoder(nullptr);
}

// A payload the generated codec does not carry has no body.
TEST(ExtensionObjectEncoderTest, AnUnknownPayloadHasNoBody) {
  struct Unknown {};
  EXPECT_FALSE(EncodeExtensionObjectBody(
                   scada::ExtensionObject{
                       scada::ExpandedNodeId{scada::NodeId{1u, 2}}, Unknown{}})
                   .has_value());
}

}  // namespace
}  // namespace scada::opcua_bridge
