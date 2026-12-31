#include "common/format.h"

#include <algorithm>

#include "base/format.h"
#include "base/string_util.h"
#include "base/utf_convert.h"
#include "common/format.h"
#include "model/data_items_node_ids.h"
#include "node_service/node_util.h"
#include "scada/tvq.h"
#include <format>

std::u16string GetStatusMarks(const NodeRef& node, scada::Qualifier qualifier) {
  std::u16string marks;

  if (qualifier.failed())
    marks += u'Н';
  else if (qualifier.misconfigured())
    marks += u'К';
  else if (qualifier.offline())
    marks += u'С';

  if (qualifier.manual())
    marks += u'Р';
  else if (qualifier.backup())
    marks += u'2';

  if (IsInstanceOf(node, scada::data_items::id::DataItemType) &&
      node[scada::data_items::id::DataItemType_Locked].value().get_or(false))
    marks += u'Б';

  if (qualifier.stale())
    marks += u'У';

  if (qualifier.limit() != scada::Qualifier::LIMIT_NORMAL)
    marks += u'В';

  return marks;
}

void FmtAddMods(const NodeRef& node,
                scada::Qualifier qualifier,
                std::u16string& text,
                int flags) {
  if (const std::u16string marks = GetStatusMarks(node, qualifier);
      !marks.empty()) {
    text.insert(0, u"[" + marks + u"] ");
  }
}

TsFormatParams GetTsFormatParams(const NodeRef& node) {
  auto format = node.target(scada::data_items::id::HasTsFormat);
  if (!format) {
    return {};
  }

  return {
      .close_label =
          format[scada::data_items::id::TsFormatType_CloseLabel].value().get_or(
              scada::LocalizedText{}),
      .open_label =
          format[scada::data_items::id::TsFormatType_OpenLabel].value().get_or(
              scada::LocalizedText{})};
}

std::u16string FormatTsValue(const NodeRef& node,
                             const scada::Variant& value,
                             scada::Qualifier qualifier,
                             int flags) {
  std::u16string text;

  if (bool bool_value; value.get(bool_value)) {
    auto format_params = GetTsFormatParams(node);
    text = FormatTs(bool_value, format_params).text;
  }

  if ((flags & FORMAT_QUALITY) && qualifier.bad())
    text += u'?';

  if (flags & FORMAT_STATUS)
    FmtAddMods(node, qualifier, text, flags);

  return text;
}

// Reads the properties of a format an item names. It is a node beside the item,
// so reading the item alone does not bring them. Repeated calls cost nothing.
// Who shows live values hears of the arrival from TimedDataImpl, which loads
// the same nodes; this is for a value formatted without one.
void StartFetchFormat(const NodeRef& format) {
  format.StartFetch(NodeFetchStatus::NodeAndChildren);
  if (const NodeRef type = format.type_definition())
    type.StartFetch(NodeFetchStatus::NodeAndChildren);
}

// The pattern an analog item is shown by: the shared format it names, else its
// own. A shared format not read yet says nothing, and the own one stands in.
scada::String GetAnalogDisplayFormat(const NodeRef& node) {
  if (const NodeRef format =
          node.target(scada::data_items::id::HasAnalogFormat)) {
    StartFetchFormat(format);
    scada::Int32 decimals = 0;
    if (format[scada::data_items::id::AnalogFormatType_Decimals].value().get(
            decimals)) {
      return DisplayFormatForDecimals(decimals);
    }
  }
  return node[scada::data_items::id::AnalogItemType_DisplayFormat]
      .value()
      .get_or(scada::String());
}

TitFormatParams GetTitFormatParams(const NodeRef& node) {
  return {.display_format = GetAnalogDisplayFormat(node),
          .engineering_units =
              node[scada::data_items::id::AnalogItemType_EngineeringUnits]
                  .value()
                  .get_or(scada::LocalizedText())};
}

std::u16string FormatTitValue(const NodeRef& node,
                              const scada::Variant& value,
                              scada::Qualifier qualifier,
                              int flags) {
  std::u16string text;

  double double_value;
  if (value.get(double_value)) {
    auto format_params = GetTitFormatParams(node);
    text = UtfConvert<char16_t>(
        FormatFloat(double_value, format_params.display_format.c_str()));
    if ((flags & FORMAT_UNITS) && !format_params.engineering_units.empty()) {
      text += u' ';
      if (flags & FORMAT_COLOR)
        text += UtfConvert<char16_t>(std::format("&color:{};", 0x7f7f7f));
      text += format_params.engineering_units.text;
    }
  }

  if (qualifier.bad() && (flags & FORMAT_QUALITY))
    text += u'?';

  if (flags & FORMAT_STATUS)
    FmtAddMods(node, qualifier, text, flags);

  return text;
}

std::u16string FormatUnknownValue(const NodeRef& node,
                                  const scada::Variant& value,
                                  scada::Qualifier qualifier,
                                  int flags) {
  std::u16string text;

  if (scada::LocalizedText localized; value.get(localized)) {
    text = std::move(localized.text);
    if (flags & FORMAT_COLOR)
      EscapeColoredString(text);
  }

  if (qualifier.bad() && (flags & FORMAT_QUALITY))
    text += u'?';

  if (flags & FORMAT_STATUS)
    FmtAddMods(node, qualifier, text, flags);

  return text;
}

std::u16string FormatValue(const NodeRef& node,
                           const scada::Variant& value,
                           scada::Qualifier qualifier,
                           int flags) {
  if (IsInstanceOf(node, scada::data_items::id::DiscreteItemType))
    return FormatTsValue(node, value, qualifier, flags);
  else if (IsInstanceOf(node, scada::data_items::id::AnalogItemType))
    return FormatTitValue(node, value, qualifier, flags);
  else
    return FormatUnknownValue(node, value, qualifier, flags);
}
