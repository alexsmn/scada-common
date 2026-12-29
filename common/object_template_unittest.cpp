#include "common/object_template.h"

#include "model/node_id_util.h"

#include <gmock/gmock.h>

using namespace testing;

namespace scada {
namespace {

const TemplateParameters kParameters{.name = "Pump 1",
                                     .device = "MODBUS_DEVICES.3",
                                     .address = 100};

std::string Expand(std::string_view text,
                   const TemplateParameters& parameters = kParameters) {
  auto result = ExpandTemplateText(text, parameters);
  return result.ok() ? *result : "error";
}

TEST(ObjectTemplate, FillsInPlaceholdersAndKeepsFormulaBraces) {
  EXPECT_EQ(Expand("{name}: current"), "Pump 1: current");
  EXPECT_EQ(Expand("{{device}!HOLDREG:INT16:{address+2}}"),
            "{MODBUS_DEVICES.3!HOLDREG:INT16:102}");
  EXPECT_EQ(Expand("{address}"), "100");
  // Not placeholders: a formula's own operand, and an unpaired brace.
  EXPECT_EQ(Expand("{TIT.5} * 2 {"), "{TIT.5} * 2 {");
  // What a parameter contains is not expanded again.
  EXPECT_EQ(Expand("{name}", {.name = "{device}"}), "{device}");
}

TEST(ObjectTemplate, RefusesWhatItCannotFillIn) {
  EXPECT_EQ(ExpandTemplateText("{device}", {}).status().code(),
            StatusCode::Bad_WrongCallArguments);
  EXPECT_EQ(ExpandTemplateText("{address+1}", {}).status().code(),
            StatusCode::Bad_WrongCallArguments);
  for (const char* text :
       {"{address-1}", "{address+}", "{address+-1}", "{address+x}",
        "{address+1", "{address+9223372036854775807}"}) {
    EXPECT_EQ(ExpandTemplateText(text, kParameters).status().code(),
              StatusCode::Bad_CantParseString)
        << text;
  }
}

TEST(ObjectTemplate, ParametersRoundTrip) {
  const auto read =
      ParseTemplateParameters(FormatTemplateParameters(kParameters));
  ASSERT_TRUE(read.ok());
  EXPECT_EQ(*read, kParameters);
  EXPECT_EQ(*ParseTemplateParameters(""), TemplateParameters{});
  for (const char* text : {"[]", "{\"address\":\"1\"}", "{\"x\":1}", "{"}) {
    EXPECT_FALSE(ParseTemplateParameters(text).ok()) << text;
  }
}

TEST(ObjectTemplate, SettingsRoundTrip) {
  const TemplateSettings settings{{"LimitHi", "12.5"}, {"Alias", "\"quoted\""}};
  EXPECT_EQ(*ParseTemplateSettings(FormatTemplateSettings(settings)), settings);
  EXPECT_THAT(*ParseTemplateSettings(""), IsEmpty());
  EXPECT_FALSE(ParseTemplateSettings("{\"LimitHi\":12.5}").ok());
}

TEST(ObjectTemplate, ReadsValuesOfTheSettingsType) {
  EXPECT_EQ(*ParseTemplateValue("true", Variant::BOOL), Variant{true});
  EXPECT_EQ(*ParseTemplateValue("12.5", Variant::DOUBLE), Variant{12.5});
  EXPECT_EQ(*ParseTemplateValue("7", Variant::INT32), Variant{Int32{7}});
  EXPECT_EQ(*ParseTemplateValue("a", Variant::STRING), Variant{String{"a"}});
  EXPECT_EQ(*ParseTemplateValue("TS_PARAMS.3", Variant::NODE_ID),
            Variant{NodeIdFromScadaString("TS_PARAMS.3")});
  EXPECT_TRUE(ParseTemplateValue("", Variant::DOUBLE)->is_null());
  EXPECT_FALSE(ParseTemplateValue("yes", Variant::BOOL).ok());
  EXPECT_FALSE(ParseTemplateValue("12,5", Variant::DOUBLE).ok());
  EXPECT_FALSE(ParseTemplateValue("3000000000", Variant::INT32).ok());
  EXPECT_FALSE(ParseTemplateValue("x", Variant::EXTENSION_OBJECT).ok());
}

}  // namespace
}  // namespace scada
