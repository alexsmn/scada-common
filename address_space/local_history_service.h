#pragma once

#include "base/time/time.h"
#include "scada/co_result.h"
#include "scada/event.h"
#include "scada/history_service.h"
#include "scada/node_id.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace boost::json {
class value;
}

namespace scada {

// In-memory HistoryService backed by a static table of per-node base values
// (each synthesized into one fixed raw-history series, which every raw read
// slices) and a fixed list of events.
//
// The table is the whole truth: a raw read for a node with no registered
// profile returns no values rather than inventing a series, so a consumer can
// never render a trend for data the fixture never described.
//
// Intended for tests, demos, and screenshot tooling that need a SCADA back-end
// driven by static data rather than a real server.
class LocalHistoryService : public HistoryService {
 public:
  LocalHistoryService();
  ~LocalHistoryService() override;

  // Registers `node_id` as having history: a series around `base_value`
  // sampled every kRawSampleStep over the kRawSeriesSpan before "now" (see
  // SetNowOverride). A raw read returns the samples of that one series that
  // fall inside its window, so overlapping reads always agree.
  // The standard deviation defaults to 5% of |base_value|; pass `noise_stddev`
  // to override it with an absolute value. An explicit override lets a node
  // with a narrow engineering-unit range (e.g. grid frequency at 50 Hz within
  // [49.95, 50.05]) synthesize a series that stays inside that band instead of
  // overshooting it.
  void SetRawProfile(const NodeId& node_id,
                     double base_value,
                     std::optional<double> noise_stddev = std::nullopt);

  // Gives `node_id` exactly the stored `values`, oldest first, in place of a
  // synthesized series: for history that is not a number, such as the results
  // of a scheduled report.
  void SetRawValues(const NodeId& node_id, std::vector<DataValue> values);

  void AddEvent(Event event);

  // Freezes the service's notion of "now". Event timestamps and the end of
  // synthesized raw series anchor to `now` instead of the wall clock, which
  // keeps rendered timestamps stable across runs (screenshot generation
  // depends on this). Call before LoadFromJson; a null Time restores the
  // wall clock.
  void SetNowOverride(scada::Time now);

  // Answers whether a node exists in the caller's address space. See
  // LoadFromJson.
  using NodeExistsPredicate = std::function<bool(const NodeId&)>;

  // Populates raw profiles from `nodes` and events from `events` of a
  // screenshot-style JSON document. Events are timestamped at load time as
  // `now - hours_ago * 1h`. An optional top-level `now` key ("YYYY-MM-DD
  // HH:MM:SS", local time) applies SetNowOverride before timestamping. A node
  // may carry an optional `history_stddev` (absolute standard deviation of the
  // synthesized raw series); it overrides the default 5%-of-|base_value| noise.
  // An event may carry an optional `event_type` (an NS0 numeric id),
  // `acknowledged` (default true) and `user_id` (its actor, a scada node id
  // string such as "USER.3").
  //
  // Pass `node_exists` when the document's `nodes` array can name nodes the
  // caller never created (the screenshot fixture, for instance, can only build
  // a node that its `tree` gives a parent). Without it, such a node still gets
  // a synthesized series, so a consumer reads a plausible trend for a node
  // that does not exist — fabricated data of exactly the kind the "no data"
  // quality mark exists to prevent. Nodes the predicate rejects get no
  // profile, so a raw read for them comes back empty.
  void LoadFromJson(const boost::json::value& root,
                    const NodeExistsPredicate& node_exists = {});

  // HistoryService
  CoStatusOr<HistoryReadRawResult> HistoryReadRaw(
      scada::ServiceContext context,
      HistoryReadRawDetails details) override;
  CoStatusOr<HistoryReadEventsResult> HistoryReadEvents(
      ServiceContext context,
      NodeId node_id,
      scada::Time from,
      scada::Time to,
      EventFilter filter) override;

 private:
  // An event's `severity`, which a fixture may write either as one of the
  // three band literals ("normal" / "warning" / "critical") or as a raw OPC UA
  // severity number in 1..1000. The numeric form exists because the band
  // literals only reach three of the thousand values, so a fixture could not
  // express a severity that sits deliberately between them.
  static UInt32 ParseSeverity(const boost::json::value& value);
  scada::Time Now() const;

  // Spacing of the synthesized raw series, how far back it reaches, how far
  // apart its interpolation knots are, and the per-sample jitter as a fraction
  // of the profile's standard deviation. kRawKnotStep must be a whole multiple
  // of kRawSampleStep.
  static constexpr scada::Duration kRawSampleStep = std::chrono::minutes{5};
  static constexpr scada::Duration kRawSeriesSpan = std::chrono::hours{24};
  static constexpr scada::Duration kRawKnotStep = std::chrono::minutes{30};
  static constexpr double kRawJitterRatio = 0.35;

  HistoryReadRawResult ReadRaw(HistoryReadRawDetails details) const;
  HistoryReadEventsResult ReadEvents(NodeId node_id,
                                     scada::Time from,
                                     scada::Time to,
                                     EventFilter filter) const;

  // Synthesized raw-history profile for a node: the series mean and,
  // optionally, an explicit absolute standard deviation (falls back to 5% of
  // |base_value|).
  struct RawProfile {
    double base_value = 0.0;
    std::optional<double> noise_stddev;
  };

  // The value of `profile`'s series at the `sample_index`-th kRawSampleStep
  // since the epoch. A pure function of its arguments.
  static double SampleValue(const NodeId& node_id,
                            const RawProfile& profile,
                            std::int64_t sample_index);

  std::unordered_map<NodeId, RawProfile> raw_profiles_;
  std::unordered_map<NodeId, std::vector<DataValue>> raw_values_;
  std::vector<Event> events_;
  scada::Time now_override_ = scada::kNullTime;
};

}  // namespace scada
