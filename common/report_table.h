#pragma once

#include "scada/date_time.h"
#include "scada/node_id.h"
#include "scada/status_or.h"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scada {

// What a report's `LastRunStatus` reads while a run is in progress and after
// one that stored its result. Any other text says why the last run failed, and
// an empty one that there was none (common/model/nodesets/history.xml).
inline constexpr std::string_view kReportRunning = "Running";
inline constexpr std::string_view kReportSucceeded = "OK";

// An instant together with the offset of the clock it is shown by, so that a
// report reads the same wherever it is opened.
struct ReportTime {
  bool operator==(const ReportTime&) const = default;

  Time time = kNullTime;
  // How far the report's clock is ahead of UTC at `time`; whole minutes.
  std::chrono::seconds utc_offset{0};
};

// Writes `time` as RFC 3339, "2026-12-01T00:00:00+03:00"
// (https://www.rfc-editor.org/rfc/rfc3339#section-5.6).
std::string FormatReportTime(const ReportTime& time);

// Reads what FormatReportTime writes; nullopt for anything else.
std::optional<ReportTime> ParseReportTime(std::string_view text);

// The clock reading of `time` as "2026-12-01 00:00", for display.
std::string FormatReportClock(const ReportTime& time);

// A finished scheduled report: what the historian stores and serves as one
// CSV document, and what a client draws in its Summary view.
struct ReportTable {
  // One reported object over one period.
  struct Column {
    bool operator==(const Column&) const = default;

    // The object's name when the report was built.
    std::u16string title;
    NodeId node_id;
    // Where the period this column reads begins: the report's own, or the
    // earlier one it is compared with.
    ReportTime period_start;
  };

  struct Row {
    bool operator==(const Row&) const = default;

    // Where the row's interval begins.
    ReportTime time;
    // One value per column; empty where nothing was recorded.
    std::vector<std::optional<double>> values;
  };

  bool operator==(const ReportTable&) const = default;

  // Whether `column` shows the earlier period and not the report's own.
  bool IsComparison(const Column& column) const {
    return column.period_start != period_start;
  }

  std::u16string name;
  ReportTime period_start;
  ReportTime period_end;
  // IANA name of the zone the report is built in.
  std::string time_zone;
  // The catalog key of the function, as the Summary's menu has it: "Average",
  // "Time Average", "Consumption"...
  std::string function;
  std::chrono::minutes interval{0};
  std::vector<Column> columns;
  std::vector<Row> rows;
};

// Writes `table` as UTF-8 CSV (RFC 4180,
// https://www.rfc-editor.org/rfc/rfc4180). Leading rows name the report, its
// period and how it was built; then come a heading and one row per interval.
std::string WriteReportCsv(const ReportTable& table);

// Reads what WriteReportCsv writes. The text comes from a server, so anything
// malformed is answered with Bad_CantParseString.
StatusOr<ReportTable> ParseReportCsv(const std::string& csv);

}  // namespace scada
