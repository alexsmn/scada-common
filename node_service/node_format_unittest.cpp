#include "node_service/node_format.h"

#include "address_space/address_space_impl2.h"
#include "address_space/address_space_util.h"
#include "address_space/address_space_xml.h"
#include "address_space/generic_node_factory.h"
#include "address_space/node_format.h"
#include "address_space/node_utils.h"
#include "common/format.h"
#include "common/node_state.h"
#include "model/data_items_node_ids.h"
#include "model/namespaces.h"
#include "model/static_nodesets.h"
#include "node_service/test/create_test_node_service.h"
#include "scada/standard_node_ids.h"

#include <gmock/gmock.h>

using namespace testing;

namespace {

namespace di = scada::data_items::id;

// An analog item of its own format `0.####`, in kW, in the address space the
// nodesets declare.
class AnalogItemFormatTest : public Test {
 protected:
  AnalogItemFormatTest() {
    EXPECT_TRUE(scada::LoadStaticAddressSpace(
        scada::GetScadaStaticNodesetSourcePaths(), space_, factory_));
    Create({.node_id = kItem,
            .node_class = scada::NodeClass::Variable,
            .type_definition_id = di::AnalogItemType,
            .parent_id = di::DataItems,
            .reference_type_id = scada::id::Organizes,
            .attributes = {.browse_name = "Power", .display_name = u"Power"}});
    SetProperty(kItem, di::AnalogItemType_DisplayFormat,
                scada::String{"0.####"});
    SetProperty(kItem, di::AnalogItemType_EngineeringUnits,
                scada::LocalizedText{u"kW"});
  }

  void Create(const scada::NodeState& node_state) {
    ASSERT_TRUE(factory_.CreateNode(node_state).first);
  }

  void SetProperty(const scada::NodeId& node_id,
                   const scada::NodeId& property_id,
                   scada::Variant value) {
    ASSERT_TRUE(scada::SetPropertyValue(*space_.GetMutableNode(node_id),
                                        property_id, std::move(value)));
  }

  // Gives the item a shared format of `decimals` places.
  void UseSharedFormat(scada::Int32 decimals) {
    Create({.node_id = kFormat,
            .node_class = scada::NodeClass::Object,
            .type_definition_id = di::AnalogFormatType,
            .parent_id = di::AnalogFormats,
            .reference_type_id = scada::id::Organizes,
            .attributes = {.browse_name = "Rough", .display_name = u"Rough"}});
    SetProperty(kFormat, di::AnalogFormatType_Decimals, decimals);
    scada::AddReference(space_, di::HasAnalogFormat, kItem, kFormat);
  }

  // The value as the Qt client shows it.
  std::u16string ClientText(double value) {
    const auto service = node_service::test::CreateTestNodeService(space_);
    return FormatValue(service->GetNode(kItem), value, {}, FORMAT_UNITS);
  }

  // The value as the address space itself words it.
  std::u16string ServerText(double value) {
    return scada::FormatValue(*space_.GetNode(kItem), value, {}, FORMAT_UNITS);
  }

  static constexpr scada::NodeId kItem{1, scada::NamespaceIndexes::TIT};
  static constexpr scada::NodeId kFormat{
      1, scada::NamespaceIndexes::ANALOG_FORMAT};

  AddressSpaceImpl2 space_;
  GenericNodeFactory factory_{space_, /*create_properties=*/true};
};

TEST_F(AnalogItemFormatTest, WithoutASharedFormatItsOwnOneIsUsed) {
  EXPECT_EQ(ClientText(12.34567), u"12.3457 kW");
  EXPECT_EQ(ServerText(12.34567), u"12.3457 kW");
}

TEST_F(AnalogItemFormatTest, ASharedFormatGoesBeforeItsOwn) {
  UseSharedFormat(1);
  EXPECT_EQ(ClientText(12.34567), u"12.3 kW");
  EXPECT_EQ(ServerText(12.34567), u"12.3 kW");
  // Exactly that many places, zeros included.
  EXPECT_EQ(ClientText(12), u"12.0 kW");
}

TEST_F(AnalogItemFormatTest, ASharedFormatOfNoPlacesShowsWholeNumbers) {
  UseSharedFormat(0);
  EXPECT_EQ(ClientText(12.34567), u"12 kW");
  EXPECT_EQ(ServerText(12.34567), u"12 kW");
}

}  // namespace
