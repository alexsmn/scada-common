#include "common/report_table.h"

#include <gtest/gtest.h>

namespace scada {
namespace {

using namespace std::chrono_literals;

ReportTime MakeTime(std::string_view text) {
  const std::optional<ReportTime> time = ParseReportTime(text);
  EXPECT_TRUE(time) << text;
  return time.value_or(ReportTime{});
}

ReportTable MakeTable() {
  const ReportTime start = MakeTime("2026-11-01T00:00:00+03:00");
  const ReportTime earlier = MakeTime("2026-10-01T00:00:00+03:00");
  return {.name = u"\u0421\u0443\u0442\u043a\u0438, \"A\"\nB",
          .period_start = start,
          .period_end = MakeTime("2026-11-03T00:00:00+03:00"),
          .time_zone = "Europe/Moscow",
          .function = "Average",
          .interval = 24h,
          .columns = {{.title = u"Flow, m3",
                       .node_id = NodeId{5, 2},
                       .period_start = start},
                      {.title = u"Flow, m3",
                       .node_id = NodeId{5, 2},
                       .period_start = earlier}},
          .rows = {{.time = start, .values = {1.5, std::nullopt}},
                   {.time = MakeTime("2026-11-02T00:00:00+03:00"),
                    .values = {-0.1, 1e300}}}};
}

TEST(ReportTableTest, CsvReadsBackAsWritten) {
  const ReportTable table = MakeTable();
  const StatusOr<ReportTable> parsed = ParseReportCsv(WriteReportCsv(table));
  ASSERT_TRUE(parsed.ok()) << parsed.status();
  EXPECT_EQ(*parsed, table);
  EXPECT_FALSE(parsed->IsComparison(parsed->columns[0]));
  EXPECT_TRUE(parsed->IsComparison(parsed->columns[1]));
}

TEST(ReportTableTest, ReportWithoutObjectsOrRowsReadsBack) {
  ReportTable table = MakeTable();
  table.rows.clear();
  EXPECT_EQ(*ParseReportCsv(WriteReportCsv(table)), table);
}

// The text comes from a server, so damage is an answer and not a crash.
TEST(ReportTableTest, TruncatedCsvNeverPanics) {
  const std::string csv = WriteReportCsv(MakeTable());
  for (size_t size = 0; size < csv.find("Time,"); ++size)
    EXPECT_FALSE(ParseReportCsv(csv.substr(0, size)).ok()) << size;
  for (size_t size = 0; size < csv.size(); ++size)
    std::ignore = ParseReportCsv(csv.substr(0, size));
}

TEST(ReportTableTest, RowOfAnotherWidthIsRejected) {
  EXPECT_FALSE(ParseReportCsv(WriteReportCsv(MakeTable()) + ",7").ok());
}

TEST(ReportTableTest, TimeKeepsItsOffset) {
  const ReportTime time = MakeTime("2026-07-01T08:30:15-04:30");
  EXPECT_EQ(time.utc_offset, -(4h + 30min));
  EXPECT_EQ(FormatReportTime(time), "2026-07-01T08:30:15-04:30");
  EXPECT_EQ(FormatReportClock(time), "2026-07-01 08:30");
  EXPECT_EQ(time.time, MakeTime("2026-07-01T13:00:15+00:00").time);
}

TEST(ReportTableTest, MalformedTimesAreRejected) {
  for (std::string_view text :
       {"", "2026-07-01", "2026-13-01T00:00:00+00:00",
        "2026-02-30T00:00:00+00:00", "2026-07-01T24:00:00+00:00",
        "2026-07-01T00:00:00Z", "2026-07-01T00:00:00 00:00",
        "2026-07-01T-1:00:00+00:00", "0001-07-01T00:00:00+00:00"}) {
    EXPECT_FALSE(ParseReportTime(text)) << text;
  }
}

}  // namespace
}  // namespace scada
