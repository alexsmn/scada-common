#pragma once

#include "events/event_observer.h"
#include "scada/aggregate_filter.h"
#include "scada/client_monitored_item.h"
#include "timed_data/base_timed_data.h"
#include "timed_data/timed_data_context.h"

#include <boost/signals2/connection.hpp>
#include <memory>

class TimedDataFetcher;

class TimedDataImpl : public std::enable_shared_from_this<TimedDataImpl>,
                      private TimedDataContext,
                      public BaseTimedData,
                      private EventObserver {
 public:
  TimedDataImpl(scada::AggregateFilter aggregate_filter,
                TimedDataContext context);
  ~TimedDataImpl();

  void Init(NodeRef node);

  // TimedData overrides
  virtual std::string GetFormula(bool aliases) const override;
  virtual scada::LocalizedText GetTitle() const override;
  virtual NodeRef GetNode() const override;
  virtual const EventSet* GetEvents() const override;
  virtual void Acknowledge() override;

 protected:
  // TimedData
  virtual void OnObservedRangesChanged() override;

 private:
  void SetNode(const NodeRef& node);

  // Loads the shared format the node is shown by, if it names one, and tells
  // the observers once it is there and whenever it changes: the format is a
  // node of its own, which nobody watching this node would hear of.
  void FetchSharedFormat();

  // Follows |format| from now on in place of the one followed before.
  void WatchSharedFormat(const NodeRef& format);

  void OnChannelData(const scada::DataValue& data_value);

  void OnNodeSemanticChanged(const scada::NodeId& node_id);

  // EventObserver; also connected to the node's model-changed signal.
  virtual void OnModelChanged(const scada::ModelChangeEvent& event) override;
  virtual void OnItemEventsChanged(const scada::NodeId& node_id,
                                   const EventSet& events) override;

  const scada::AggregateFilter aggregate_filter_;

  NodeRef node_;
  scada::monitored_item monitored_item_;

  const std::shared_ptr<TimedDataFetcher> timed_data_fetcher_;

  boost::signals2::scoped_connection node_semantic_changed_connection_;
  boost::signals2::scoped_connection model_changed_connection_;

  // The shared format followed; null when the node names none.
  scada::NodeId shared_format_id_;
  boost::signals2::scoped_connection shared_format_changed_connection_;
};
