#pragma once

#include "common/format.h"
#include "node_service/node_ref.h"

// The letters `FormatValue` puts in brackets before a value that is not plainly
// good, one for each thing to say of it; empty for a good one.
std::u16string GetStatusMarks(const NodeRef& node, scada::Qualifier qualifier);

std::u16string FormatValue(const NodeRef& node,
                           const scada::Variant& value,
                           scada::Qualifier qualifier,
                           int flags = FORMAT_DEFAULT);
