#pragma once

#include "address_space/address_space_impl.h"
#include "address_space/address_space_util.h"
#include "address_space/generic_node_factory.h"
#include "address_space/standard_address_space.h"
#include "address_space/type_definition.h"
#include "base/check.h"
#include "common/node_state.h"
#include "model/data_items_node_ids.h"
#include "model/devices_node_ids.h"
#include "model/filesystem_node_ids.h"
#include "model/history_node_ids.h"
#include "model/namespaces.h"
#include "model/node_id_util.h"
#include "model/scada_node_ids.h"
#include "model/security_node_ids.h"
#include "scada/node_class.h"
#include "scada/standard_node_ids.h"

#include <vector>

// Code-defined SCADA test type system.
//
// Replaces the XML-loaded `AddressSpaceImpl3` for tests. It does NOT parse any
// nodeset XML; instead it builds, in C++, the subset of the `data_items` type
// system that common (and client) tests rely on (type definitions, their
// property declarations, browse/display names) on top of the standard OPC UA
// tree provided by `StandardAddressSpace`.
//
// Faithfulness matters: the display names below mirror
// `model/nodesets/data_items.xml` because tests assert on them (e.g. export
// tests check the type display name "Объект ТИТ" and the property declaration
// display name "Инверсия"). Keep them in sync with the nodeset when the type
// system changes.

namespace scada_test {

// Adds the `data_items` test type definitions and their property declarations
// to `address_space`. The standard OPC UA nodes they reference (FolderType,
// BaseVariableType, PropertyType, HasProperty, ...) must already be present,
// e.g. via a live `StandardAddressSpace`.
inline void AddScadaDataItemsTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace di = scada::data_items::id;

  std::vector<scada::NodeState> nodes;

  // The "Все объекты" folder that owns exported data-item instances.
  nodes.push_back(scada::NodeState{
      .node_id = di::DataItems,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = {scada::id::FolderType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "DataItems",
                                          .display_name = u"Все объекты"}});

  // Base data-item type.
  nodes.push_back(scada::NodeState{
      .node_id = di::DataItemType,
      .node_class = scada::NodeClass::VariableType,
      .parent_id = {scada::id::BaseVariableType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "DataItemType",
                                .display_name = u"Объект",
                                .data_type = {scada::id::BaseDataType,
                                              scada::NamespaceIndexes::NS0}},
      .supertype_id = {scada::id::BaseVariableType,
                       scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = di::DataItemType_Alias,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::DataItemType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "Alias",
          .display_name = u"Алиас",
          .data_type = {scada::id::String, scada::NamespaceIndexes::NS0}}});

  // Analog item type (ТИТ) and the properties tests reference.
  nodes.push_back(scada::NodeState{
      .node_id = di::AnalogItemType,
      .node_class = scada::NodeClass::VariableType,
      .parent_id = di::DataItemType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "AnalogItemType",
                                .display_name = u"Объект ТИТ",
                                .data_type = {scada::id::BaseDataType,
                                              scada::NamespaceIndexes::NS0}},
      .supertype_id = di::DataItemType});
  nodes.push_back(scada::NodeState{
      .node_id = di::AnalogItemType_DisplayFormat,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::AnalogItemType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "DisplayFormat",
          .display_name = u"Формат",
          .data_type = {scada::id::String, scada::NamespaceIndexes::NS0}}});

  // Discrete item type (ТС) and the properties tests reference.
  nodes.push_back(scada::NodeState{
      .node_id = di::DiscreteItemType,
      .node_class = scada::NodeClass::VariableType,
      .parent_id = di::DataItemType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "DiscreteItemType",
                                .display_name = u"Объект ТС",
                                .data_type = {scada::id::BaseDataType,
                                              scada::NamespaceIndexes::NS0}},
      .supertype_id = di::DataItemType});
  nodes.push_back(scada::NodeState{
      .node_id = di::DiscreteItemType_Inversion,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::DiscreteItemType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "Inverted",
          .display_name = u"Инверсия",
          .data_type = {scada::id::Boolean, scada::NamespaceIndexes::NS0}}});

  // The control type a 2.6 Server publishes. Nothing here instantiates it, but
  // its presence is what tells the client it talks to a 2.6 Server rather than
  // a 2.5.7 one (`LegacySeverityProbe`,
  // client/services/legacy_event_severity.h): without it a client over these
  // services rescaled every event severity by ten and the screenshot gallery's
  // journal read «Критично 1000» on every row.
  nodes.push_back(scada::NodeState{
      .node_id = di::DataItemControlType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "DataItemControlType",
                                          .display_name = u"Управление"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // Format type and the format-link reference type used by timed-data tests.
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "TsFormatType",
                                          .display_name = u"Формат"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatType_OpenLabel,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::TsFormatType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "OpenLabel",
                                .display_name = u"Подпись 0",
                                .data_type = {scada::id::LocalizedText,
                                              scada::NamespaceIndexes::NS0}}});
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatType_CloseLabel,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::TsFormatType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "CloseLabel",
                                .display_name = u"Подпись 1",
                                .data_type = {scada::id::LocalizedText,
                                              scada::NamespaceIndexes::NS0}}});
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatType_OpenColor,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::TsFormatType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "OpenColor",
          .display_name = u"Цвет 0",
          .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatType_CloseColor,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::TsFormatType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "CloseColor",
          .display_name = u"Цвет 1",
          .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});

  // The folder type of "Форматы ТС" (data_items.xml i=401). Its <TsFormat>
  // placeholder is what makes TsFormatType creatable there, and the Formats
  // admin table takes its columns from the creatable types: typed with plain
  // FolderType, the table had only its name columns.
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormatsFolderType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "TsFormatsFolderType",
                                .display_name = u"TsFormatsFolderType"},
      .supertype_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0}});

  // The "Форматы ТС" folder that owns format instances (the Formats admin
  // table). Mirrors the SimulationSignals / Users admin folders.
  nodes.push_back(scada::NodeState{
      .node_id = di::TsFormats,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = di::TsFormatsFolderType,
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "TsFormats",
                                          .display_name = u"Форматы ТС"}});

  // Data group type used by configuration/object-tree tests.
  nodes.push_back(scada::NodeState{
      .node_id = di::DataGroupType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "DataGroupType",
                                          .display_name = u"Группа"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // Conversion enumeration data type referenced by AnalogItemType_Conversion.
  nodes.push_back(scada::NodeState{
      .node_id = di::AnalogConversionDataType,
      .node_class = scada::NodeClass::DataType,
      .parent_id = {scada::id::Enumeration, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "AnalogConversionDataType",
                                .display_name = u"Преобразование"},
      .supertype_id = {scada::id::Enumeration, scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = di::AnalogConversionDataType_EnumStrings,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::AnalogConversionDataType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "EnumStrings",
          .display_name = u"EnumStrings",
          .data_type = {scada::id::LocalizedText, scada::NamespaceIndexes::NS0},
          .value = scada::Variant{
              std::vector<scada::LocalizedText>{u"Нет", u"Линейное"}}}});

  // Full DataItemType / AnalogItemType / DiscreteItemType property
  // declarations, mirroring data_items.xml (and scada_core.xml for Conversion).
  // Tests such as ExportDataReader require every property column's declaration
  // to exist.
  const scada::NodeId kString{scada::id::String, scada::NamespaceIndexes::NS0};
  const scada::NodeId kBool{scada::id::Boolean, scada::NamespaceIndexes::NS0};
  const scada::NodeId kInt32{scada::id::Int32, scada::NamespaceIndexes::NS0};
  const scada::NodeId kDouble{scada::id::Double, scada::NamespaceIndexes::NS0};
  const scada::NodeId kLocalizedText{scada::id::LocalizedText,
                                     scada::NamespaceIndexes::NS0};

  struct PropertyDef {
    scada::NodeId id;
    scada::NodeId parent;
    const char* browse_name = nullptr;
    std::u16string_view display_name;
    scada::NodeId data_type;
  };

  const PropertyDef kProperties[] = {
      // DataItemType properties.
      {di::DataItemType_Simulated, di::DataItemType, "Simulated", u"Эмуляция",
       kBool},
      {di::DataItemType_Severity, di::DataItemType, "Severity", u"Важность",
       kInt32},
      {di::DataItemType_Input1, di::DataItemType, "Input1", u"Основной ввод",
       kString},
      {di::DataItemType_Input2, di::DataItemType, "Input2", u"Резервный ввод",
       kString},
      {di::DataItemType_Output, di::DataItemType, "Output", u"Вывод", kString},
      {di::DataItemType_OutputCondition, di::DataItemType, "OutputCondition",
       u"Условие управления", kString},
      {di::DataItemType_StalePeriod, di::DataItemType, "StalePeriod",
       u"Устаревание, с", kInt32},
      {di::DataItemType_Locked, di::DataItemType, "Locked", u"Блокировка",
       kBool},
      {di::DataItemType_OutputTwoStaged, di::DataItemType, "OutputTwoStaged",
       u"Двухэтапное управление", kBool},
      // AnalogItemType properties.
      {di::AnalogItemType_Conversion, di::AnalogItemType, "Conversion",
       u"Преобразование", di::AnalogConversionDataType},
      {di::AnalogItemType_Clamping, di::AnalogItemType, "Clamping",
       u"Ограничение диапазона", kBool},
      {di::AnalogItemType_EuLo, di::AnalogItemType, "EuLo",
       u"Логический минимум", kDouble},
      {di::AnalogItemType_EuHi, di::AnalogItemType, "EuHi",
       u"Логический максимум", kDouble},
      {di::AnalogItemType_IrLo, di::AnalogItemType, "IrLo",
       u"Физический минимум", kDouble},
      {di::AnalogItemType_IrHi, di::AnalogItemType, "IrHi",
       u"Физический максимум", kDouble},
      {di::AnalogItemType_LimitLo, di::AnalogItemType, "LimitLo",
       u"Уставка нижняя предаварийная", kDouble},
      {di::AnalogItemType_LimitHi, di::AnalogItemType, "LimitHi",
       u"Уставка верхняя предаварийная", kDouble},
      {di::AnalogItemType_LimitLoLo, di::AnalogItemType, "LimitLoLo",
       u"Уставка нижняя аварийная", kDouble},
      {di::AnalogItemType_LimitHiHi, di::AnalogItemType, "LimitHiHi",
       u"Уставка верхняя аварийная", kDouble},
      {di::AnalogItemType_EngineeringUnits, di::AnalogItemType,
       "EngineeringUnits", u"Единицы измерения", kLocalizedText},
      {di::AnalogItemType_Aperture, di::AnalogItemType, "Aperture", u"Апертура",
       kDouble},
      {di::AnalogItemType_Deadband, di::AnalogItemType, "Deadband",
       u"Мертвая зона", kDouble},
  };

  for (const auto& prop : kProperties) {
    nodes.push_back(scada::NodeState{
        .node_id = prop.id,
        .node_class = scada::NodeClass::Variable,
        .type_definition_id = {scada::id::PropertyType,
                               scada::NamespaceIndexes::NS0},
        .parent_id = prop.parent,
        .reference_type_id = {scada::id::HasProperty,
                              scada::NamespaceIndexes::NS0},
        .attributes = scada::NodeAttributes{
            .browse_name = prop.browse_name,
            .display_name = scada::LocalizedText{prop.display_name},
            .data_type = prop.data_type}});
  }

  for (const auto& node : nodes) {
    const auto [status, created] = factory.CreateNode(node);
    scada::base::Check(status, "test data-item node creation failed: " +
                                   NodeIdToScadaString(node.node_id) + " | " +
                                   ToString(status));
  }
}

// Adds the `devices` test type definitions that common/client device-tree tests
// rely on (the Devices folder, the base DeviceType, and the IEC 61850 device /
// logical-node types). Display names mirror `model/nodesets/devices.xml` and
// `devices_iec61850.xml`. The standard OPC UA nodes must already be present.
inline void AddScadaDevicesTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace dev = scada::devices::id;

  std::vector<scada::NodeState> nodes;

  // The folder type of "Все оборудование" (devices.xml i=403, a FolderType
  // subtype). It is what carries the <Link> and <Iec61850Device> placeholders,
  // so typing the folder with plain FolderType left nothing creatable at the
  // hardware tree's root.
  nodes.push_back(scada::NodeState{
      .node_id = dev::DevicesFolderType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "DevicesFolderType",
                                          .display_name = u"DevicesFolderType"},
      .supertype_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0}});

  // The "Все оборудование" folder that owns device instances.
  nodes.push_back(scada::NodeState{
      .node_id = dev::Devices,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = dev::DevicesFolderType,
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "Devices", .display_name = u"Все оборудование"}});

  // Base device type.
  nodes.push_back(scada::NodeState{
      .node_id = dev::DeviceType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "DeviceType",
                                          .display_name = u"Устройство"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // IEC 61850 device type (subtype of DeviceType) and its logical-node type.
  nodes.push_back(scada::NodeState{
      .node_id = dev::Iec61850DeviceType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::DeviceType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "Iec61850DeviceType",
                                .display_name = u"Устройство МЭК-61850"},
      .supertype_id = dev::DeviceType});
  nodes.push_back(scada::NodeState{
      .node_id = dev::Iec61850LogicalNodeType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "Iec61850LogicalNodeType",
                                .display_name = u"Логический узел МЭК-61850"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // IEC 60870 device type (subtype of DeviceType), used by device-metrics
  // tests.
  nodes.push_back(scada::NodeState{
      .node_id = dev::Iec60870DeviceType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::DeviceType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "Iec60870DeviceType",
                                .display_name = u"Устройство МЭК-60870"},
      .supertype_id = dev::DeviceType});

  // Link (channel) types and the Modbus device type. Display names mirror
  // devices.xml; the screenshot generator instantiates a Modbus channel /
  // device / retransmission chain from these.
  nodes.push_back(scada::NodeState{
      .node_id = dev::LinkType,
      .node_class = scada::NodeClass::ObjectType,
      // LinkType derives from DeviceType in the nodeset (devices.xml
      // i=116 HasSubtype -> i=115); links ARE devices, and consumers rely on it
      // (e.g. GetFullDisplayName qualifies a device by its parent link).
      .parent_id = dev::DeviceType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "LinkType",
                                          .display_name = u"Направление"},
      .supertype_id = dev::DeviceType});
  nodes.push_back(scada::NodeState{
      .node_id = dev::ModbusLinkType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::LinkType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "ModbusLinkType",
                                .display_name = u"Направление MODBUS"},
      .supertype_id = dev::LinkType});
  // The IEC 60870-5-104 link type, a sibling of ModbusLinkType. ADR 0007 hangs
  // the -104 APCI counters and the Reconnect method off the LINK rather than
  // the device, because several devices share one TCP connection — so a fixture
  // that models only the device cannot exercise any of it. The client's
  // device-diagnostics panel decides whether to draw its link section by
  // comparing this browse name against the parent's type, which is why the name
  // matters as much as the id.
  nodes.push_back(scada::NodeState{
      .node_id = dev::Iec60870LinkType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::LinkType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "Iec60870LinkType",
                                .display_name = u"Направление МЭК-60870"},
      .supertype_id = dev::LinkType});
  nodes.push_back(scada::NodeState{
      .node_id = dev::ModbusDeviceType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::DeviceType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "ModbusDeviceType",
                                          .display_name = u"Устройство MODBUS"},
      .supertype_id = dev::DeviceType});
  nodes.push_back(scada::NodeState{
      .node_id = dev::ModbusDeviceType_Address,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = dev::ModbusDeviceType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "Address",
          .display_name = u"Адрес",
          .data_type = {scada::id::UInt8, scada::NamespaceIndexes::NS0}}});

  // Retransmission item types (the Modbus one is what device retransmission
  // tables instantiate); the source-address property lives on the base type.
  nodes.push_back(scada::NodeState{
      .node_id = dev::TransmissionItemType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "TransmissionItemType",
                                          .display_name = u"Ретрансляция"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = dev::TransmissionItemType_Address,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = dev::TransmissionItemType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "Address",
          .display_name = u"Адрес объекта приемника",
          .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});
  // The source link: a Mandatory NodeId property, replacing the retired
  // HasTransmissionSource reference (transmission OPC UA alignment, phase 4).
  nodes.push_back(scada::NodeState{
      .node_id = dev::TransmissionItemType_SourceNode,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = dev::TransmissionItemType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "SourceNode",
          .display_name = u"Объект",
          .data_type = {scada::id::NodeId, scada::NamespaceIndexes::NS0}}});
  nodes.push_back(scada::NodeState{
      .node_id = dev::ModbusTransmissionItemType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = dev::TransmissionItemType,
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "ModbusTransmissionItemType",
                                .display_name = u"Ретрансляция MODBUS"},
      .supertype_id = dev::TransmissionItemType});

  // DeviceType metric components (HasComponent, BaseVariableType), in the order
  // device-metrics tests expect. Display names mirror devices.xml.
  struct ComponentDef {
    scada::NodeId id;
    const char* browse_name = nullptr;
    std::u16string_view display_name;
  };
  const ComponentDef kDeviceMetricComponents[] = {
      {dev::DeviceType_Online, "Online", u"Связь"},
      {dev::DeviceType_Enabled, "Enabled", u"Включено"},
      {dev::DeviceType_MessagesIn, "MessagesIn", u"Принято сообщений"},
      {dev::DeviceType_MessagesOut, "MessagesOut", u"Отправлено сообщений"},
      {dev::DeviceType_BytesIn, "BytesIn", u"Принято байт"},
      {dev::DeviceType_BytesOut, "BytesOut", u"Отправлено байт"},
      {dev::DeviceType_SyncClockCount, "SyncClockCount",
       u"Число синхронизаций времени"},
      {dev::DeviceType_InterrogateCount, "InterrogateCount",
       u"Число полных опросов"},
  };
  for (const auto& component : kDeviceMetricComponents) {
    nodes.push_back(scada::NodeState{
        .node_id = component.id,
        .node_class = scada::NodeClass::Variable,
        .type_definition_id = {scada::id::BaseVariableType,
                               scada::NamespaceIndexes::NS0},
        .parent_id = dev::DeviceType,
        .reference_type_id = {scada::id::HasComponent,
                              scada::NamespaceIndexes::NS0},
        .attributes = scada::NodeAttributes{
            .browse_name = component.browse_name,
            .display_name = scada::LocalizedText{component.display_name}}});
  }

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// Adds the `security` test types: the Users folder and the UserType with the
// property declarations the Users table renders. Display names mirror
// `model/nodesets/security.xml`. UserType_ProfileJson /
// UserType_ProfileRevision are deliberately omitted: they are server-internal
// profile-persistence plumbing, and the docs screenshots pin the reviewed
// operator-facing column set (AccessRights + MultiSessions).
inline void AddScadaSecurityTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace sec = scada::security::id;

  std::vector<scada::NodeState> nodes;

  // The "Пользователи" folder that owns user instances.
  nodes.push_back(scada::NodeState{
      .node_id = sec::Users,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = {scada::id::FolderType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "Users",
                                          .display_name = u"Пользователи"}});

  nodes.push_back(scada::NodeState{
      .node_id = sec::UserType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "UserType",
                                          .display_name = u"Пользователь"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = sec::UserType_AccessRights,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = sec::UserType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "AccessRights",
          .display_name = u"Права",
          .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});
  nodes.push_back(scada::NodeState{
      .node_id = sec::UserType_MultiSessions,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = sec::UserType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "MultiSessions",
          .display_name = u"Множество сессий",
          .data_type = {scada::id::Boolean, scada::NamespaceIndexes::NS0}}});

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// Adds the simulation-signal test types: the SimulationSignals folder (with its
// folder type), the signal-form enumeration, and the SimulationSignalType with
// the property declarations the Simulation admin table renders (Type / Period /
// Phase / UpdateInterval). Browse and display names mirror
// `model/nodesets/data_items.xml`.
inline void AddScadaSimulationTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace di = scada::data_items::id;

  std::vector<scada::NodeState> nodes;

  // The folder type of "Сигналы имитации" (data_items.xml i=402), carrying
  // the <SimulationSignal> placeholder; see TsFormatsFolderType.
  nodes.push_back(scada::NodeState{
      .node_id = di::SimulationSignalsFolderType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "SimulationSignalsFolderType",
                                .display_name = u"SimulationSignalsFolderType"},
      .supertype_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0}});

  // The signal-form enumeration (data_items.xml i=326) and its EnumStrings,
  // so the «Тип» column renders the form's name rather than its number.
  nodes.push_back(scada::NodeState{
      .node_id = di::SimulationFunctionDataType,
      .node_class = scada::NodeClass::DataType,
      .parent_id = {scada::id::Enumeration, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "SimulationSignalTypeEnum",
                                .display_name = u"Тип эмуляции"},
      .supertype_id = {scada::id::Enumeration, scada::NamespaceIndexes::NS0}});
  nodes.push_back(scada::NodeState{
      .node_id = di::SimulationFunctionDataType_EnumStrings,
      .node_class = scada::NodeClass::Variable,
      .type_definition_id = {scada::id::PropertyType,
                             scada::NamespaceIndexes::NS0},
      .parent_id = di::SimulationFunctionDataType,
      .reference_type_id = {scada::id::HasProperty,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "EnumStrings",
          .display_name = u"EnumStrings",
          .data_type = {scada::id::LocalizedText, scada::NamespaceIndexes::NS0},
          .value = scada::Variant{std::vector<scada::LocalizedText>{
              u"Случайный", u"Пилообразный", u"Скачкообразный", u"Синус",
              u"Косинус"}}}});

  // The "Сигналы имитации" folder that owns simulation-signal instances.
  nodes.push_back(scada::NodeState{
      .node_id = di::SimulationSignals,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = di::SimulationSignalsFolderType,
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "SimulationSignals",
                                .display_name = u"Сигналы имитации"}});

  nodes.push_back(scada::NodeState{
      .node_id = di::SimulationSignalType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "SimulationSignalType",
                                          .display_name = u"Сигнал имитации"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // The four operator-facing property declarations. Function is the
  // enumeration above; the rest are Int32 columns.
  const auto add_property =
      [&nodes](const scada::NodeId& property_id, const char* browse_name,
               std::u16string display_name,
               scada::NodeId data_type = {scada::id::Int32,
                                          scada::NamespaceIndexes::NS0}) {
        nodes.push_back(scada::NodeState{
            .node_id = property_id,
            .node_class = scada::NodeClass::Variable,
            .type_definition_id = {scada::id::PropertyType,
                                   scada::NamespaceIndexes::NS0},
            .parent_id = di::SimulationSignalType,
            .reference_type_id = {scada::id::HasProperty,
                                  scada::NamespaceIndexes::NS0},
            .attributes =
                scada::NodeAttributes{.browse_name = browse_name,
                                      .display_name = std::move(display_name),
                                      .data_type = std::move(data_type)}});
      };
  add_property(di::SimulationSignalType_Function, "Type", u"Тип",
               di::SimulationFunctionDataType);
  add_property(di::SimulationSignalType_Period, "Period", u"Период, мс");
  add_property(di::SimulationSignalType_Phase, "Phase", u"Фаза, мс");
  add_property(di::SimulationSignalType_UpdateInterval, "UpdateInterval",
               u"Обновление, мс");

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// Adds the historical-database test types: the HistoricalDatabases folder and
// the HistoricalDatabaseType with the operator-facing property declarations the
// Historical-DBs admin table renders (Depth / ItemCount / WriteValueCount /
// PendingTaskCount). The counters are typed UInt32 in the production nodeset;
// they are declared Int32 here so the fixture's plain integer values render
// directly, which is all the docs screenshot exercises. Mirrors the
// SimulationSignals / TsFormats admin folders.
inline void AddScadaHistoryTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace hi = scada::history::id;

  std::vector<scada::NodeState> nodes;

  // The folder type of "Базы данных истории" (history.xml i=406), carrying
  // the <HistoricalDatabase> placeholder; see TsFormatsFolderType.
  nodes.push_back(scada::NodeState{
      .node_id = hi::HistoricalDatabasesFolderType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{
              .browse_name = "HistoricalDatabasesFolderType",
              .display_name = u"HistoricalDatabasesFolderType"},
      .supertype_id = {scada::id::FolderType, scada::NamespaceIndexes::NS0}});

  // The "Базы данных истории" folder that owns historical-database instances.
  nodes.push_back(scada::NodeState{
      .node_id = hi::HistoricalDatabases,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = hi::HistoricalDatabasesFolderType,
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "HistoricalDatabases",
                                .display_name = u"Базы данных истории"}});

  nodes.push_back(scada::NodeState{
      .node_id = hi::HistoricalDatabaseType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "HistoricalDatabaseType",
                                .display_name = u"База данных истории"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  const auto add_property = [&nodes](const scada::NodeId& property_id,
                                     const char* browse_name,
                                     std::u16string display_name) {
    nodes.push_back(scada::NodeState{
        .node_id = property_id,
        .node_class = scada::NodeClass::Variable,
        .type_definition_id = {scada::id::PropertyType,
                               scada::NamespaceIndexes::NS0},
        .parent_id = hi::HistoricalDatabaseType,
        .reference_type_id = {scada::id::HasProperty,
                              scada::NamespaceIndexes::NS0},
        .attributes = scada::NodeAttributes{
            .browse_name = browse_name,
            .display_name = std::move(display_name),
            .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});
  };
  // The live counters are components, not properties.
  const auto add_component = [&nodes](const scada::NodeId& component_id,
                                      const char* browse_name,
                                      std::u16string display_name) {
    nodes.push_back(scada::NodeState{
        .node_id = component_id,
        .node_class = scada::NodeClass::Variable,
        .type_definition_id = {scada::id::BaseVariableType,
                               scada::NamespaceIndexes::NS0},
        .parent_id = hi::HistoricalDatabaseType,
        .reference_type_id = {scada::id::HasComponent,
                              scada::NamespaceIndexes::NS0},
        .attributes = scada::NodeAttributes{
            .browse_name = browse_name,
            .display_name = std::move(display_name),
            .data_type = {scada::id::Int32, scada::NamespaceIndexes::NS0}}});
  };
  // Display names mirror history.xml.
  add_property(hi::HistoricalDatabaseType_Depth, "Depth", u"Глубина, дн");
  add_property(hi::HistoricalDatabaseType_MaxSize, "MaxSize",
               u"Максимальный размер, МБ");
  add_component(hi::HistoricalDatabaseType_ItemCount, "ItemCount",
                u"Количество измерений");
  add_component(hi::HistoricalDatabaseType_WriteValueCount, "WriteValueCount",
                u"Количество записанных измерений");
  add_component(hi::HistoricalDatabaseType_PendingTaskCount, "PendingTaskCount",
                u"Очередь записи измерений");

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// Adds the scheduled-report test types: the Reports folder and the ReportType
// with the settings and run state the Reports table shows. Display names and
// enumeration texts mirror history.xml.
inline void AddScadaReportTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace hi = scada::history::id;

  std::vector<scada::NodeState> nodes;

  const auto ns0 = [](scada::NumericId id) {
    return scada::NodeId{id, scada::NamespaceIndexes::NS0};
  };

  const auto add_type =
      [&](const scada::NodeId& type_id, scada::NodeClass node_class,
          const scada::NodeId& supertype_id, const char* browse_name,
          std::u16string display_name) {
        nodes.push_back(scada::NodeState{
            .node_id = type_id,
            .node_class = node_class,
            .parent_id = supertype_id,
            .reference_type_id = ns0(scada::id::HasSubtype),
            .attributes =
                scada::NodeAttributes{.browse_name = browse_name,
                                      .display_name = std::move(display_name)},
            .supertype_id = supertype_id});
      };

  const auto add_property =
      [&](const scada::NodeId& property_id, const scada::NodeId& owner_id,
          const char* browse_name, std::u16string display_name,
          const scada::NodeId& data_type, scada::Variant value = {}) {
        nodes.push_back(scada::NodeState{
            .node_id = property_id,
            .node_class = scada::NodeClass::Variable,
            .type_definition_id = ns0(scada::id::PropertyType),
            .parent_id = owner_id,
            .reference_type_id = ns0(scada::id::HasProperty),
            .attributes =
                scada::NodeAttributes{.browse_name = browse_name,
                                      .display_name = std::move(display_name),
                                      .data_type = data_type,
                                      .value = std::move(value)}});
      };

  // The run state is components, not properties.
  const auto add_component =
      [&](const scada::NodeId& component_id, const scada::NodeId& owner_id,
          const char* browse_name, std::u16string display_name,
          const scada::NodeId& data_type, scada::Variant value = {}) {
        nodes.push_back(scada::NodeState{
            .node_id = component_id,
            .node_class = scada::NodeClass::Variable,
            .type_definition_id = ns0(scada::id::BaseVariableType),
            .parent_id = owner_id,
            .reference_type_id = ns0(scada::id::HasComponent),
            .attributes =
                scada::NodeAttributes{.browse_name = browse_name,
                                      .display_name = std::move(display_name),
                                      .data_type = data_type,
                                      .value = std::move(value)}});
      };

  const auto add_enumeration =
      [&](const scada::NodeId& type_id, const scada::NodeId& strings_id,
          const char* browse_name, std::vector<scada::LocalizedText> texts) {
        add_type(type_id, scada::NodeClass::DataType,
                 ns0(scada::id::Enumeration), browse_name, u"");
        add_property(strings_id, type_id, "EnumStrings", u"EnumStrings",
                     ns0(scada::id::LocalizedText),
                     scada::Variant{std::move(texts)});
      };

  add_enumeration(hi::ReportPeriodDataType,
                  hi::ReportPeriodDataType_EnumStrings, "ReportPeriodType",
                  {u"Прошлые сутки", u"Прошлая неделя", u"Прошлый месяц"});
  add_enumeration(
      hi::ReportFunctionDataType, hi::ReportFunctionDataType_EnumStrings,
      "ReportFunctionType",
      {u"Среднее", u"Среднее по времени", u"Интеграл по времени", u"Минимум",
       u"Максимум", u"Первое", u"Последнее", u"Количество", u"Расход"});
  add_enumeration(hi::ReportComparisonDataType,
                  hi::ReportComparisonDataType_EnumStrings,
                  "ReportComparisonType",
                  {u"Нет", u"С предыдущими сутками", u"С предыдущей неделей",
                   u"С предыдущим периодом"});
  add_enumeration(
      hi::ReportRecurrenceDataType, hi::ReportRecurrenceDataType_EnumStrings,
      "ReportRecurrenceType", {u"Ежедневно", u"Еженедельно", u"Ежемесячно"});

  add_type(hi::ReportsFolderType, scada::NodeClass::ObjectType,
           ns0(scada::id::FolderType), "ReportsFolderType",
           u"ReportsFolderType");
  nodes.push_back(scada::NodeState{
      .node_id = hi::Reports,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = hi::ReportsFolderType,
      .parent_id = ns0(scada::id::ObjectsFolder),
      .reference_type_id = ns0(scada::id::Organizes),
      .attributes = scada::NodeAttributes{.browse_name = "Reports",
                                          .display_name = u"Отчёты"}});

  add_type(hi::ReportType, scada::NodeClass::ObjectType,
           ns0(scada::id::BaseObjectType), "ReportType", u"Отчёт");
  const scada::NodeId kInt32 = ns0(scada::id::Int32);
  const scada::NodeId kString = ns0(scada::id::String);
  const scada::NodeId kDateTime = ns0(scada::id::DateTime);
  const scada::NodeId type = hi::ReportType;
  add_property(hi::ReportType_Items, type, "Items", u"Объекты", kString);
  add_property(hi::ReportType_Period, type, "Period", u"Период",
               hi::ReportPeriodDataType);
  add_property(hi::ReportType_Interval, type, "Interval", u"Интервал, мин",
               kInt32);
  add_property(hi::ReportType_Function, type, "Function", u"Функция",
               hi::ReportFunctionDataType);
  add_property(hi::ReportType_Comparison, type, "Comparison", u"Сравнение",
               hi::ReportComparisonDataType);
  add_property(hi::ReportType_TimeZone, type, "TimeZone", u"Часовой пояс",
               kString);
  add_property(hi::ReportType_Recurrence, type, "Recurrence", u"Повторение",
               hi::ReportRecurrenceDataType);
  add_property(hi::ReportType_RunDay, type, "RunDay", u"День запуска", kInt32);
  add_property(hi::ReportType_RunTime, type, "RunTime", u"Время запуска",
               kString);
  add_property(hi::ReportType_ResultCount, type, "ResultCount",
               u"Хранить результатов", kInt32);
  add_property(hi::ReportType_Enabled, type, "Enabled", u"Включён",
               ns0(scada::id::Boolean));
  add_component(hi::ReportType_LastRunTime, type, "LastRunTime",
                u"Последний запуск", kDateTime);
  add_component(hi::ReportType_LastRunStatus, type, "LastRunStatus",
                u"Состояние", kString);
  add_component(hi::ReportType_NextRunTime, type, "NextRunTime",
                u"Следующий запуск", kDateTime);

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// Adds the filesystem test nodes: the FileSystem root folder (Organizes under
// ObjectsFolder) with its FileSystemType, plus the FileDirectoryType and
// FileType instance types a file store hangs off. The
// client FileSystemView roots its configuration tree at
// filesystem::id::FileSystem; with the StaticNodeService-backed fixtures a
// missing root makes NodeService::GetNode return a null cursor and the tree
// panics (ConfigurationTreeNode::FetchMore Check(node_)). Mirrors
// filesystem.xml.
inline void AddScadaFilesystemTestTypes(AddressSpaceImpl& address_space) {
  GenericNodeFactory factory{address_space};

  namespace fs = scada::filesystem::id;

  std::vector<scada::NodeState> nodes;

  nodes.push_back(scada::NodeState{
      .node_id = fs::FileSystemType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "FileSystemType",
                                          .display_name = u"Файловая система"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  // A directory is an object, a file is a *variable* whose value is the file
  // contents (ByteString) — filesystem.xml declares FileDirectoryType as a
  // UAObjectType and FileType as a UAVariableType, and the tier's node manager
  // creates file nodes with NodeClass::Variable. FileType stood here as an
  // ObjectType with no FileDirectoryType beside it, so a fixture that built a
  // real file store the way the server does was rejected with
  // Bad_WrongTypeId.
  nodes.push_back(scada::NodeState{
      .node_id = fs::FileDirectoryType,
      .node_class = scada::NodeClass::ObjectType,
      .parent_id = {scada::id::BaseObjectType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{.browse_name = "FileDirectoryType",
                                          .display_name = u"Папка"},
      .supertype_id = {scada::id::BaseObjectType,
                       scada::NamespaceIndexes::NS0}});

  nodes.push_back(scada::NodeState{
      .node_id = fs::FileType,
      .node_class = scada::NodeClass::VariableType,
      .parent_id = {scada::id::BaseVariableType, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::HasSubtype,
                            scada::NamespaceIndexes::NS0},
      .attributes =
          scada::NodeAttributes{.browse_name = "FileType",
                                .display_name = u"Файл",
                                .data_type = {scada::id::ByteString,
                                              scada::NamespaceIndexes::NS0}},
      .supertype_id = {scada::id::BaseVariableType,
                       scada::NamespaceIndexes::NS0}});

  // The FileSystem root the client FileSystemView browses from.
  nodes.push_back(scada::NodeState{
      .node_id = fs::FileSystem,
      .node_class = scada::NodeClass::Object,
      .type_definition_id = fs::FileSystemType,
      .parent_id = {scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
      .reference_type_id = {scada::id::Organizes, scada::NamespaceIndexes::NS0},
      .attributes = scada::NodeAttributes{
          .browse_name = "FileSystem", .display_name = u"Файловая система"}});

  for (const auto& node : nodes) {
    [[maybe_unused]] const auto result = factory.CreateNode(node);
    scada::base::Check(result.first);
  }
}

// A ready-to-use code-defined SCADA address space: the standard OPC UA tree
// plus the data_items and devices test type systems. Replaces
// `AddressSpaceImpl3` for tests without loading any nodeset XML.
//
// `StandardAddressSpace` owns its standard nodes as members, so the address
// space must drop its node references (Clear()) before those members are
// destroyed — the destructor does this, mirroring `TestAddressSpace`.
class ScadaTestAddressSpace : public AddressSpaceImpl {
 public:
  ScadaTestAddressSpace() {
    AddScadaDataItemsTestTypes(*this);
    AddScadaDevicesTestTypes(*this);
    AddScadaSecurityTestTypes(*this);
    AddScadaSimulationTestTypes(*this);
    AddScadaHistoryTestTypes(*this);
    AddScadaReportTestTypes(*this);
    AddScadaFilesystemTestTypes(*this);

    // All SCADA reference types are subtypes of NonHierarchicalReferences in
    // the nodeset. The subtype edge matters: node fetchers browse
    // NonHierarchicalReferences with include-subtypes, so an unparented
    // reference type would silently drop its references from fetch results.
    const scada::NodeId kHasSubtype{scada::id::HasSubtype,
                                    scada::NamespaceIndexes::NS0};
    const scada::NodeId kNonHierarchical{scada::id::NonHierarchicalReferences,
                                         scada::NamespaceIndexes::NS0};

    // Non-hierarchical reference types used as data-item property columns (e.g.
    // by ExportDataReader). Also ReferenceType, so added directly.
    AddStaticNode<scada::ReferenceType>(
        scada::data_items::id::HasSimulationSignal, "HasSimulationSignal");
    scada::AddReference(*this, kHasSubtype, kNonHierarchical,
                        scada::data_items::id::HasSimulationSignal);
    AddStaticNode<scada::ReferenceType>(
        scada::history::id::HasHistoricalDatabase, "HasHistoricalDatabase");
    scada::AddReference(*this, kHasSubtype, kNonHierarchical,
                        scada::history::id::HasHistoricalDatabase);
    AddStaticNode<scada::ReferenceType>(scada::data_items::id::HasTsFormat,
                                        "HasTsFormat");
    scada::AddReference(*this, kHasSubtype, kNonHierarchical,
                        scada::data_items::id::HasTsFormat);
    // HasDevice binds a data group to the device whose link state its Value
    // column shows. GenericNodeFactory cannot create a ReferenceType, so
    // without it here every consumer that wires the reference had to add the
    // node by hand — and the two that did disagreed about the HasSubtype edge,
    // which is the difference between a reference that resolves and one that
    // reads null.
    AddStaticNode<scada::ReferenceType>(scada::data_items::id::HasDevice,
                                        "HasDevice");
    scada::AddReference(*this, kHasSubtype, kNonHierarchical,
                        scada::data_items::id::HasDevice);
    // The retransmission source link is the TransmissionItemType SourceNode
    // property declared above — the HasTransmissionSource reference type is
    // retired (transmission OPC UA alignment, phase 4).

    AddPropertyCategories(kHasSubtype, kNonHierarchical);

    // OptionalPlaceholder InstanceDeclarations — the standard-modelling
    // replacement for the removed Creates edges. Tests resolve creatable child
    // types (GetCreatableChildTypes) through these. Mirrors the SCADA nodeset.
    // Mirrors how StandardAddressSpace wires ModellingRule_Mandatory: an
    // Object typed BaseObjectType, organized under the ModellingRules folder.
    const scada::NodeId kOptionalPlaceholder{
        scada::id::ModellingRule_OptionalPlaceholder};
    AddStaticNode<scada::GenericObject>(
        kOptionalPlaceholder, "OptionalPlaceholder", scada::LocalizedText{});
    scada::AddReference(
        *this, scada::NodeId{scada::id::HasTypeDefinition},
        kOptionalPlaceholder,
        scada::NodeId{scada::id::BaseObjectType, scada::NamespaceIndexes::NS0});
    scada::AddReference(
        *this, scada::id::Organizes,
        scada::NodeId{scada::id::ModellingRules, scada::NamespaceIndexes::NS0},
        kOptionalPlaceholder);
    // data_items.xml i=421 and i=422: a group holds nested groups as well as
    // data items. Without the <DataGroup> one a group's «Создать» submenu
    // offered no «Группа», which the manual tells the reader to use.
    AddCreatablePlaceholder(scada::data_items::id::DataGroupType,
                            scada::data_items::id::DataGroupType,
                            "<DataGroup>");
    AddCreatablePlaceholder(scada::data_items::id::DataGroupType,
                            scada::data_items::id::DataItemType, "<DataItem>");
    AddCreatablePlaceholder(scada::devices::id::ModbusLinkType,
                            scada::devices::id::ModbusDeviceType, "<Device>");
    AddCreatablePlaceholder(scada::devices::id::ModbusDeviceType,
                            scada::devices::id::ModbusTransmissionItemType,
                            "<TransmissionItem>");
    // The hardware tree's own placeholders (devices.xml i=413,
    // devices_iec61850.xml i=414, devices_iec60870.xml i=424). <Link> is typed
    // with the abstract LinkType, and CreateTree matches subtypes, so it admits
    // both the Modbus and the IEC 60870 link.
    AddCreatablePlaceholder(scada::devices::id::DevicesFolderType,
                            scada::devices::id::LinkType, "<Link>");
    AddCreatablePlaceholder(scada::devices::id::DevicesFolderType,
                            scada::devices::id::Iec61850DeviceType,
                            "<Iec61850Device>");
    AddCreatablePlaceholder(scada::devices::id::Iec60870LinkType,
                            scada::devices::id::Iec60870DeviceType, "<Device>");
    // The admin folders' placeholders (data_items.xml i=411 and i=412,
    // history.xml i=417). The Formats, Simulated Signals and Databases tables
    // take their property columns from these.
    AddCreatablePlaceholder(scada::data_items::id::TsFormatsFolderType,
                            scada::data_items::id::TsFormatType, "<TsFormat>");
    AddCreatablePlaceholder(scada::data_items::id::SimulationSignalsFolderType,
                            scada::data_items::id::SimulationSignalType,
                            "<SimulationSignal>");
    AddCreatablePlaceholder(scada::history::id::HistoricalDatabasesFolderType,
                            scada::history::id::HistoricalDatabaseType,
                            "<HistoricalDatabase>");
    AddCreatablePlaceholder(scada::history::id::ReportsFolderType,
                            scada::history::id::ReportType, "<Report>");
  }

  ~ScadaTestAddressSpace() { Clear(); }

 private:
  // Adds the property categories and the HasPropertyCategory edges from each
  // declaration above to its category, mirroring scada_core.xml (the
  // reference type, the PropertyCategories folder, General), data_items.xml
  // and history.xml. The client's Properties window groups a type's
  // declarations into one tab per category (NodePropertyModel::Update), so
  // without these every declaration fell into the «Прочее» (Misc) tab.
  void AddPropertyCategories(const scada::NodeId& has_subtype,
                             const scada::NodeId& non_hierarchical) {
    namespace di = scada::data_items::id;

    AddStaticNode<scada::ReferenceType>(scada::id::HasPropertyCategory,
                                        "HasPropertyCategory");
    scada::AddReference(*this, has_subtype, non_hierarchical,
                        scada::id::HasPropertyCategory);

    AddStaticNode<scada::GenericObject>(
        scada::id::PropertyCategories, "PropertyCategories",
        scada::LocalizedText{u"Категории свойств"});
    scada::AddReference(
        *this, scada::NodeId{scada::id::HasTypeDefinition},
        scada::id::PropertyCategories,
        scada::NodeId{scada::id::FolderType, scada::NamespaceIndexes::NS0});
    scada::AddReference(
        *this, scada::id::Organizes,
        scada::NodeId{scada::id::ObjectsFolder, scada::NamespaceIndexes::NS0},
        scada::id::PropertyCategories);

    struct Category {
      scada::NodeId id;
      const char* browse_name = nullptr;
      std::u16string_view display_name;
    };
    const Category kCategories[] = {
        {scada::id::GeneralPropertyCategory, "General", u"Общие"},
        {di::ChannelsPropertyCategory, "Channels", u"Каналы"},
        {di::ConversionPropertyCategory, "Conversion", u"Преобразование"},
        {di::FilteringPropertyCategory, "Filtering", u"Фильтрация"},
        {di::DisplayPropertyCategory, "Display", u"Отображение"},
        {scada::history::id::HistoryPropertyCategory, "History",
         u"Архивирование"},
        {di::SimulationPropertyCategory, "Simulation", u"Эмуляция"},
        {di::LimitsPropertyCategory, "Limits", u"Уставки"},
    };
    for (const auto& category : kCategories) {
      AddStaticNode<scada::GenericObject>(
          category.id, category.browse_name,
          scada::LocalizedText{category.display_name});
      scada::AddReference(*this, scada::NodeId{scada::id::HasTypeDefinition},
                          category.id,
                          scada::NodeId{scada::id::BaseObjectType,
                                        scada::NamespaceIndexes::NS0});
      scada::AddReference(*this, scada::id::Organizes,
                          scada::id::PropertyCategories, category.id);
    }

    // Declaration -> category, as the nodesets have it. Alias and Severity
    // carry no category there, so they stay in Misc.
    const std::pair<scada::NodeId, scada::NodeId> kDeclarations[] = {
        {di::DataItemType_Simulated, di::SimulationPropertyCategory},
        {di::DataItemType_Input1, di::ChannelsPropertyCategory},
        {di::DataItemType_Input2, di::ChannelsPropertyCategory},
        {di::DataItemType_Output, di::ChannelsPropertyCategory},
        {di::DataItemType_OutputCondition, di::ChannelsPropertyCategory},
        {di::DataItemType_StalePeriod, di::ChannelsPropertyCategory},
        {di::DataItemType_Locked, di::ChannelsPropertyCategory},
        {di::DataItemType_OutputTwoStaged, di::ChannelsPropertyCategory},
        {di::HasSimulationSignal, di::SimulationPropertyCategory},
        {di::HasTsFormat, di::DisplayPropertyCategory},
        {di::HasDevice, di::ChannelsPropertyCategory},
        {di::DiscreteItemType_Inversion, di::ConversionPropertyCategory},
        {di::AnalogItemType_DisplayFormat, di::DisplayPropertyCategory},
        {di::AnalogItemType_Conversion, di::ConversionPropertyCategory},
        {di::AnalogItemType_Clamping, di::FilteringPropertyCategory},
        {di::AnalogItemType_EuLo, di::ConversionPropertyCategory},
        {di::AnalogItemType_EuHi, di::ConversionPropertyCategory},
        {di::AnalogItemType_IrLo, di::ConversionPropertyCategory},
        {di::AnalogItemType_IrHi, di::ConversionPropertyCategory},
        {di::AnalogItemType_LimitLo, di::LimitsPropertyCategory},
        {di::AnalogItemType_LimitHi, di::LimitsPropertyCategory},
        {di::AnalogItemType_LimitLoLo, di::LimitsPropertyCategory},
        {di::AnalogItemType_LimitHiHi, di::LimitsPropertyCategory},
        {di::AnalogItemType_EngineeringUnits, di::DisplayPropertyCategory},
        {di::AnalogItemType_Aperture, di::FilteringPropertyCategory},
        {di::AnalogItemType_Deadband, di::FilteringPropertyCategory},
        {scada::history::id::HasHistoricalDatabase,
         scada::history::id::HistoryPropertyCategory},
    };
    for (const auto& [declaration, category] : kDeclarations) {
      scada::AddReference(*this, scada::id::HasPropertyCategory, declaration,
                          category);
    }
  }

  // Adds an OptionalPlaceholder <name> child of |parent_type| typed
  // |createable_type| (attached via Organizes, matching how config instances
  // are parented) — the standard-modelling replacement for a Creates edge.
  void AddCreatablePlaceholder(const scada::NodeId& parent_type,
                               const scada::NodeId& createable_type,
                               std::string_view browse_name) {
    const scada::NodeId placeholder_id{next_placeholder_id_++,
                                       scada::NamespaceIndexes::SCADA};
    AddStaticNode<scada::GenericObject>(
        placeholder_id, std::string{browse_name}, scada::LocalizedText{});
    scada::AddReference(*this, scada::id::Organizes, parent_type,
                        placeholder_id);
    scada::AddReference(*this, scada::NodeId{scada::id::HasTypeDefinition},
                        placeholder_id, createable_type);
    scada::AddReference(
        *this, scada::NodeId{scada::id::HasModellingRule}, placeholder_id,
        scada::NodeId{scada::id::ModellingRule_OptionalPlaceholder});
  }

  scada::NumericId next_placeholder_id_ = 90000;
  StandardAddressSpace standard_address_space_{*this};
};

}  // namespace scada_test
