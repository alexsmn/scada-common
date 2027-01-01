// Regression guard for the model's frozen identifiers.
//
// The numeric node ids and the namespace short names are persisted in user
// configuration databases (config tables are keyed by these ids and named after
// the namespace short names). They must therefore never change: a
// `symbolicName` in a nodeset may rename the C++ handle, but the underlying id
// is frozen. This test pins those values so an accidental renumbering (e.g.
// editing a nodeset id or reordering the namespace manifest) fails the build
// instead of silently breaking every existing database.
//
// When you intentionally ADD a node, add its constant here too; you should
// never need to CHANGE an existing expectation.

#include "model/config_tables.h"
#include "model/data_items_node_ids.h"
#include "model/devices_node_ids.h"
#include "model/filesystem_node_ids.h"
#include "model/history_node_ids.h"
#include "model/namespaces.h"
#include "model/opc_node_ids.h"
#include "model/scada_node_ids.h"
#include "model/security_node_ids.h"
#include "model/security_node_ids_util.h"

#include <string_view>

#include <gtest/gtest.h>

namespace scada {
namespace {

// The namespace short names double as configuration-DB table names and must
// stay byte-for-byte identical in this exact index order.
TEST(ModelFrozenIds, NamespaceShortNames) {
  static constexpr std::string_view kExpected[] = {"NS0",
                                                   "TS",
                                                   "TIT",
                                                   "MODBUS_DEVICES",
                                                   "GROUP",
                                                   "USER",
                                                   "HISTORICAL_DB",
                                                   "SCADA",
                                                   "HISTORY",
                                                   "SIM_ITEM",
                                                   "IEC_LINK",
                                                   "IEC_DEV",
                                                   "MODBUS_PORTS",
                                                   "DEVICES",
                                                   "TS_PARAMS",
                                                   "SERVER_PARAMS",
                                                   "IEC_TRANSMIT",
                                                   "IEC61850_DEV",
                                                   "IEC61850_RCB",
                                                   "FILESYSTEM",
                                                   "DATA_ITEMS",
                                                   "SECURITY",
                                                   "IEC61850_SERVER",
                                                   "ALIAS",
                                                   "FILESYSTEM_FILE",
                                                   "OPC",
                                                   "MODBUS_TRANSMIT",
                                                   "IEC61850_TRANSMIT",
                                                   "VIDICON",
                                                   "VIDICON_FILE",
                                                   "ROLE",
                                                   "ROLE_IDENTITY",
                                                   "CONFIGURATION",
                                                   "HISTORICAL_CONFIG",
                                                   "USER_EXTENSION",
                                                   "GDS",
                                                   "REPORT",
                                                   "OBJECT_TEMPLATE",
                                                   "TEMPLATE_TAG",
                                                   "SHORT_NAME",
                                                   "ANALOG_FORMAT"};
  ASSERT_EQ(std::size(kExpected), NamespaceIndexes::END);
  for (NamespaceIndex i = 0; i != NamespaceIndexes::END; ++i)
    EXPECT_EQ(GetNamespaceName(i), kExpected[i]) << "namespace index " << i;
}

// Namespace indices are also persisted (they are the numeric namespace of
// stored NodeIds). Pin the ones exposed as C++ constants.
TEST(ModelFrozenIds, NamespaceIndices) {
  EXPECT_EQ(NamespaceIndexes::NS0, 0);
  EXPECT_EQ(NamespaceIndexes::USER, 5);
  EXPECT_EQ(NamespaceIndexes::HISTORICAL_DB, 6);
  EXPECT_EQ(NamespaceIndexes::SCADA, 7);
  EXPECT_EQ(NamespaceIndexes::IEC60870_LINK, 10);
  EXPECT_EQ(NamespaceIndexes::OPC, 25);
  EXPECT_EQ(NamespaceIndexes::ROLE, 30);
  EXPECT_EQ(NamespaceIndexes::CONFIGURATION, 32);
  EXPECT_EQ(NamespaceIndexes::HISTORICAL_CONFIG, 33);
  EXPECT_EQ(NamespaceIndexes::USER_EXTENSION, 34);
  // The OPC Foundation's GDS namespace, served by scada-config's
  // CertificateManager (docs/server/inter-tier-opcua-security.md).
  EXPECT_EQ(NamespaceIndexes::GDS, 35);
  EXPECT_EQ(NamespaceIndexes::REPORT, 36);
  EXPECT_EQ(NamespaceIndexes::OBJECT_TEMPLATE, 37);
  EXPECT_EQ(NamespaceIndexes::TEMPLATE_TAG, 38);
  EXPECT_EQ(NamespaceIndexes::SHORT_NAME, 39);
  EXPECT_EQ(NamespaceIndexes::ANALOG_FORMAT, 40);
  EXPECT_EQ(NamespaceIndexes::END, 41);
}

// Representative node-id values spanning every domain. These are stored in
// configuration databases and must not move.
TEST(ModelFrozenIds, NodeIdValues) {
  // scada:: core type system.
  EXPECT_EQ(id::PropertyCategories.numeric_id(), 310u);
  EXPECT_EQ(id::MetricType.numeric_id(), 336u);
  EXPECT_EQ(id::NextId.numeric_id(), 352u);

  // devices::
  EXPECT_EQ(devices::id::DeviceType.numeric_id(), 115u);
  EXPECT_EQ(devices::id::LinkType.numeric_id(), 116u);
  EXPECT_EQ(devices::id::DeviceType_Online.numeric_id(), 248u);
  EXPECT_EQ(devices::id::LinkType_Transport.numeric_id(), 142u);
  // Which computer serves a link (docs/server/partitioned-protocol-tiers.md).
  EXPECT_EQ(devices::id::LinkType_Computer.numeric_id(), 15154u);
  EXPECT_EQ(devices::id::Iec61850DeviceType_Computer.numeric_id(), 15155u);
  EXPECT_EQ(devices::id::ModbusDeviceType.numeric_id(), 118u);
  // How a MODBUS retransmission rule lays its value out in registers.
  EXPECT_EQ(devices::id::ModbusTransmissionItemType_Format.numeric_id(),
            15156u);
  EXPECT_EQ(devices::id::Iec60870DeviceType.numeric_id(), 331u);
  // The optional alarms: a stored property (a column of every device table)
  // and the event type it raises.
  EXPECT_EQ(devices::id::DeviceType_CommunicationAlarm.numeric_id(), 15189u);
  EXPECT_EQ(devices::id::DeviceAlarmEventType.numeric_id(), 15190u);
  EXPECT_EQ(devices::id::DeviceType_Interrogate.numeric_id(),
            133u);  // runtime method
  EXPECT_EQ(devices::id::TransmissionItemType_Address.numeric_id(), 225u);
  // Frame-capture arming (docs/ux/shell.md §2.8). Runtime-writable, so unlike
  // DeviceType_Disabled it is a component (i=62) rather than a config
  // property. 352 was skipped: the stale NextId marker in extra_node_ids.csv
  // still holds it.
  EXPECT_EQ(devices::id::DeviceType_FrameCapture.numeric_id(), 374u);
  // Device frame trace (docs/ux/shell.md §2.8). DeviceFrameEventType subtypes
  // DeviceWatchEventType, so an existing device-watch subscription receives
  // frames without changing its filter.
  EXPECT_EQ(devices::id::DeviceWatchEventType.numeric_id(), 15132u);
  EXPECT_EQ(devices::id::DeviceFrameEventType.numeric_id(), 15133u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_Direction.numeric_id(), 15134u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_RawData.numeric_id(), 15135u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_Format.numeric_id(), 15136u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_TypeId.numeric_id(), 15137u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_Cause.numeric_id(), 15138u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_ObjectAddress.numeric_id(),
            15139u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_SendSequence.numeric_id(),
            15140u);
  EXPECT_EQ(devices::id::DeviceFrameEventType_ReceiveSequence.numeric_id(),
            15141u);

  // security:: — the OPC UA User Management account fields (Part 18 §5.2.3
  // UserConfigurationMask, §5.2.4 UserManagementDataType.Description). These
  // become columns of the UserType table on every existing deployment via the
  // schema upgrade, so moving them would orphan stored account settings.
  EXPECT_EQ(security::id::UserType_UserConfiguration.numeric_id(), 15142u);
  EXPECT_EQ(security::id::UserType_Description.numeric_id(), 15143u);

  // The vendor extension of the standard user record: per-account state
  // UserManagementDataType has no room for. Keyed by account NAME so the rows
  // survive the eventual retirement of the UserType folder.
  EXPECT_EQ(security::id::UserExtensionType.numeric_id(), 15144u);
  EXPECT_EQ(security::id::UserExtensionType_MultiSessions.numeric_id(), 15145u);
  EXPECT_EQ(security::id::UserExtensionType_ProfileJson.numeric_id(), 15146u);
  EXPECT_EQ(security::id::UserExtensionType_ProfileRevision.numeric_id(),
            15147u);
  EXPECT_EQ(security::id::UserExtensionType_PasswordRevision.numeric_id(),
            15242u);
  EXPECT_EQ(security::id::UserExtensionType_ExternalIdentities.numeric_id(),
            15243u);
  EXPECT_EQ(security::id::UserExtensions.numeric_id(), 15151u);
  EXPECT_EQ(security::id::UserExtensions_LinkExternalIdentity.numeric_id(),
            15244u);
  EXPECT_EQ(security::id::UserExtensions_UnlinkExternalIdentity.numeric_id(),
            15245u);
  EXPECT_EQ(security::id::UserExtensions_GetExternalIdentities.numeric_id(),
            15246u);
  // The profile's read method (backlog 743). Clients call it by id, so the
  // number is on the wire the moment a client ships against it.
  EXPECT_EQ(security::id::UserType_GetProfile.numeric_id(), 15152u);
  EXPECT_EQ(security::id::UserExtensionType_GetProfile.numeric_id(), 15153u);
  // The per-account password method. Clients have called it by this id since
  // before it had a static node (it moved from extra_node_ids.csv into
  // security.xml on 2026-11-24 so it could carry RolePermissions).
  EXPECT_EQ(security::id::UserType_ChangePassword.numeric_id(), 334u);
  // ns=1;i=221 (HasTransmissionSource) is RETIRED but stays reserved — never
  // reallocate it (transmission alignment phase 4; the source link is the
  // SourceNode property below, like i=297 Creates before it).
  EXPECT_EQ(devices::id::TransmissionItemType_SourceNode.numeric_id(), 373u);
  EXPECT_EQ(devices::id::HasTransmissionItem.numeric_id(), 339u);
  // Transmission-item OptionalPlaceholder InstanceDeclarations on the
  // protocol device types (OPC UA Part 3 §6.4.4.4.4).
  EXPECT_EQ(
      devices::id::Iec60870DeviceType_TransmissionItemPlaceholder.numeric_id(),
      370u);
  EXPECT_EQ(
      devices::id::ModbusDeviceType_TransmissionItemPlaceholder.numeric_id(),
      371u);
  // ns=1;i=372 (Iec61850DeviceType's <TransmissionItem>) is RETIRED but stays
  // reserved — never reallocate it. The IEC 61850 process is only an MMS
  // client and serves no retransmission, so the device type no longer offers
  // a rule slot; Iec61850TransmissionItemType and its table stay, empty.
  EXPECT_EQ(devices::numeric_id::Iec60870DeviceType_InterrogationPeriodGroup1,
            200u);

  // data_items::
  EXPECT_EQ(data_items::id::DataItemType.numeric_id(), 239u);
  EXPECT_EQ(data_items::id::Statistics_TotalCPUUsage.numeric_id(),
            228u);  // runtime metric
  EXPECT_EQ(data_items::numeric_id::TsFormats, 27u);

  // Select-before-operate control surface: a Control object on a commandable
  // data item, carrying the Select / Operate / Cancel methods.
  EXPECT_EQ(data_items::id::DataItemControlType.numeric_id(), 457u);
  EXPECT_EQ(data_items::id::DataItemControlType_Select.numeric_id(), 458u);
  EXPECT_EQ(data_items::id::DataItemControlType_Operate.numeric_id(), 459u);
  EXPECT_EQ(data_items::id::DataItemControlType_Cancel.numeric_id(), 460u);
  EXPECT_EQ(data_items::id::DataItemType_Control.numeric_id(), 461u);

  // Event types (ADR 0005 phase 2). ScadaEventType deliberately subtypes the
  // NS0 SystemEventType; the extension-property InstanceDeclarations carry
  // the select-clause browse names the wire projection serves.
  EXPECT_EQ(id::ScadaEventType.numeric_id(), 440u);
  EXPECT_EQ(id::ScadaEventType_Value.numeric_id(), 441u);
  EXPECT_EQ(id::ScadaEventType_AckedUserId.numeric_id(), 447u);
  EXPECT_EQ(data_items::id::ItemAlarmEventType.numeric_id(), 448u);
  // The alarm state of a discrete item, a column of DiscreteItemType.
  EXPECT_EQ(data_items::id::DiscreteItemType_AlarmState.numeric_id(), 15188u);
  EXPECT_EQ(data_items::id::OperatorActionAuditEventType.numeric_id(), 449u);
  EXPECT_EQ(
      data_items::id::OperatorActionAuditEventType_AckedUserId.numeric_id(),
      456u);
  EXPECT_EQ(data_items::numeric_id::SimulationSignals, 28u);

  // history::
  EXPECT_EQ(history::numeric_id::HistoricalDatabases, 12u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_ItemCount.numeric_id(), 244u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_MaxSize.numeric_id(), 15270u);
  // The historian's external-node historization entries (ADR 0002 §2c): our
  // subtype of the standard HistoricalDataConfigurationType (NS0 i=2318, OPC
  // UA Part 11 §5.2.2), subject-linked via HasHistoricalConfiguration (NS0
  // i=56) — the NS0 ids are core constants, not model-generated.
  EXPECT_EQ(history::id::HistoricalDataConfigurationType.numeric_id(), 368u);
  EXPECT_EQ(history::id::HistoricalDataConfigurations.numeric_id(), 369u);
  // Object types as templates of tags (ADR 0019).
  EXPECT_EQ(data_items::id::ObjectTemplateType.numeric_id(), 15230u);
  EXPECT_EQ(data_items::id::ObjectTemplates.numeric_id(), 15231u);
  EXPECT_EQ(data_items::id::TemplateTagType.numeric_id(), 15234u);
  EXPECT_EQ(data_items::id::TemplateTagType_Discrete.numeric_id(), 15236u);
  EXPECT_EQ(data_items::id::TemplateTagType_Settings.numeric_id(), 15237u);
  EXPECT_EQ(data_items::id::HasTemplate.numeric_id(), 15238u);
  EXPECT_EQ(data_items::id::HasTemplateTag.numeric_id(), 15239u);
  EXPECT_EQ(data_items::id::DataGroupType_TemplateParameters.numeric_id(),
            15240u);
  // What a server tells web clients about the alarm tone.
  EXPECT_EQ(id::AlarmSoundByDefault.numeric_id(), 15241u);
  // Short names of tag addresses.
  EXPECT_EQ(data_items::id::ShortNameType.numeric_id(), 15252u);
  EXPECT_EQ(data_items::id::ShortNames.numeric_id(), 15248u);
  EXPECT_EQ(data_items::id::ShortNameType_Address.numeric_id(), 15251u);
  // Shared formats of analog signals.
  EXPECT_EQ(data_items::id::AnalogFormatType.numeric_id(), 15253u);
  EXPECT_EQ(data_items::id::AnalogFormatType_Decimals.numeric_id(), 15254u);
  EXPECT_EQ(data_items::id::AnalogFormats.numeric_id(), 15255u);
  EXPECT_EQ(data_items::id::HasAnalogFormat.numeric_id(), 15258u);
  // Scheduled reports (ADR 0017).
  EXPECT_EQ(history::id::ReportType.numeric_id(), 15158u);
  EXPECT_EQ(history::id::Reports.numeric_id(), 15159u);
  EXPECT_EQ(history::id::ReportType_Items.numeric_id(), 15162u);
  EXPECT_EQ(history::id::ReportType_Results.numeric_id(), 15181u);
  EXPECT_EQ(history::id::ReportType_Start.numeric_id(), 15185u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_GetAlarmEmail.numeric_id(),
            15210u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_SetAlarmEmail.numeric_id(),
            15211u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_SendTestEmail.numeric_id(),
            15212u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_GetAlarmSms.numeric_id(),
            15213u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_SetAlarmSms.numeric_id(),
            15214u);
  EXPECT_EQ(history::id::HistoricalDatabaseType_SendTestSms.numeric_id(),
            15215u);

  // security::
  EXPECT_EQ(security::numeric_id::Users, 29u);
  EXPECT_EQ(security::numeric_id::Configurations, 362u);
  EXPECT_EQ(security::id::UserType_ProfileRevision.numeric_id(), 347u);
  EXPECT_EQ(security::id::Configurations_DeployConfiguration.numeric_id(),
            365u);
  // AI assistants (ADR 0022).
  EXPECT_EQ(security::id::AssistantType.numeric_id(), 15365u);
  EXPECT_EQ(security::id::AssistantType_GetStatus.numeric_id(), 15366u);
  EXPECT_EQ(security::id::AssistantType_SetAllowed.numeric_id(), 15367u);
  EXPECT_EQ(security::id::AssistantType_CheckKey.numeric_id(), 15368u);
  EXPECT_EQ(security::id::AssistantType_CreateKey.numeric_id(), 15369u);
  EXPECT_EQ(security::id::AssistantType_ListKeys.numeric_id(), 15370u);
  EXPECT_EQ(security::id::AssistantType_RevokeKey.numeric_id(), 15371u);
  EXPECT_EQ(security::id::AssistantType_ListProposals.numeric_id(), 15372u);
  EXPECT_EQ(security::id::AssistantType_ReadProposal.numeric_id(), 15373u);
  EXPECT_EQ(security::id::AssistantType_ReadProposalDisplay.numeric_id(),
            15374u);
  EXPECT_EQ(security::id::AssistantType_AcceptConfiguration.numeric_id(),
            15375u);
  EXPECT_EQ(security::id::AssistantType_AcceptDisplay.numeric_id(), 15376u);
  EXPECT_EQ(security::id::AssistantType_RejectProposal.numeric_id(), 15377u);
  EXPECT_EQ(security::id::AssistantType_DeleteProposal.numeric_id(), 15378u);
  EXPECT_EQ(security::id::AssistantWorkspaceType.numeric_id(), 15379u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_CreateProposal.numeric_id(),
            15380u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_ListProposals.numeric_id(),
            15381u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_ReadProposal.numeric_id(),
            15382u);
  EXPECT_EQ(
      security::id::AssistantWorkspaceType_ReadProposalDisplay.numeric_id(),
      15383u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_SaveChanges.numeric_id(),
            15384u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_SaveDisplay.numeric_id(),
            15385u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_RemoveDisplay.numeric_id(),
            15386u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_DryRun.numeric_id(), 15387u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_SubmitProposal.numeric_id(),
            15388u);
  EXPECT_EQ(security::id::AssistantWorkspaceType_DeleteProposal.numeric_id(),
            15389u);
  EXPECT_EQ(security::id::AssistantType_ReadImportResult.numeric_id(), 15390u);
  EXPECT_EQ(security::id::AssistantType_StartAccepting.numeric_id(), 15391u);
  EXPECT_EQ(security::id::AssistantType_StopAccepting.numeric_id(), 15392u);
  // RoleSet is the NS0 standard node, kept hand-written.
  EXPECT_EQ(security::id::RoleSet.namespace_index(), NamespaceIndexes::NS0);

  // filesystem:: and opc::
  EXPECT_EQ(filesystem::id::FileSystem.numeric_id(), 304u);
  // Drafts of displays (ADR 0021).
  EXPECT_EQ(filesystem::id::DisplayDraftsType.numeric_id(), 15259u);
  EXPECT_EQ(filesystem::id::DisplayDraftsType_ListDrafts.numeric_id(), 15260u);
  EXPECT_EQ(filesystem::id::DisplayDraftsType_ReadDraft.numeric_id(), 15261u);
  EXPECT_EQ(filesystem::id::DisplayDraftsType_SaveDraft.numeric_id(), 15262u);
  EXPECT_EQ(filesystem::id::DisplayDraftsType_DiscardDraft.numeric_id(),
            15263u);
  EXPECT_EQ(filesystem::id::DisplayDraftsType_PublishDraft.numeric_id(),
            15264u);
  EXPECT_EQ(opc::id::OPC.numeric_id(), 329u);
}

// The generated config-table registry (namespaces.csv row_type/config_group
// columns) binds each device config table's row type to the namespace whose
// index every stored row NodeId carries. Both sides of each pair are persisted
// in configuration databases, so the association is frozen too.
TEST(ModelFrozenIds, ConfigTableRegistry) {
  ASSERT_EQ(std::size(model::kConfigTables), 26u);

  const auto expect_entry =
      [](const model::ConfigTableEntry& entry, const NodeId& type_definition_id,
         NamespaceIndex namespace_index, std::string_view config_group,
         std::string_view group_kind) {
        EXPECT_EQ(entry.type_definition_id, type_definition_id);
        EXPECT_EQ(entry.namespace_index, namespace_index);
        EXPECT_EQ(entry.config_group, config_group);
        EXPECT_EQ(entry.group_kind, group_kind);
      };

  const auto expect_module = [](const model::ModuleNamespaceEntry& entry,
                                NamespaceIndex namespace_index,
                                std::string_view config_group) {
    EXPECT_EQ(entry.namespace_index, namespace_index);
    EXPECT_EQ(entry.config_group, config_group);
  };

  const auto tables = model::GetConfigTables();
  expect_entry(tables[0], data_items::id::DiscreteItemType,
               NamespaceIndexes::TS, "data_items", "dedicated");
  expect_entry(tables[1], data_items::id::AnalogItemType, NamespaceIndexes::TIT,
               "data_items", "dedicated");
  expect_entry(tables[2], devices::id::ModbusDeviceType,
               NamespaceIndexes::MODBUS_DEVICES, "modbus", "device");
  expect_entry(tables[3], data_items::id::DataGroupType,
               NamespaceIndexes::GROUP, "data_items", "dedicated");
  expect_entry(tables[4], security::id::UserType, NamespaceIndexes::USER,
               "security", "dedicated");
  expect_entry(tables[5], history::id::HistoricalDatabaseType,
               NamespaceIndexes::HISTORICAL_DB, "history", "dedicated");
  expect_entry(tables[6], data_items::id::SimulationSignalType,
               NamespaceIndexes::SIM_ITEM, "data_items", "dedicated");
  expect_entry(tables[7], devices::id::Iec60870LinkType,
               NamespaceIndexes::IEC60870_LINK, "iec60870", "device");
  expect_entry(tables[8], devices::id::Iec60870DeviceType,
               NamespaceIndexes::IEC60870_DEVICE, "iec60870", "device");
  expect_entry(tables[9], devices::id::ModbusLinkType,
               NamespaceIndexes::MODBUS_PORTS, "modbus", "device");
  expect_entry(tables[10], data_items::id::TsFormatType,
               NamespaceIndexes::TS_FORMAT, "data_items", "dedicated");
  expect_entry(tables[11], devices::id::Iec60870TransmissionItemType,
               NamespaceIndexes::IEC60870_TRANSMISSION_ITEM, "iec60870",
               "device");
  expect_entry(tables[12], devices::id::Iec61850DeviceType,
               NamespaceIndexes::IEC61850_DEVICE, "iec61850", "device");
  expect_entry(tables[13], devices::id::Iec61850RcbType,
               NamespaceIndexes::IEC61850_RCB, "iec61850", "device");
  expect_entry(tables[14], devices::id::ModbusTransmissionItemType,
               NamespaceIndexes::MODBUS_TRANSMISSION_ITEM, "modbus", "device");
  expect_entry(tables[15], devices::id::Iec61850TransmissionItemType,
               NamespaceIndexes::IEC61850_TRANSMISSION_ITEM, "iec61850",
               "device");
  expect_entry(tables[16], security::id::RoleType, NamespaceIndexes::ROLE,
               "security", "dedicated");
  expect_entry(tables[17], security::id::IdentityMappingRuleType,
               NamespaceIndexes::ROLE_IDENTITY, "security", "dedicated");
  expect_entry(tables[18], security::id::ConfigurationType,
               NamespaceIndexes::CONFIGURATION, "security", "dedicated");
  expect_entry(tables[19], history::id::HistoricalDataConfigurationType,
               NamespaceIndexes::HISTORICAL_CONFIG, "history", "dedicated");
  // The vendor extension of the standard user record (A1b).
  expect_entry(tables[20], security::id::UserExtensionType,
               NamespaceIndexes::USER_EXTENSION, "security", "dedicated");
  expect_entry(tables[21], history::id::ReportType, NamespaceIndexes::REPORT,
               "history", "dedicated");
  expect_entry(tables[22], data_items::id::ObjectTemplateType,
               NamespaceIndexes::OBJECT_TEMPLATE, "data_items", "dedicated");
  expect_entry(tables[23], data_items::id::TemplateTagType,
               NamespaceIndexes::TEMPLATE_TAG, "data_items", "dedicated");
  expect_entry(tables[24], data_items::id::ShortNameType,
               NamespaceIndexes::SHORT_NAME, "data_items", "dedicated");
  expect_entry(tables[25], data_items::id::AnalogFormatType,
               NamespaceIndexes::ANALOG_FORMAT, "data_items", "dedicated");

  ASSERT_EQ(std::size(model::kConfigTableGroups), 6u);
  EXPECT_EQ(model::kConfigTableGroups[0], "data_items");
  EXPECT_EQ(model::kConfigTableGroups[1], "modbus");
  EXPECT_EQ(model::kConfigTableGroups[2], "security");
  EXPECT_EQ(model::kConfigTableGroups[3], "history");
  EXPECT_EQ(model::kConfigTableGroups[4], "iec60870");
  EXPECT_EQ(model::kConfigTableGroups[5], "iec61850");

  ASSERT_EQ(std::size(model::kDeviceConfigTableGroups), 3u);
  EXPECT_EQ(model::kDeviceConfigTableGroups[0], "modbus");
  EXPECT_EQ(model::kDeviceConfigTableGroups[1], "iec60870");
  EXPECT_EQ(model::kDeviceConfigTableGroups[2], "iec61850");

  // Module namespaces (ADR 0003): tier-exclusive namespaces with no config
  // table. Frozen indexes, since they are persisted and drive tier routing.
  ASSERT_EQ(std::size(model::kModuleNamespaces), 6u);
  // FILESYSTEM (19) has no NamespaceIndexes:: constant (no C++ references it by
  // name); its index is frozen in namespaces.csv.
  expect_module(model::kModuleNamespaces[0], 19, "filesystem");
  expect_module(model::kModuleNamespaces[1], NamespaceIndexes::FILESYSTEM_FILE,
                "filesystem");
  expect_module(model::kModuleNamespaces[2], NamespaceIndexes::OPC, "opc");
  expect_module(model::kModuleNamespaces[3], NamespaceIndexes::VIDICON,
                "vidicon");
  expect_module(model::kModuleNamespaces[4], NamespaceIndexes::VIDICON_FILE,
                "vidicon");
  expect_module(model::kModuleNamespaces[5], NamespaceIndexes::GDS,
                "certificate_manager");

  ASSERT_EQ(std::size(model::kModuleNamespaceGroups), 4u);
  EXPECT_EQ(model::kModuleNamespaceGroups[0], "filesystem");
  EXPECT_EQ(model::kModuleNamespaceGroups[1], "opc");
  EXPECT_EQ(model::kModuleNamespaceGroups[2], "vidicon");
  EXPECT_EQ(model::kModuleNamespaceGroups[3], "certificate_manager");
}

}  // namespace
}  // namespace scada
