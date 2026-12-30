#include "common/tag_address.h"

#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scada {
namespace {

std::string Trimmed(std::string_view text) {
  const size_t begin = text.find_first_not_of(' ');
  if (begin == std::string_view::npos)
    return {};
  return std::string{
      text.substr(begin, text.find_last_not_of(' ') - begin + 1)};
}

// Removes and returns `text` up to `delimiter`, or all of it.
std::string TakeUntil(std::string& text, char delimiter) {
  const size_t end = text.find(delimiter);
  std::string taken = Trimmed(std::string_view{text}.substr(0, end));
  text.erase(0, end == std::string::npos ? end : end + 1);
  return taken;
}

// The cases the web client's test reads too, so the two agree.
TEST(TagAddressIndexTest, SharedCases) {
  std::ifstream file{TAG_ADDRESS_CASES_FILE};
  ASSERT_TRUE(file) << TAG_ADDRESS_CASES_FILE;
  int count = 0;
  for (std::string line; std::getline(file, line);) {
    if (line.empty() || line.starts_with('#'))
      continue;
    SCOPED_TRACE(line);
    const std::string address = TakeUntil(line, '|');
    const std::string expected = TakeUntil(line, '|');

    std::vector<std::string> aliases;
    ShortNames short_names;
    while (!Trimmed(line).empty()) {
      const std::string entry = TakeUntil(line, ';');
      const size_t assign = entry.find("]:=");
      if (assign == std::string::npos) {
        aliases.push_back(entry);
        continue;
      }
      short_names.Add(entry.substr(1, assign - 1), entry.substr(assign + 3));
    }

    TagAddressIndex index{std::move(short_names)};
    for (const std::string& alias : aliases) {
      const size_t equals = alias.find_last_of('=');
      ASSERT_NE(equals, std::string::npos);
      index.Add(
          alias.substr(0, equals),
          NodeId{static_cast<NumericId>(std::stoi(alias.substr(equals + 1))),
                 1});
    }

    const TagAddressIndex::Match match = index.Find(address);
    const std::string found = match.ambiguous ? "many"
                              : match.node_id.is_null()
                                  ? "none"
                                  : std::to_string(match.node_id.numeric_id());
    EXPECT_EQ(found, expected);
    ++count;
  }
  EXPECT_GT(count, 30);
}

TEST(TagAddressIndexTest, AnEmptyAliasIsNoAlias) {
  TagAddressIndex index;
  index.Add("", NodeId{1, 1});
  index.Add("{}", NodeId{1, 1});
  EXPECT_EQ(index.size(), 0u);
}

}  // namespace
}  // namespace scada
