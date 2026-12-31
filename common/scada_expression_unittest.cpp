#include "common/scada_expression.h"

#include <gmock/gmock.h>

#include <cstddef>
#include <string>

TEST(ScadaExpression, IsSingleName) {
  std::string name;
  EXPECT_TRUE(ScadaExpression::IsSingleName("{%^@sdg#$%#DgaAS$#@}", name));
}

TEST(ScadaExpression, Function) {
  ScadaExpression expression;
  ASSERT_TRUE(expression.ParseStatus("or(TIT.1, TIT.2)"));
  EXPECT_EQ(static_cast<size_t>(2), expression.items.size());
  EXPECT_EQ("TIT.1", expression.items[0].name);
  EXPECT_EQ("TIT.2", expression.items[1].name);
  expression.items[0].value = scada::DataValue{1, {}, {}, {}};
  expression.items[1].value = scada::DataValue{1, {}, {}, {}};
  EXPECT_EQ(scada::Variant{1.0}, expression.CalculateStatus());
}

TEST(ScadaExpression, MalformedFormulaFailsToParse) {
  for (const char* formula :
       {"", " ", "1 + ", "1 + )", ")", "(1", "1.2.3", "\"a", "{TIT.1",
        "TIT.1 +", "TIT.1 TIT.2", "nofunction(1)", "abs(1, 2)", "min()", "#"}) {
    ScadaExpression expression;
    EXPECT_EQ(scada::StatusCode::Bad_CantParseString,
              expression.ParseStatus(formula).code())
        << formula;
    EXPECT_TRUE(expression.items.empty()) << formula;
  }
}

TEST(ScadaExpression, NoNumberIsAnError) {
  for (const char* formula :
       {"TIT.1", "TIT.1 + 1", "1 - TIT.1", "TIT.1 ^ 2", "-TIT.1", "!TIT.1",
        "1 < TIT.1", "sin(TIT.1)", "atan2(1, TIT.1)", "if(TIT.1, 1, 2)",
        "or(0, TIT.1)", "and(TIT.1, 1)", "max(1, TIT.1)", "(TIT.1 * 2) = 3"}) {
    ScadaExpression expression;
    ASSERT_TRUE(expression.ParseStatus(formula)) << formula;
    expression.items[0].value = scada::DataValue{"text", {}, {}, {}};
    EXPECT_EQ(scada::StatusCode::Bad,
              expression.CalculateStatus().status().code())
        << formula;
  }
}

// Formula text comes from users and configuration; one too deep to evaluate is
// refused like any other malformed formula instead of exhausting the stack.
TEST(ScadaExpression, TooDeepFormulaFailsToParse) {
  constexpr std::size_t kHuge = 1000000;

  ScadaExpression expression;
  EXPECT_EQ(scada::StatusCode::Bad_CantParseString,
            expression
                .ParseStatus(std::string(kHuge, '(') + "TIT.1" +
                             std::string(kHuge, ')'))
                .code());

  std::string chain = "TIT.1";
  for (std::size_t i = 0; i < kHuge; ++i)
    chain += "+1";
  EXPECT_EQ(scada::StatusCode::Bad_CantParseString,
            expression.ParseStatus(chain).code());
  EXPECT_TRUE(expression.items.empty());

  // The expression stays usable.
  ASSERT_TRUE(expression.ParseStatus("TIT.1+1"));
  expression.items[0].value = scada::DataValue{1, {}, {}, {}};
  EXPECT_EQ(scada::Variant{2.0}, expression.CalculateStatus());
}
