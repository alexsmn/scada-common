#include "vidicon/data_point_address.h"

#include <gmock/gmock.h>

using namespace testing;

namespace scada::vidicon {

TEST(DataPointAddress, ParseOpcDaAddress) {
  EXPECT_EQ(
      ParseDataPointAddress(LR"(VIDICON.Share.1\Северная.ТС.ВВ-10 ввод s3)"),
      DataPointAddress{.opc_address =
                           LR"(VIDICON.Share.1\Северная.ТС.ВВ-10 ввод s3)"});
}

TEST(DataPointAddress, ParseOpcAeAddress) {
  EXPECT_EQ(
      ParseDataPointAddress(LR"(AE:VIDICON.Share.1\Северная.ТС.ВВ-10 ввод s3)"),
      std::nullopt);
}

TEST(DataPointAddress, ParseVidiconAddress) {
  EXPECT_EQ(ParseDataPointAddress(L"CF:456"),
            DataPointAddress{.object_id = 456});
}

}  // namespace scada::vidicon
