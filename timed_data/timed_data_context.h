#pragma once

#include "base/any_executor.h"
#include "common/aliases.h"
#include "scada/data_services.h"
#include "scada/node_id.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class NodeEventProvider;
class NodeService;

namespace scada {
class HistoryService;
}  // namespace scada

struct TimedDataContext {
  AnyExecutor executor_;
  const AliasResolver alias_resolver_;
  NodeService& node_service_;
  DataServices data_services_;
  std::shared_ptr<scada::HistoryService> history_service_;
  NodeEventProvider& node_event_provider_;
  // The connection's index for a namespace URI, for references stored in the
  // "nsu=" form (scada::NodeIdFromNodeIdString). Empty: canonical table only.
  std::function<std::optional<scada::NamespaceIndex>(std::string_view uri)>
      namespace_index_for_uri_ = {};
  // In a client holding several connections, a server's index for one of its
  // namespace URIs, for references naming the server ("svu=",
  // scada::NodeIdLookups). Empty: such a reference names nothing.
  std::function<std::optional<scada::NamespaceIndex>(
      std::string_view server_uri,
      std::string_view uri)>
      namespace_index_for_server_uri_ = {};
  // Replaces the project's short names, `[Name]`, in a tag address by what
  // they stand for on the server (scada::ShortNames). Empty: there are none.
  std::function<std::string(std::string_view address)> expand_short_names_ = {};
};

struct CoroutineTimedDataContext {
  AnyExecutor executor_;
  const AliasResolver alias_resolver_;
  NodeService& node_service_;
  std::shared_ptr<scada::HistoryService> history_service_;
  NodeEventProvider& node_event_provider_;
  // The connection's index for a namespace URI, for references stored in the
  // "nsu=" form (scada::NodeIdFromNodeIdString). Empty: canonical table only.
  std::function<std::optional<scada::NamespaceIndex>(std::string_view uri)>
      namespace_index_for_uri_ = {};
  // In a client holding several connections, a server's index for one of its
  // namespace URIs, for references naming the server ("svu=",
  // scada::NodeIdLookups). Empty: such a reference names nothing.
  std::function<std::optional<scada::NamespaceIndex>(
      std::string_view server_uri,
      std::string_view uri)>
      namespace_index_for_server_uri_ = {};
  // Replaces the project's short names, `[Name]`, in a tag address by what
  // they stand for on the server (scada::ShortNames). Empty: there are none.
  std::function<std::string(std::string_view address)> expand_short_names_ = {};
};
