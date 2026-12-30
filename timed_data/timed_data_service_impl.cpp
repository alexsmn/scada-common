#include "timed_data/timed_data_service_impl.h"

#include "common/coroutine_service_resolver.h"
#include "common/format.h"
#include "common/scada_expression.h"
#include "common/tag_address.h"
#include "model/namespaces.h"
#include "model/node_id_util.h"
#include "node_service/node_service.h"
#include "scada/node_id_string.h"
#include "timed_data/alias_timed_data.h"
#include "timed_data/error_timed_data.h"
#include "timed_data/expression_timed_data.h"
#include "timed_data/timed_data_impl.h"

namespace {

// `{name}` without its braces; any other name unchanged. Braces quote a name
// the lexer would otherwise split, a channel path above all.
std::string_view Unbrace(std::string_view name) {
  if (name.size() >= 2 && name.front() == '{' && name.back() == '}')
    return name.substr(1, name.size() - 2);
  return name;
}

// Whether the address of a tag of Vidicon's own OPC server,
// `VIDICON.Share.1\Item`, was read as a node id because the VIDICON namespace
// has the same name. The ids of that namespace are numbers
// (`MakeVidiconNodeId`), so such text names an alias.
bool IsVidiconTagAddress(const scada::NodeId& node_id) {
  return node_id.namespace_index() == scada::NamespaceIndexes::VIDICON &&
         node_id.is_string() &&
         node_id.string_id().find('\\') != std::string::npos;
}

}  // namespace

template <class T>
bool IsTimedCacheExpired(const T& value) {
  return value.use_count() <= 1;
}

// TimedDataServiceImpl

TimedDataServiceImpl::TimedDataServiceImpl(TimedDataContext&& context)
    : TimedDataContext{std::move(context)},
      node_id_cache_{executor_},
      alias_cache_{executor_},
      null_timed_data_{
          std::make_shared<ErrorTimedData>(std::string{}, EmptyDisplayName())} {
  if (!history_service_) {
    history_service_ = data_services_.history_service_;
  }
}

TimedDataServiceImpl::TimedDataServiceImpl(CoroutineTimedDataContext&& context)
    : TimedDataServiceImpl{TimedDataContext{
          .executor_ = std::move(context.executor_),
          .alias_resolver_ = std::move(context.alias_resolver_),
          .node_service_ = context.node_service_,
          .data_services_ = {},
          .history_service_ = std::move(context.history_service_),
          .node_event_provider_ = context.node_event_provider_,
          .namespace_index_for_uri_ =
              std::move(context.namespace_index_for_uri_),
          .namespace_index_for_server_uri_ =
              std::move(context.namespace_index_for_server_uri_),
          .expand_short_names_ = std::move(context.expand_short_names_)}} {}

TimedDataServiceImpl::~TimedDataServiceImpl() {}

std::string TimedDataServiceImpl::ExpandShortNames(
    std::string_view address) const {
  return expand_short_names_ ? expand_short_names_(address)
                             : std::string{address};
}

std::optional<scada::NodeId> TimedDataServiceImpl::ResolveNodeId(
    std::string_view name) const {
  // The Part 6 form first: its parser is strict, so it never takes an alias
  // or a `TS.1379`, and a reference it does take never reaches the looser
  // `<namespace name>.<id>` reading below.
  const auto& index_for_uri = namespace_index_for_uri_
                                  ? namespace_index_for_uri_
                                  : data_services_.namespace_index_for_uri_;
  if (std::optional<scada::NodeId> node_id = scada::NodeIdFromNodeIdString(
          name, scada::NodeIdLookups{
                    .index_for_uri = index_for_uri,
                    .index_for_server_uri = namespace_index_for_server_uri_})) {
    return node_id;
  }
  if (scada::NodeId node_id = NodeIdFromScadaString(name);
      !node_id.is_null() && !IsVidiconTagAddress(node_id)) {
    return node_id;
  }
  return std::nullopt;
}

// An expression operand as the Server's name resolver reads it
// (`GetFormulaSingleNodeId`, then the alias table): braces are dropped only
// from an identifier -- `{IEC_DEV.1!5}`, `{TS.1379}`, `{nsu=…;s=…}` -- and
// `{u35_s1}` stays as written and names nothing, here as there.
std::string_view TimedDataServiceImpl::UnbraceOperand(
    std::string_view name) const {
  std::string_view unbraced = Unbrace(name);
  if (unbraced.size() != name.size() && ResolveNodeId(unbraced).has_value())
    return unbraced;
  return name;
}

std::shared_ptr<TimedData> TimedDataServiceImpl::GetFormulaTimedData(
    std::string_view formula,
    const scada::AggregateFilter& aggregation) {
  // A whole formula that is one unbraced "nsu=" reference, as a Raw cell typed
  // by hand. Only that form is taken here: no expression contains ';', while
  // a bare `i=5` is an expression comparing `i` with 5 and must be braced.
  if (std::optional<scada::ParsedNodeIdString> parsed =
          scada::ParseNodeIdString(formula);
      parsed && parsed->namespace_uri) {
    return GetAliasTimedData(formula, aggregation);
  }

  auto expression = std::make_unique<ScadaExpression>();

  const auto parse_status = expression->ParseStatus(formula);
  if (!parse_status) {
    return std::make_shared<ErrorTimedData>(std::string{formula},
                                            ToString16(parse_status));
  }

  std::shared_ptr<TimedData> data;

  std::string name;
  if (expression->IsSingleName(name)) {
    return GetAliasTimedData(Unbrace(name), aggregation);

  } else {
    // A braced identifier is unbraced here as it is in a whole formula. A
    // channel reference such as `{IEC_DEV.1!5}` used to reach the alias
    // resolver with its braces on inside an expression and resolve to nothing,
    // so a Control condition `{IEC_DEV.1!5} = 1` stayed false in the Control
    // window while the Server -- which unbraces an identifier operand in its
    // name resolver (`GetFormulaSingleNodeId`) -- evaluated it (backlog 958).
    std::vector<std::shared_ptr<TimedData>> operands(expression->items.size());
    for (size_t i = 0; i < operands.size(); ++i) {
      const std::string_view operand =
          UnbraceOperand(expression->items[i].name);
      // The alias resolver drops the braces, since a Vidicon display writes
      // every tag address in them. A plain name keeps the Server's reading.
      if (operand.starts_with('{') && !scada::IsTagAddress(operand)) {
        operands[i] = std::make_shared<ErrorTimedData>(
            std::string{operand},
            ToString16(scada::Status{scada::StatusCode::Bad_WrongNodeId}));
        continue;
      }
      operands[i] = GetAliasTimedData(operand, aggregation);
    }
    return std::make_shared<ExpressionTimedData>(std::move(expression),
                                                 std::move(operands));
  }
}

std::shared_ptr<TimedData> TimedDataServiceImpl::GetNodeTimedData(
    const scada::NodeId& node_id,
    const scada::AggregateFilter& aggregation) {
  if (node_id.is_null())
    return null_timed_data_;

  const auto cache_key = std::make_pair(node_id, aggregation);
  if (auto timed_data = node_id_cache_.Find(cache_key))
    return timed_data;

  auto node = node_service_.GetNode(node_id);
  if (!node)
    return null_timed_data_;

  auto& context = static_cast<TimedDataContext&>(*this);
  auto timed_data =
      std::make_shared<TimedDataImpl>(std::move(aggregation), context);
  timed_data->Init(std::move(node));

  node_id_cache_.Add(cache_key, timed_data);
  return timed_data;
}

std::shared_ptr<TimedData> TimedDataServiceImpl::GetAliasTimedData(
    std::string_view alias,
    const scada::AggregateFilter& aggregation) {
  if (std::optional<scada::NodeId> node_id = ResolveNodeId(alias)) {
    // A node id this connection cannot resolve -- a namespace URI it does not
    // know, or a session's own `ns=` index -- names no node, and is no alias.
    if (node_id->is_null()) {
      return std::make_shared<ErrorTimedData>(
          std::string{alias},
          ToString16(scada::Status{scada::StatusCode::Bad_WrongNodeId}));
    }
    return GetNodeTimedData(*node_id, aggregation);
  }

  const auto alias_string = std::string{alias};
  const auto cache_key = std::make_pair(alias_string, aggregation);
  if (auto timed_data = alias_cache_.Find(cache_key))
    return timed_data;

  auto timed_data = std::make_shared<AliasTimedData>(alias_string);
  // Before the resolver, which may answer at once.
  alias_cache_.Add(cache_key, timed_data);

  std::weak_ptr<AliasTimedData> weak_timed_data = timed_data;
  alias_resolver_(
      alias_string,
      cancelation_.Bind(
          [this, weak_timed_data, alias_string, aggregation](
              const scada::Status& status, const scada::NodeId& node_id) {
            auto timed_data = weak_timed_data.lock();
            if (!timed_data)
              return;

            if (status) {
              timed_data->SetForwarded(GetNodeTimedData(node_id, aggregation));
            } else {
              // The alias may be added by the time it is asked for again.
              alias_cache_.Remove(std::make_pair(alias_string, aggregation));
              timed_data->SetForwarded(std::make_shared<ErrorTimedData>(
                  alias_string, ToString16(status)));
            }
          }));

  return timed_data;
}

bool TimedDataServiceImpl::HasPendingHistory() const {
  // An alias that has not resolved yet is also "pending": it has no fetcher
  // until the node lookup completes and it forwards to a TimedDataImpl, so
  // checking only the resolved entries would report quiet too early.
  bool pending = false;
  alias_cache_.ForEach([&pending](const std::shared_ptr<AliasTimedData>& data) {
    if (data && !data->is_forwarded())
      pending = true;
  });
  node_id_cache_.ForEach(
      [&pending](const std::shared_ptr<TimedDataImpl>& data) {
        if (data && data->HasPendingHistory())
          pending = true;
      });
  return pending;
}
