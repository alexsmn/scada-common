#include "common/report_table.h"

#include "base/csv_reader.h"
#include "base/csv_writer.h"
#include "base/utf_convert.h"
#include "model/node_id_util.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <format>
#include <map>
#include <sstream>

namespace scada {

namespace {

using std::chrono::seconds;
using std::chrono::sys_seconds;

// The first cell of each leading row. They are part of the format: a client
// finds a field by its key, whatever language the report is read in.
constexpr std::string_view kNameKey = "Report";
constexpr std::string_view kPeriodStartKey = "Period start";
constexpr std::string_view kPeriodEndKey = "Period end";
constexpr std::string_view kTimeZoneKey = "Time zone";
constexpr std::string_view kFunctionKey = "Function";
constexpr std::string_view kIntervalKey = "Interval, min";
constexpr std::string_view kItemsKey = "Objects";
constexpr std::string_view kColumnStartKey = "Read from";
constexpr std::string_view kHeadingKey = "Time";

constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";

// Reads all of `text` as a number. Digits only: from_chars accepts a minus
// sign, which no field of a time may carry.
std::optional<int> ParseDigits(std::string_view text) {
  int value = 0;
  for (char c : text) {
    if (c < '0' || c > '9')
      return std::nullopt;
    value = value * 10 + (c - '0');
  }
  return text.empty() ? std::nullopt : std::optional{value};
}

std::optional<double> ParseDouble(const std::string& text) {
  // Apple's libc++ has no from_chars for floating point.
  std::istringstream stream{text};
  stream.imbue(std::locale::classic());
  double value = 0;
  stream >> value;
  if (stream.fail() || stream.peek() != std::istringstream::traits_type::eof())
    return std::nullopt;
  return value;
}

std::tm ToClock(const ReportTime& time) {
  const sys_seconds local =
      std::chrono::floor<seconds>(time.time) + time.utc_offset;
  const std::chrono::sys_days day =
      std::chrono::floor<std::chrono::days>(local);
  const std::chrono::year_month_day date{day};
  const std::chrono::hh_mm_ss clock{local - day};
  std::tm result{};
  result.tm_year = static_cast<int>(date.year());
  result.tm_mon = static_cast<int>(static_cast<unsigned>(date.month()));
  result.tm_mday = static_cast<int>(static_cast<unsigned>(date.day()));
  result.tm_hour = static_cast<int>(clock.hours().count());
  result.tm_min = static_cast<int>(clock.minutes().count());
  result.tm_sec = static_cast<int>(clock.seconds().count());
  return result;
}

// Writes one leading row: its key, then its values.
void WriteFieldRow(CsvWriter& writer,
                   std::string_view key,
                   std::string_view value) {
  writer.StartRow();
  writer.WriteCell(key);
  writer.WriteCell(value);
}

// The cells of one record after its first.
std::vector<std::u16string> ReadCells(CsvReader& reader) {
  std::vector<std::u16string> cells;
  std::u16string cell;
  while (reader.NextCell(cell))
    cells.push_back(cell);
  return cells;
}

// The leading rows by key, up to the heading, whose cells go to `heading`.
using Fields = std::map<std::string, std::vector<std::u16string>, std::less<>>;

bool ReadFields(CsvReader& reader,
                Fields& fields,
                std::vector<std::u16string>& heading) {
  while (reader.NextRow()) {
    std::u16string key16;
    if (!reader.NextCell(key16))
      return false;
    const std::string key = UtfConvert<char>(key16);
    std::vector<std::u16string> cells = ReadCells(reader);
    if (key == kHeadingKey) {
      heading = std::move(cells);
      return true;
    }
    fields.insert_or_assign(key, std::move(cells));
  }
  return false;
}

// The single value of the leading row `key`, or nullopt when it is missing.
std::optional<std::u16string> GetField(const Fields& fields,
                                       std::string_view key) {
  auto i = fields.find(key);
  if (i == fields.end() || i->second.size() != 1)
    return std::nullopt;
  return i->second.front();
}

std::optional<ReportTime> GetTimeField(const Fields& fields,
                                       std::string_view key) {
  const std::optional<std::u16string> text = GetField(fields, key);
  return text ? ParseReportTime(UtfConvert<char>(*text)) : std::nullopt;
}

// Fills `columns` from the heading and the two rows that describe it.
bool ParseColumns(const Fields& fields,
                  std::vector<std::u16string> heading,
                  std::vector<ReportTable::Column>& columns) {
  auto items = fields.find(kItemsKey);
  auto starts = fields.find(kColumnStartKey);
  if (items == fields.end() || starts == fields.end() ||
      items->second.size() != heading.size() ||
      starts->second.size() != heading.size()) {
    return false;
  }
  for (size_t i = 0; i < heading.size(); ++i) {
    const std::optional<ReportTime> start =
        ParseReportTime(UtfConvert<char>(starts->second[i]));
    if (!start)
      return false;
    columns.push_back(
        {.title = std::move(heading[i]),
         .node_id = NodeIdFromScadaString(UtfConvert<char>(items->second[i])),
         .period_start = *start});
  }
  return true;
}

// Reads one data record into `row`, which has `column_count` values.
bool ParseRow(CsvReader& reader, size_t column_count, ReportTable::Row& row) {
  std::u16string cell;
  if (!reader.NextCell(cell))
    return false;
  const std::optional<ReportTime> time =
      ParseReportTime(UtfConvert<char>(cell));
  if (!time)
    return false;
  row.time = *time;

  const std::vector<std::u16string> cells = ReadCells(reader);
  if (cells.size() != column_count)
    return false;
  for (const std::u16string& text : cells) {
    if (text.empty()) {
      row.values.push_back(std::nullopt);
      continue;
    }
    const std::optional<double> value = ParseDouble(UtfConvert<char>(text));
    if (!value)
      return false;
    row.values.push_back(value);
  }
  return true;
}

}  // namespace

std::string FormatReportTime(const ReportTime& time) {
  const std::tm clock = ToClock(time);
  const int offset = static_cast<int>(
      std::chrono::duration_cast<std::chrono::minutes>(time.utc_offset)
          .count());
  return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}{}{:02}:{:02}",
                     clock.tm_year, clock.tm_mon, clock.tm_mday, clock.tm_hour,
                     clock.tm_min, clock.tm_sec, offset < 0 ? '-' : '+',
                     std::abs(offset) / 60, std::abs(offset) % 60);
}

std::optional<ReportTime> ParseReportTime(std::string_view text) {
  constexpr std::string_view kPattern = "dddd-dd-ddTdd:dd:ddsdd:dd";
  if (text.size() != kPattern.size())
    return std::nullopt;
  for (size_t i = 0; i < text.size(); ++i) {
    const char expected = kPattern[i];
    if (expected == 'd' || expected == 's')
      continue;
    if (text[i] != expected)
      return std::nullopt;
  }
  const char sign = text[19];
  if (sign != '+' && sign != '-')
    return std::nullopt;

  const std::optional<int> year = ParseDigits(text.substr(0, 4));
  const std::optional<int> month = ParseDigits(text.substr(5, 2));
  const std::optional<int> day = ParseDigits(text.substr(8, 2));
  const std::optional<int> hour = ParseDigits(text.substr(11, 2));
  const std::optional<int> minute = ParseDigits(text.substr(14, 2));
  const std::optional<int> second = ParseDigits(text.substr(17, 2));
  const std::optional<int> offset_hour = ParseDigits(text.substr(20, 2));
  const std::optional<int> offset_minute = ParseDigits(text.substr(23, 2));
  if (!year || !month || !day || !hour || !minute || !second || !offset_hour ||
      !offset_minute || *hour > 23 || *minute > 59 || *second > 59 ||
      *offset_hour > 23 || *offset_minute > 59) {
    return std::nullopt;
  }

  // Years outside these do not fit the 100 ns clock a Time counts in.
  const std::chrono::year_month_day date{std::chrono::year{*year},
                                         std::chrono::month(*month),
                                         std::chrono::day(*day)};
  if (!date.ok() || *year < 1700 || *year > 9999)
    return std::nullopt;

  seconds offset =
      std::chrono::hours{*offset_hour} + std::chrono::minutes{*offset_minute};
  if (sign == '-')
    offset = -offset;
  const sys_seconds utc =
      std::chrono::sys_days{date} + std::chrono::hours{*hour} +
      std::chrono::minutes{*minute} + seconds{*second} - offset;
  return ReportTime{.time = std::chrono::time_point_cast<Time::duration>(utc),
                    .utc_offset = offset};
}

std::string FormatReportClock(const ReportTime& time) {
  const std::tm clock = ToClock(time);
  return std::format("{:04}-{:02}-{:02} {:02}:{:02}", clock.tm_year,
                     clock.tm_mon, clock.tm_mday, clock.tm_hour, clock.tm_min);
}

std::string WriteReportCsv(const ReportTable& table) {
  std::ostringstream stream;
  CsvWriter writer{stream};

  writer.StartRow();
  writer.WriteCell(kNameKey);
  writer.WriteCell(table.name);
  WriteFieldRow(writer, kPeriodStartKey, FormatReportTime(table.period_start));
  WriteFieldRow(writer, kPeriodEndKey, FormatReportTime(table.period_end));
  WriteFieldRow(writer, kTimeZoneKey, table.time_zone);
  WriteFieldRow(writer, kFunctionKey, table.function);
  WriteFieldRow(writer, kIntervalKey, std::to_string(table.interval.count()));

  writer.StartRow();
  writer.WriteCell(kItemsKey);
  for (const ReportTable::Column& column : table.columns)
    writer.WriteCell(NodeIdToScadaString(column.node_id));
  writer.StartRow();
  writer.WriteCell(kColumnStartKey);
  for (const ReportTable::Column& column : table.columns)
    writer.WriteCell(FormatReportTime(column.period_start));

  writer.StartRow();
  writer.WriteCell(kHeadingKey);
  for (const ReportTable::Column& column : table.columns)
    writer.WriteCell(column.title);

  for (const ReportTable::Row& row : table.rows) {
    writer.StartRow();
    writer.WriteCell(FormatReportTime(row.time));
    for (const std::optional<double>& value : row.values) {
      // CSV has no spelling for infinity or NaN that a spreadsheet reads.
      if (value && std::isfinite(*value))
        writer.WriteCell(std::format("{}", *value));
      else
        writer.SkipCell();
    }
  }
  return std::move(stream).str();
}

StatusOr<ReportTable> ParseReportCsv(const std::string& csv) {
  std::istringstream stream{csv.starts_with(kByteOrderMark)
                                ? csv.substr(kByteOrderMark.size())
                                : csv};
  CsvReader reader{stream};

  Fields fields;
  std::vector<std::u16string> heading;
  if (!ReadFields(reader, fields, heading))
    return StatusCode::Bad_CantParseString;

  const std::optional<std::u16string> name = GetField(fields, kNameKey);
  const std::optional<ReportTime> start = GetTimeField(fields, kPeriodStartKey);
  const std::optional<ReportTime> end = GetTimeField(fields, kPeriodEndKey);
  const std::optional<std::u16string> time_zone =
      GetField(fields, kTimeZoneKey);
  const std::optional<std::u16string> function = GetField(fields, kFunctionKey);
  const std::optional<std::u16string> interval_text =
      GetField(fields, kIntervalKey);
  if (!name || !start || !end || !time_zone || !function || !interval_text)
    return StatusCode::Bad_CantParseString;

  const std::string interval_utf8 = UtfConvert<char>(*interval_text);
  int interval = 0;
  const auto [parsed_to, error] =
      std::from_chars(interval_utf8.data(),
                      interval_utf8.data() + interval_utf8.size(), interval);
  if (error != std::errc{} ||
      parsed_to != interval_utf8.data() + interval_utf8.size()) {
    return StatusCode::Bad_CantParseString;
  }

  ReportTable table{.name = *name,
                    .period_start = *start,
                    .period_end = *end,
                    .time_zone = UtfConvert<char>(*time_zone),
                    .function = UtfConvert<char>(*function),
                    .interval = std::chrono::minutes{interval}};
  if (!ParseColumns(fields, std::move(heading), table.columns))
    return StatusCode::Bad_CantParseString;

  while (reader.NextRow()) {
    ReportTable::Row row;
    if (!ParseRow(reader, table.columns.size(), row))
      return StatusCode::Bad_CantParseString;
    table.rows.push_back(std::move(row));
  }
  return table;
}

}  // namespace scada
