#include "test/e2e/e2e_cluster.h"

#include "test/e2e/e2e_file_helpers.h"

#include "base/check.h"

#include <boost/json.hpp>

#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace client::test {

const std::string_view kSvcUserSql =
    "INSERT OR REPLACE INTO UserType "
    "(ID, ParentNS, ParentID, BrowseName, DisplayName, AccessRights, "
    "MultiSessions) VALUES (100, 7, 29, 'svc', 'svc', 3, 1);";
const std::string_view kSvcUser = "svc";
const std::string_view kSvcPassword = "svc-e2e-password";

const std::string_view kHistorizeSimulatedItemSql =
    "UPDATE AnalogItemType SET Simulated=1, HasHistoricalDatabaseNS=6, "
    "HasHistoricalDatabaseID=2 WHERE ID=4;";

const std::string_view kHistorizedNodeId = "ns=2;i=4";

const std::string_view kStripDataItemRowsSql =
    "PRAGMA foreign_keys=OFF;\n"
    "DELETE FROM AnalogItemType;\n"
    "DELETE FROM DiscreteItemType;\n";

namespace {

constexpr auto kClusterStartTimeout = 30s;

// True once a log file in `log_dir` has a line with `connected` for the same
// endpoint as an earlier line with `announced`. The proxy logs both with
// "Endpoint = <url>", and it also connects to servers it was configured with,
// so the `connected` line alone does not name the announced one.
bool IsAnnouncedDownstreamConnected(const std::filesystem::path& log_dir,
                                    std::string_view announced,
                                    std::string_view connected) {
  constexpr std::string_view kEndpointMarker = "Endpoint = ";
  std::error_code ec;
  if (!std::filesystem::exists(log_dir, ec))
    return false;

  for (const auto& entry : std::filesystem::directory_iterator{log_dir, ec}) {
    if (!entry.is_regular_file())
      continue;
    std::istringstream log{ReadFileOrEmpty(entry.path())};
    std::set<std::string> endpoints;
    for (std::string line; std::getline(log, line);) {
      const size_t marker = line.find(kEndpointMarker);
      if (marker == std::string::npos)
        continue;
      const size_t begin = marker + kEndpointMarker.size();
      const std::string endpoint =
          line.substr(begin, line.find_first_of(" \r", begin) - begin);
      if (line.find(announced) != std::string::npos)
        endpoints.insert(endpoint);
      else if (line.find(connected) != std::string::npos &&
               endpoints.contains(endpoint))
        return true;
    }
  }
  return false;
}

// The file-instance namespace the proxy claims to the file store, and the
// FileSystem root object it anchors top-level AddNodes with. See
// ConfigureProxyRole / ServerCluster::AggregationServers for why both are
// needed.
constexpr std::string_view kFileTypeNamespaceUri =
    "http://telecontrol.ru/opcua/filesystem/FileType";
constexpr std::string_view kFileSystemRootNodeId = "ns=7;i=304";

// The historian's address-space claim: the historical-database namespace no
// other tier can serve, plus the static System store and each of its property
// node ids, which live in the shared SCADA namespace and so are unreachable by
// a namespace claim. See ServerCluster::AggregationServers.
constexpr std::string_view kHistoricalDbNamespaceUri =
    "http://telecontrol.ru/opcua/history/HistoricalDatabaseType";
// Scheduled reports, whose results and Start method only the historian serves.
constexpr std::string_view kReportNamespaceUri =
    "http://telecontrol.ru/opcua/history/ReportType";
constexpr std::string_view kSystemHistoricalDbNodeIds[] = {
    "ns=7;i=233",
    "ns=7;s=233!Depth",
    "ns=7;s=233!MaxSize",
    "ns=7;s=233!ItemCount",
    "ns=7;s=233!WriteValueCount",
    "ns=7;s=233!WriteValueDuration",
    "ns=7;s=233!PendingTaskCount",
    "ns=7;s=233!EventCleanupDuration",
    "ns=7;s=233!ValueCleanupDuration",
};

boost::json::object& EnsureObject(boost::json::object& parent,
                                  std::string_view key) {
  auto& value = parent[key];
  return value.is_object() ? value.as_object() : value.emplace_object();
}

// Turns off namespace/node permission enforcement when a suite asked for it.
// Absent from the config (the default) leaves the framework default in place.
void ApplyPermissionEnforcement(boost::json::object& server_json,
                                bool enforce_permissions) {
  if (enforce_permissions)
    return;
  EnsureObject(server_json, "security")["enforcePermissions"] = false;
}

// Drops every protocol driver block, so a tier that serves configuration,
// history, files or aggregation runs no device I/O of its own.
void EraseDrivers(boost::json::object& server_json) {
  server_json.erase("iec60870");
  server_json.erase("modbus");
  server_json.erase("iec61850");
}

}  // namespace

void ProvisionSvcPassword(boost::json::object& server_json) {
  auto& security = EnsureObject(server_json, "security");
  auto& provision = security["provision"].is_array()
                        ? security["provision"].as_array()
                        : security["provision"].emplace_array();
  provision.push_back(boost::json::object{
      {"id", 100}, {"password", std::string{kSvcPassword}}});
}

namespace {

std::filesystem::path GetSignedLicensePath() {
  auto* value = std::getenv("SCADA_SERVER_LICENSE_FILE");
  if (!value || !*value)
    return {};

  std::error_code ec;
  auto absolute = std::filesystem::absolute(std::filesystem::path{value}, ec);
  return ec ? std::filesystem::path{value} : absolute;
}

}  // namespace

void ConfigureSignedLicenseFromEnv(boost::json::object& server_json) {
  const auto license_path = GetSignedLicensePath();
  if (license_path.empty())
    return;

  server_json["license"] = boost::json::object{{"file", license_path.string()}};
}

::testing::AssertionResult ValidateSignedLicenseEnv() {
  const auto license_path = GetSignedLicensePath();
  if (license_path.empty()) {
    return ::testing::AssertionFailure()
           << "SCADA_SERVER_LICENSE_FILE must be set to an external signed "
              "license JSON before running E2E tests";
  }
  if (!std::filesystem::exists(license_path)) {
    return ::testing::AssertionFailure()
           << "SCADA_SERVER_LICENSE_FILE points to missing license file: "
           << license_path;
  }
  return ::testing::AssertionSuccess();
}

void ConfigureTelemetry(boost::json::object& server_json,
                        std::string_view service_name,
                        std::string_view endpoint) {
  if (endpoint.empty())
    return;

  // service_name/endpoint are shared by the metric and trace exporters (one
  // OTLP destination and resource identity per tier — see
  // scada-server-framework/docs/tracing.md). Ratio 1.0: an E2E run is a
  // handful of requests, and sampling any of them out would leave holes in
  // the very waterfall being inspected — or, for the service x namespace
  // sweep, drop the span that IS the assertion.
  server_json["metrics"] = boost::json::object{
      {"service_name", std::string{service_name}},
      {"endpoint", std::string{endpoint}},
      {"traces",
       boost::json::object{{"enabled", true}, {"sampling_ratio", 1.0}}}};

  // Structured log export is a nested block of the template's existing "log"
  // object (which carries the file-sink dir/rotation) — merge, don't replace.
  auto& log = EnsureObject(server_json, "log");
  log["otlp"] = boost::json::object{{"enabled", true},
                                    {"service_name", std::string{service_name}},
                                    {"endpoint", std::string{endpoint}},
                                    {"min_severity", "info"}};
}

std::string_view ToString(ClusterTier tier) {
  switch (tier) {
    case ClusterTier::kConfig:
      return "config";
    case ClusterTier::kHistorian:
      return "historian";
    case ClusterTier::kIec104:
      return "iec104";
    case ClusterTier::kModbus:
      return "modbus";
    case ClusterTier::kIec61850:
      return "iec61850";
    case ClusterTier::kFilesystem:
      return "filesystem";
    case ClusterTier::kOpc:
      return "opc";
    case ClusterTier::kVidicon:
      return "vidicon";
  }
  return {};
}

std::string TelemetryServiceName(ClusterTier tier) {
  // The iec104 tier reports under its served GROUP name, not its binary name —
  // its driver block (and therefore the name the existing suites derive) is
  // "iec60870". See docs/server/tier-namespace-map.md, "Tier name != group
  // name".
  const std::string_view name = tier == ClusterTier::kIec104
                                    ? std::string_view{"iec60870"}
                                    : ToString(tier);
  return "scada-e2e-" + std::string{name};
}

int EventIdNode(ClusterTier tier) {
  // The numbers of the scada-setup tier templates
  // (scada-server-framework/tools/scada-setup/templates/*.json) and of
  // dev/local-cluster/configs: config 1, proxy 2 (kProxyEventIdNode),
  // historian 3, filesystem 4, iec104 5, iec61850 6, modbus 7, opc 8,
  // vidicon 9.
  switch (tier) {
    case ClusterTier::kConfig:
      return 1;
    case ClusterTier::kHistorian:
      return 3;
    case ClusterTier::kFilesystem:
      return 4;
    case ClusterTier::kIec104:
      return 5;
    case ClusterTier::kIec61850:
      return 6;
    case ClusterTier::kModbus:
      return 7;
    case ClusterTier::kOpc:
      return 8;
    case ClusterTier::kVidicon:
      return 9;
  }
  // An enumerator with no case would mint at 0/0, the default every tier
  // shares, and its ids would collide again.
  scada::base::NotReached("ClusterTier with no events.node_id");
}

void ConfigureEventIdNode(boost::json::object& server_json, int node_id) {
  EnsureObject(server_json, "events")["node_id"] = node_id;
}

// One member of the cluster: its tier identity, binary, and the process once
// launched.
class ServerCluster::Impl {
 public:
  Impl(ClusterExecutables executables, MakeContextFn make_context)
      : executables_{std::move(executables)},
        make_context_{std::move(make_context)} {}

  ::testing::AssertionResult Start(PortPool& ports,
                                   const ClusterOptions& options);

  ServerTier* Tier(ClusterTier tier) const {
    auto it = tiers_.find(tier);
    return it == tiers_.end() ? nullptr : it->second.get();
  }

  std::vector<ServerTier*> TiersForShutdown() const {
    // Edges and module tiers first, then the file store, then the
    // config/historian everything else depends on.
    static constexpr ClusterTier kOrder[] = {
        ClusterTier::kIec104,    ClusterTier::kModbus,
        ClusterTier::kIec61850,  ClusterTier::kOpc,
        ClusterTier::kVidicon,   ClusterTier::kFilesystem,
        ClusterTier::kHistorian, ClusterTier::kConfig};
    std::vector<ServerTier*> result;
    for (ClusterTier tier : kOrder) {
      if (ServerTier* launched = Tier(tier))
        result.push_back(launched);
    }
    return result;
  }

  boost::json::array AggregationServers() const { return aggregation_servers_; }

 private:
  // Creates a tier's ServerTier and allocates its ports, without launching it.
  // Split from launching because the edges' and historian's configuration
  // reference each other's URLs, which are only known once ports are allocated.
  ServerTier& Reserve(ClusterTier tier,
                      const std::filesystem::path& exe,
                      PortPool& ports);

  ClusterExecutables executables_;
  MakeContextFn make_context_;
  std::map<ClusterTier, std::unique_ptr<ServerTier>> tiers_;
  boost::json::array aggregation_servers_;
};

ServerTier& ServerCluster::Impl::Reserve(ClusterTier tier,
                                         const std::filesystem::path& exe,
                                         PortPool& ports) {
  auto launched = std::make_unique<ServerTier>(make_context_(exe));
  launched->AllocatePorts(ports);
  ServerTier& ref = *launched;
  tiers_.emplace(tier, std::move(launched));
  return ref;
}

::testing::AssertionResult ServerCluster::Impl::Start(
    PortPool& ports,
    const ClusterOptions& options) {
  const std::string_view endpoint = options.otlp_endpoint;
  const bool enforce_permissions = options.enforce_permissions;

  // --- Config tier -----------------------------------------------------------
  // Owns the configuration namespace (devices, data items, users, filesystem)
  // that the edges read and re-expose through aggregation. Keeps its generated
  // local config DB plus the svc account the edges authenticate with, and
  // serves the per-protocol device config. The IEC 61850 device port (the
  // shared test server) and the TIT.4 historization live here because the edges
  // read their config from here. Mirrors
  // gcp/free-tier/multitier/configs/config.json.
  const bool single_owner = options.single_owner;
  // The dataItems block one tier runs with in single-owner mode; see
  // ClusterOptions::single_owner.
  const auto single_owner_items = [single_owner](boost::json::object& json,
                                                 bool owns_unassigned,
                                                 bool hide_unowned) {
    if (!single_owner)
      return;
    json["dataItems"] =
        boost::json::object{{"singleOwner", true},
                            {"ownsUnassignedItems", owns_unassigned},
                            {"hideUnownedItems", hide_unowned}};
  };
  ServerTier& config =
      Reserve(ClusterTier::kConfig, executables_.config, ports);
  std::string config_sql{kSvcUserSql};
  if (options.historize_simulated_item)
    config_sql += std::string{kHistorizeSimulatedItemSql};
  config_sql += options.extra_config_sql;
  config.Launch(ServerTier::Options{
      .configure =
          [endpoint, enforce_permissions, single_owner_items,
           ca_certificate = options.certificate_manager_ca_certificate,
           ca_private_key = options.certificate_manager_ca_private_key](
              boost::json::object& json) {
            // Owns nothing and hides nothing: the edges load their item
            // configuration by browsing this tier.
            single_owner_items(json, /*owns_unassigned=*/false,
                               /*hide_unowned=*/false);
            json["deviceConfig"] = boost::json::object{};
            // The server owning the configuration hosts the transfer object
            // (ADR 0014), as the deployed config.json says; every other tier
            // leaves it to the proxy to route there.
            json["configurationTransfer"] = boost::json::object{{"host", true}};
            // Serves config only — no protocol drivers of its own, and no file
            // store (the filesystem tier owns the FileSystem subtree).
            EraseDrivers(json);
            json.erase("filesystem");
            ProvisionSvcPassword(json);
            ConfigureEventIdNode(json, EventIdNode(ClusterTier::kConfig));
            ConfigureTelemetry(json, TelemetryServiceName(ClusterTier::kConfig),
                               endpoint);
            ApplyPermissionEnforcement(json, enforce_permissions);
            // The site's CertificateManager lives with the configuration, as
            // in dev/local-cluster/configs/secure-config.json.
            if (!ca_certificate.empty() && !ca_private_key.empty()) {
              json["certificateManager"] =
                  boost::json::object{{"ca_certificate", ca_certificate},
                                      {"ca_private_key", ca_private_key}};
            }
          },
      .iec61850_port = options.iec61850_port,
      .extra_config_sql = config_sql,
  });
  if (!config.WaitListening()) {
    return ::testing::AssertionFailure()
           << "cluster config tier did not start listening on OPC UA port "
           << config.opcua_port();
  }

  // --- Historian tier (reserved now; launched below once the edges' ports are
  //     known so it can pull-collect from one) --------------------------------
  // Owns the history store. In the history test it pull-collects the historized
  // TIT.4 from the edge that serves it (historyCollection.sources — the ADR
  // 0002 subscription model) and files the samples under the
  // HasHistoricalDatabase references it reads from the config tier. It
  // self-registers with the proxy via OPC UA RegisterServer2 advertising the
  // "HD" capability, and the proxy's history-link module routes ALL client
  // HistoryRead/HistoryUpdate to it. It is ALSO a static aggregation
  // downstream, but only for the address space it owns — see
  // AggregationServers; the two bindings are independent. Mirrors
  // gcp/free-tier/multitier/configs/historian.json.
  ServerTier& historian =
      Reserve(ClusterTier::kHistorian, executables_.historian, ports);
  const std::string config_url = config.OpcUaUrl();
  const std::string historian_url = historian.OpcUaUrl();

  // --- Device edges (reserved now; launched after the historian so its
  //     historyCollection can reference an edge's already-known URL) ----------
  // Each edge is a config client (no local DB) running exactly one driver,
  // fetching config from the config tier as svc. Edges run NO history module
  // (ADR 0002): the historian pull-collects from them, and clients read
  // history back through the proxy's history link to the historian. Each edge
  // has its own read-back link too, to restore its items' latest values.
  // The proxy aggregates the edges anonymously. Mirrors the GCP
  // configs/{iec104,modbus,iec61850}.json edges.
  //
  // The modbus edge is aggregated DYNAMICALLY: instead of a static
  // aggregation.servers entry it self-registers with the proxy via OPC UA
  // RegisterServer (WS-F: opcua.register_with_url + advertise_url + a unique
  // application_uri), and the proxy's DiscoveryRegistry reconcile loop stands
  // the downstream up. This keeps permanent E2E coverage of the discovery
  // path the Windows on-prem deployment wires edges with, while iec104 /
  // iec61850 keep covering the static path.
  struct EdgeSpec {
    ClusterTier tier{};
    std::filesystem::path exe;
    std::string_view driver;
    bool dynamic_registration = false;
  };
  const EdgeSpec edges[] = {
      {ClusterTier::kIec104, executables_.iec104, "iec60870"},
      {ClusterTier::kModbus, executables_.modbus, "modbus",
       /*dynamic_registration=*/true},
      {ClusterTier::kIec61850, executables_.iec61850, "iec61850"},
  };
  for (const EdgeSpec& edge : edges)
    Reserve(edge.tier, edge.exe, ports);

  // The iec104 edge serves the historized TIT.4; the historian pulls it from
  // there (any edge would do — all serve the config-derived data items).
  const std::string collect_source_url = Tier(ClusterTier::kIec104)->OpcUaUrl();
  // Every edge is also an event source: an edge links no history module, so
  // the historian archives the alarms and device events it raises only by
  // subscribing to them (backlog 1203). Mirrors the GCP historian.json.
  std::vector<std::string> event_source_urls;
  for (const EdgeSpec& edge : edges)
    event_source_urls.push_back(Tier(edge.tier)->OpcUaUrl());

  historian.Launch(ServerTier::Options{
      .configure =
          [collect_source_url, event_source_urls, config_url, historian_url,
           endpoint, enforce_permissions, single_owner_items,
           proxy_opcua_url = options.proxy_opcua_url,
           historize = options.historize_simulated_item,
           collect_through_proxy = options.collect_through_proxy,
           alarm_email =
               options.historian_alarm_email](boost::json::object& json) {
            if (!alarm_email.is_null())
              json["alarmEmail"] = alarm_email;
            single_owner_items(json, /*owns_unassigned=*/false,
                               /*hide_unowned=*/true);
            EraseDrivers(json);
            json.erase("filesystem");
            // Reads its configuration from the config tier, as on every
            // deployment: an archive, an item's archive assignment or a
            // report made through the proxy lands there, and a copy of its own
            // would never hear of it.
            json["configuration"] =
                boost::json::object{{"endpoint", config_url},
                                    {"user", std::string{kSvcUser}},
                                    {"password", std::string{kSvcPassword}}};
            ConfigureEventIdNode(json, EventIdNode(ClusterTier::kHistorian));
            ConfigureTelemetry(
                json, TelemetryServiceName(ClusterTier::kHistorian), endpoint);
            ApplyPermissionEnforcement(json, enforce_permissions);
            // The historian self-registers with the proxy via OPC UA
            // RegisterServer2, advertising the "HD" (Historical Data)
            // ServerCapabilityIdentifier (Part 4 §5.5.6, Part 12 Annex D).
            // The proxy's history-link module links an HD registrant's
            // history services. Its address space arrives separately, over the
            // static aggregation entry in AggregationServers — the historian
            // DOES own namespaces (the historical databases and their runtime
            // counters), so discovery and aggregation are two bindings here,
            // not one. This is the discovery path the Windows on-prem
            // deployment wires the historian with.
            auto& opcua = json.at("opcua").as_object();
            opcua["application_uri"] = "urn:e2e:scada:historian";
            opcua["advertise_url"] = historian_url;
            opcua["register_with_url"] = proxy_opcua_url;
            opcua["server_capabilities"] = boost::json::array{"HD"};
            boost::json::array sources;
            for (const std::string& url : event_source_urls) {
              boost::json::object source{
                  {"endpoint", url},
                  {"user", std::string{kSvcUser}},
                  {"password", std::string{kSvcPassword}},
                  {"events", true}};
              if (historize && !collect_through_proxy &&
                  url == collect_source_url) {
                source["nodes"] =
                    boost::json::array{std::string{kHistorizedNodeId}};
              }
              sources.push_back(std::move(source));
            }
            if (collect_through_proxy) {
              // Mirrors the scada-setup historian template.
              sources.push_back(
                  boost::json::object{{"endpoint", proxy_opcua_url},
                                      {"user", std::string{kSvcUser}},
                                      {"password", std::string{kSvcPassword}},
                                      {"all_data_items", true}});
            }
            json["historyCollection"] =
                boost::json::object{{"sources", std::move(sources)}};
          },
      .remove_local_config_db = true,
  });
  if (!historian.WaitListening()) {
    return ::testing::AssertionFailure()
           << "cluster historian tier did not start listening on OPC UA port "
           << historian.opcua_port();
  }

  auto make_edge_configure = [config_url, historian_url, endpoint,
                              enforce_permissions, single_owner_items,
                              single_owner,
                              proxy_opcua_url = options.proxy_opcua_url](
                                 ClusterTier tier, std::string_view keep_driver,
                                 bool dynamic_registration,
                                 std::string advertise_url) {
    return [config_url, historian_url, proxy_opcua_url, endpoint,
            enforce_permissions, single_owner_items, single_owner, tier,
            keep_driver, dynamic_registration,
            advertise_url =
                std::move(advertise_url)](boost::json::object& json) {
      for (std::string_view driver : {"iec60870", "modbus", "iec61850"}) {
        if (driver != keep_driver)
          json.erase(driver);
      }
      // The iec104 edge owns the device-less items: the historian collects
      // TIT.4 from it, and the proxy forwards its events.
      single_owner_items(json, /*owns_unassigned=*/keep_driver == "iec60870",
                         /*hide_unowned=*/true);
      // With single-owner items an edge holds only what it produces, so it
      // reads -- and commands -- the transmission sources it does not hold
      // through the proxy, which routes each to its owner (ADR 0006 Phase 3).
      // As svc: a dispatch centre's commands on that route are authorized as
      // this account, which holds the Control right. Mirrors the scada-setup
      // edge templates.
      if (single_owner) {
        json["transmission"] = boost::json::object{
            {"sources",
             boost::json::object{{"endpoint", proxy_opcua_url},
                                 {"user", std::string{kSvcUser}},
                                 {"password", std::string{kSvcPassword}}}}};
      }
      // The filesystem tier exclusively owns the FileSystem subtree; an edge
      // running its own file store would merge a second tree into the proxy's
      // fan-out Browse.
      json.erase("filesystem");
      json["configuration"] =
          boost::json::object{{"endpoint", config_url},
                              {"user", std::string{kSvcUser}},
                              {"password", std::string{kSvcPassword}}};
      // Edge binaries link no history module (ADR 0002) — a "history" block
      // here would be dead config, so drop the template's.
      json.erase("history");
      // ...but each reads its data items' latest archived values back from
      // the historian when it starts, so a restarted edge does not show its
      // objects bad until the devices report. A static link: the historian
      // registers with the proxy, never with an edge. Mirrors the scada-setup
      // edge templates.
      json["historyLink"] =
          boost::json::object{{"endpoint", historian_url},
                              {"user", std::string{kSvcUser}},
                              {"password", std::string{kSvcPassword}}};
      ConfigureEventIdNode(json, EventIdNode(tier));
      ConfigureTelemetry(json, "scada-e2e-" + std::string{keep_driver},
                         endpoint);
      ApplyPermissionEnforcement(json, enforce_permissions);
      if (dynamic_registration) {
        // WS-F self-registration: a per-edge application_uri (the registry
        // keys registrations by server URI) and an externally-reachable
        // advertise_url the proxy connects back on.
        auto& opcua = json.at("opcua").as_object();
        opcua["application_uri"] = "urn:e2e:scada:" + std::string{keep_driver};
        opcua["advertise_url"] = advertise_url;
        opcua["register_with_url"] = proxy_opcua_url;
      }
    };
  };
  for (const EdgeSpec& edge : edges) {
    ServerTier* launched = Tier(edge.tier);
    launched->Launch(ServerTier::Options{
        .configure = make_edge_configure(edge.tier, edge.driver,
                                         edge.dynamic_registration,
                                         launched->OpcUaUrl()),
        .remove_local_config_db = true,
    });
  }
  for (const EdgeSpec& edge : edges) {
    ServerTier* launched = Tier(edge.tier);
    if (!launched->WaitListening()) {
      return ::testing::AssertionFailure()
             << "cluster " << edge.driver
             << " edge did not start listening on OPC UA port "
             << launched->opcua_port();
    }
  }

  // --- Filesystem tier -------------------------------------------------------
  // The dedicated file store: serves the FileSystem subtree from its own
  // workspace; no drivers/history/data items. It keeps a LOCAL config DB (like
  // config) because it must authenticate the proxy's svc
  // aggregation login — anonymous sessions are denied the forwarded
  // AddNodes/DeleteNodes, and remote-config tiers cannot resolve non-root
  // users yet (the known LoadNodes(UserType) gap). Its data-item rows are
  // stripped like the proxy's so the edges stay authoritative for values. The
  // proxy exclusively claims the file namespace + root to it below. Mirrors
  // gcp/free-tier/multitier/configs/filesystem.json.
  ServerTier& file_store =
      Reserve(ClusterTier::kFilesystem, executables_.filesystem, ports);
  file_store.Launch(ServerTier::Options{
      .configure =
          [endpoint, enforce_permissions,
           single_owner_items](boost::json::object& json) {
            EraseDrivers(json);
            json["dataItems"] = boost::json::object{{"enabled", false}};
            // Replaces the block above in single-owner mode: the scada-setup
            // template keeps the module on and hides every item instead.
            single_owner_items(json, /*owns_unassigned=*/false,
                               /*hide_unowned=*/true);
            // No history module in the filesystem tier binary; drop the dead
            // template block.
            json.erase("history");
            ProvisionSvcPassword(json);
            ConfigureEventIdNode(json, EventIdNode(ClusterTier::kFilesystem));
            ConfigureTelemetry(
                json, TelemetryServiceName(ClusterTier::kFilesystem), endpoint);
            ApplyPermissionEnforcement(json, enforce_permissions);
            // The template's filesystem block stays: it roots the store at this
            // tier's own ${DIR_PARAM}/FileSystem workspace dir.
          },
      // In single-owner mode the seed's item rows stay, a stale second copy of
      // the site's configuration: hiding them has to be what keeps this tier
      // from answering for an item (backlog 954).
      .extra_config_sql = std::string{kSvcUserSql} +
                          std::string{single_owner ? std::string_view{}
                                                   : kStripDataItemRowsSql},
  });
  if (!file_store.WaitListening()) {
    return ::testing::AssertionFailure()
           << "cluster filesystem tier did not start listening on OPC UA port "
           << file_store.opcua_port();
  }

  // --- Windows-only module tiers ---------------------------------------------
  // Classic OPC (ns=25) and Vidicon (ns=28, 29). Both own a tier-exclusive
  // namespace group, so the proxy routes them by ownership with no claim.
  // Neither needs its backing system present: the Classic OPC client starts
  // with no configured servers, and the Vidicon loaders degrade to an empty
  // tree when no Vidicon installation is found (both are what their repos'
  // startup E2Es pin). They keep a local config DB to authenticate the proxy's
  // svc login, with data-item rows stripped so the edges stay authoritative.
#if defined(_WIN32)
  if (options.include_windows_module_tiers) {
    struct ModuleTierSpec {
      ClusterTier tier{};
      std::filesystem::path exe;
      // The module block this tier exists to serve (its whole config value —
      // the OPC tier is driven by an "opc.client" block, the Vidicon tier by a
      // plain enable), and the sibling module block to disable: each binary
      // links both, and only one runs.
      std::string_view enable;
      boost::json::object enable_value;
      std::string_view disable;
    };
    const ModuleTierSpec module_tiers[] = {
        {ClusterTier::kOpc, executables_.opc, "opc",
         boost::json::object{{"client", boost::json::object{}}}, "vidicon"},
        {ClusterTier::kVidicon, executables_.vidicon, "vidicon",
         boost::json::object{{"enabled", true}}, "opc"},
    };
    for (const ModuleTierSpec& spec : module_tiers) {
      ServerTier& module_tier = Reserve(spec.tier, spec.exe, ports);
      module_tier.Launch(ServerTier::Options{
          .configure =
              [endpoint, enforce_permissions,
               &spec](boost::json::object& json) {
                EraseDrivers(json);
                json.erase("filesystem");
                json.erase("history");
                json["dataItems"] = boost::json::object{{"enabled", false}};
                json[spec.enable] = spec.enable_value;
                json[spec.disable] = boost::json::object{{"enabled", false}};
                ProvisionSvcPassword(json);
                ConfigureEventIdNode(json, EventIdNode(spec.tier));
                ConfigureTelemetry(json, TelemetryServiceName(spec.tier),
                                   endpoint);
                ApplyPermissionEnforcement(json, enforce_permissions);
              },
          .extra_config_sql =
              std::string{kSvcUserSql} + std::string{kStripDataItemRowsSql},
      });
      if (!module_tier.WaitListening()) {
        return ::testing::AssertionFailure()
               << "cluster " << ToString(spec.tier)
               << " tier did not start listening on OPC UA port "
               << module_tier.opcua_port();
      }
    }
  }
#endif

  // --- Aggregation entries for the caller's proxy
  // -----------------------------
  for (const EdgeSpec& edge : edges) {
    // Dynamically-registered edges have no static entry — they arrive through
    // the DiscoveryRegistry.
    if (edge.dynamic_registration)
      continue;
    // forward_events mirrors gcp/free-tier/multitier/configs/proxy.json, where
    // every edge re-raises its process/alarm/device events to proxy clients.
    // It is not decoration here: the tap is a second, permanently-waiting
    // consumer of the downstream session's subscription, and while consumers
    // shared one notification queue it drained the data changes belonging to
    // client subscriptions. Leaving it off made this fixture the one topology
    // where aggregated live values worked.
    //
    // The link presents svc for the same reason the file store's does: an
    // anonymous downstream session is denied the forwarded AddNodes, so a
    // client adding a transmission rule to a device gets Bad_UserAccessDenied
    // no matter which transport it used. That was measured against
    // dev/local-cluster and fixed there the same way (backlog 702); this
    // fixture carried the identical anonymous entries, which is why
    // Transmission_AddRuleAgreesAcrossTransports could only ever assert the
    // two transports agreed on a refusal. The edges resolve svc through the
    // config tier they read (kSvcUserSql is applied to its DB), so a
    // remote-config edge authenticates it despite holding no local DB.
    aggregation_servers_.push_back(
        boost::json::object{{"endpoint", Tier(edge.tier)->OpcUaUrl()},
                            {"user", std::string{kSvcUser}},
                            {"password", std::string{kSvcPassword}},
                            {"forward_events", true}});
  }
  // The file-store downstream. The "namespaces" claim names the tier-exclusive
  // file-instance namespace (FILESYSTEM_FILE). Beyond routing that namespace
  // here, the claim is what SCOPES this downstream: a downstream with any
  // namespace claim routes single-target services (monitored items, Write,
  // Call, NodeManagement) for ONLY its claimed namespaces
  // (RemoteNodeManager::has_namespace_claims → ClaimsProxyNamespace). Without
  // it, the file store falls back to routing every namespace its NamespaceArray
  // still publishes — which includes the shared "dedicated" data-item
  // namespaces every tier keeps (e.g. ns=2 TIT) even though the file store
  // deleted its data-item rows, so it could capture an edge item's monitored
  // items or writes. The extra "nodes" claim for the FileSystem root object
  // i=304 lives in the shared SCADA namespace (every tier serves it) and so
  // cannot be routed by namespace alone — it anchors top-level AddNodes to
  // this tier. Model-change events are re-raised to the proxy's clients; the
  // link presents svc, since file create/delete forwarding needs a
  // non-anonymous downstream session under enforce_permissions. Mirrors the
  // GCP proxy.json entry.
  aggregation_servers_.push_back(boost::json::object{
      {"endpoint", file_store.OpcUaUrl()},
      {"user", std::string{kSvcUser}},
      {"password", std::string{kSvcPassword}},
      {"namespaces", boost::json::array{std::string{kFileTypeNamespaceUri}}},
      {"nodes", boost::json::array{std::string{kFileSystemRootNodeId}}},
      {"forward_events", true}});
  // The historian downstream, carrying its ADDRESS SPACE and events, never its
  // history. This is a second, independent binding: the history-link module
  // already links the same process by its "HD" registration and owns every
  // HistoryRead —
  // history_service_locator returns false for every aggregation downstream
  // while a historian is linked, so the two never collide.
  //
  // It is needed because the historian is the only tier that can serve the
  // HistoricalDatabase instances and their runtime counters at all: the
  // history module ships in scada-tier-historian, so a tier holding the same
  // HistoricalDatabaseType rows in its configuration database projects none of
  // them. Without this entry the HistoricalDatabases folder browses EMPTY
  // through the proxy and every counter answers Bad_NodeIdUnknown, which is
  // what the Qt and web "Databases" views render.
  //
  // The "namespaces" claim is not what makes the counters resolve — Read and
  // Browse are not claim-scoped — it is what SCOPES this downstream, exactly
  // as the file store's does: the historian publishes the full canonical
  // NamespaceArray and keeps its data-item rows (no kStripDataItemRowsSql), so
  // unclaimed it would take single-target routing for every namespace no other
  // downstream claims, including the shared SCADA namespace. The "nodes" claim
  // reaches the System store, which lives in that shared namespace and so
  // cannot be routed by namespace alone — the same reason the file store
  // claims i=304. Mirrors the dev-cluster and GCP proxy.json entries.
  //
  // What no claim can scope: this also puts the historian in the READ fan-out
  // of every namespace it publishes (read_service_locator is not
  // claim-scoped), so it now answers ns=2 item Reads out of its own
  // configuration copy alongside the edge that actually drives them. What
  // keeps that survivable is that MergeResult(scada::DataValue) needs a Good
  // status AND a value (node_manager/composite_types.cpp) — a Good status
  // alone used to be enough, and an unset configuration column answers Good
  // with an EMPTY Variant, so a stale empty answer beat a real value and the
  // client read Bad_WaitingForInitialData. What remains is two REAL Goods
  // racing. In the dev cluster the config and
  // file-store tiers already carried that exposure and the web live suite is
  // unaffected by adding the historian to it; HERE the historian is a NEW
  // participant, so if a live-value suite starts flapping between an edge
  // value and a stale one, this entry is the first thing to suspect. The cure
  // is single-owner data items (ADR 0006), not dropping the entry — and not
  // kStripDataItemRowsSql either, which would take away the rows the
  // historian's own collection is driven by.
  boost::json::array system_historical_db_nodes;
  for (std::string_view node_id : kSystemHistoricalDbNodeIds)
    system_historical_db_nodes.emplace_back(boost::json::string{node_id});
  aggregation_servers_.push_back(boost::json::object{
      {"endpoint", historian_url},
      {"user", std::string{kSvcUser}},
      {"password", std::string{kSvcPassword}},
      {"namespaces", boost::json::array{std::string{kHistoricalDbNamespaceUri},
                                        std::string{kReportNamespaceUri}}},
      {"nodes", std::move(system_historical_db_nodes)},
      // The historian raises the acknowledged copy of an event: the proxy
      // routes Acknowledge to it over the history link, since it holds the
      // archive (backlog 1203). Forwarding its events is how a proxy client
      // sees the acknowledgement live. Mirrors the GCP proxy.json entry.
      {"forward_events", true}});
  if (options.unscoped_historian) {
    aggregation_servers_.back().as_object().erase("namespaces");
    aggregation_servers_.back().as_object().erase("nodes");
  }
  for (ClusterTier tier : {ClusterTier::kOpc, ClusterTier::kVidicon}) {
    // Exclusive namespace groups: routed by ownership, so no claim entry.
    if (ServerTier* launched = Tier(tier)) {
      aggregation_servers_.push_back(
          boost::json::object{{"endpoint", launched->OpcUaUrl()},
                              {"user", std::string{kSvcUser}},
                              {"password", std::string{kSvcPassword}}});
    }
  }
  // The configuration owner, mirroring the dev-cluster and GCP proxy.json
  // entries — which this fixture lacked until 2026-09-26, so a proxy here had
  // no route to the config tier at all. "configuration" names it the owner of
  // the configuration facet (nested configuration-property routing); the
  // "namespaces" claim lists only the config-only namespaces, with no runtime
  // counterpart on any edge — the security namespace among them, which is
  // where the configuration transfer object lives (ADR 0014), and why a Call
  // on it reached some other tier without this entry; the "nodes" claim
  // anchors AddNodes under the config-table folders in the shared SCADA
  // namespace. LAST, as in those files: a namespace claim scopes only the
  // single-target services, and the Read fan-out takes the first registered
  // downstream that answers, which must not be this one for shared nodes.
  aggregation_servers_.push_back(boost::json::object{
      {"endpoint", config.OpcUaUrl()},
      {"user", std::string{kSvcUser}},
      {"password", std::string{kSvcPassword}},
      {"configuration", true},
      {"namespaces",
       boost::json::array{
           "http://telecontrol.ru/opcua/security",
           "http://telecontrol.ru/opcua/security/UserType",
           "http://telecontrol.ru/opcua/security/RoleType",
           "http://telecontrol.ru/opcua/security/IdentityMappingRuleType",
           "http://telecontrol.ru/opcua/security/ConfigurationType",
           "http://telecontrol.ru/opcua/data_items/TsFormatType",
           "http://telecontrol.ru/opcua/data_items/ObjectTemplateType",
           "http://telecontrol.ru/opcua/data_items/TemplateTagType",
           "http://telecontrol.ru/opcua/data_items/ShortNameType",
           "http://telecontrol.ru/opcua/data_items/AnalogFormatType",
           "http://telecontrol.ru/opcua/history/"
           "HistoricalDataConfigurationType"}},
      {"nodes",
       boost::json::array{"ns=7;i=27", "ns=7;i=29", "ns=7;i=12", "ns=7;i=15231",
                          "ns=7;i=15248", "ns=7;i=15255"}},
      {"forward_events", false}});

  return ::testing::AssertionSuccess();
}

ServerCluster::ServerCluster(ClusterExecutables executables,
                             MakeContextFn make_context)
    : impl_{std::make_unique<Impl>(std::move(executables),
                                   std::move(make_context))} {}

ServerCluster::~ServerCluster() = default;

::testing::AssertionResult ServerCluster::Start(PortPool& ports,
                                                const ClusterOptions& options) {
  return impl_->Start(ports, options);
}

ServerTier* ServerCluster::Tier(ClusterTier tier) const {
  return impl_->Tier(tier);
}

std::vector<ServerTier*> ServerCluster::TiersForShutdown() const {
  return impl_->TiersForShutdown();
}

boost::json::array ServerCluster::AggregationServers() const {
  return impl_->AggregationServers();
}

void ServerCluster::PreserveWorkspaces() {
  for (ServerTier* tier : impl_->TiersForShutdown())
    tier->PreserveWorkspace();
}

void ServerCluster::Terminate() {
  for (ServerTier* tier : impl_->TiersForShutdown())
    tier->Terminate();
}

void ConfigureProxyRole(boost::json::object& server_json,
                        const ProxyRoleOptions& options) {
  EraseDrivers(server_json);
  // The filesystem tier owns the FileSystem subtree; the proxy must not run a
  // local file store of its own. The proxy binary also links no history module
  // — history is the history-link module's (below).
  server_json.erase("filesystem");
  server_json.erase("history");
  server_json["dataItems"] = boost::json::object{{"enabled", false}};
  // One configuration copy: the config tier's. The proxy authenticates every
  // sign-in and serves the user-management methods, so with a database of its
  // own an account or Role created through it landed in the config tier and
  // was then unknown to the process that checks the password (backlog 937).
  // The proxy keeps no root of its own either: root is checked by the config
  // tier, like every other account.
  if (!options.configuration_endpoint.empty()) {
    server_json["configuration"] =
        boost::json::object{{"endpoint", options.configuration_endpoint},
                            {"user", std::string{kSvcUser}},
                            {"password", std::string{kSvcPassword}}};
    server_json.erase("security");
  }
  // The block is written even with no static servers: its presence is what
  // makes a server aggregate the edges that RegisterServer with it (backlog
  // 851 — the config tier they also register with must not).
  boost::json::object aggregation;
  // The account the proxy presents to every downstream that registers with it
  // (the dynamically aggregated modbus edge here), mirroring the scada-setup
  // proxy template since backlog 855. Without it that link is anonymous, and
  // an anonymous caller may only browse and read: a rename of any object
  // routed there came back Bad_UserAccessDenied even for root (backlog 937).
  aggregation["registered_user"] = std::string{kSvcUser};
  aggregation["registered_password"] = std::string{kSvcPassword};
  if (options.aggregation_servers) {
    aggregation["servers"] = *options.aggregation_servers;
  }
  server_json["aggregation"] = std::move(aggregation);
  // History lives in the historian tier, not in the namespace-owning edges
  // (edges run no history module), so the proxy routes ALL
  // HistoryRead/HistoryUpdate through the history-link module. No endpoint: the
  // link is discovery-driven — it links the RegisterServer2 registrant
  // advertising "HD". The link presents svc so the historian's permission
  // enforcement accepts the forwarded reads.
  server_json["historyLink"] = boost::json::object{
      {"user", std::string{kSvcUser}}, {"password", std::string{kSvcPassword}}};
  ConfigureEventIdNode(server_json, kProxyEventIdNode);
  ConfigureTelemetry(server_json, options.service_name, options.otlp_endpoint);
  ApplyPermissionEnforcement(server_json, options.enforce_permissions);
}

::testing::AssertionResult WaitForProxyDownstreams(
    const std::filesystem::path& proxy_log_dir) {
  const auto timeout = Timeout(kClusterStartTimeout);

  if (!WaitUntil(
          [&proxy_log_dir] {
            return IsAnnouncedDownstreamConnected(
                proxy_log_dir, "Aggregating registered downstream",
                "Aggregated server connected");
          },
          timeout)) {
    return ::testing::AssertionFailure()
           << "the proxy never aggregated the RegisterServer-registered modbus "
              "edge, or never connected to it; see the proxy log in "
           << proxy_log_dir;
  }

  if (!WaitUntil(
          [&proxy_log_dir] {
            return ContainsInDirectory(proxy_log_dir,
                                       "Linked historian connected");
          },
          timeout)) {
    return ::testing::AssertionFailure()
           << "the proxy never linked the HD-registered historian, or never "
              "connected to it; see the proxy log in "
           << proxy_log_dir;
  }

  return ::testing::AssertionSuccess();
}

}  // namespace client::test
