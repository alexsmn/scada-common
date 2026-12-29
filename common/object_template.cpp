#include "common/object_template.h"

#include "base/format.h"
#include "base/utf_convert.h"
#include "model/node_id_util.h"
#include "scada/localized_text.h"

#include <boost/json/object.hpp>
#include <boost/json/parse.hpp>
#include <boost/json/serialize.hpp>

#include <cmath>
#include <limits>

namespace scada {

namespace {

constexpr std::string_view kNameToken = "{name}";
constexpr std::string_view kDeviceToken = "{device}";
constexpr std::string_view kAddressPrefix = "{address";

// Parses the whole of `text` as a number.
template <class T>
std::optional<T> ParseNumber(std::string_view text) {
  T value{};
  return Parse(text, value) ? std::optional<T>{value} : std::nullopt;
}

// The JSON object `text` holds, or nullopt when it holds something else.
std::optional<boost::json::object> ParseObject(std::string_view text) {
  boost::system::error_code error;
  const boost::json::value value = boost::json::parse(text, error);
  if (error || !value.is_object()) {
    return std::nullopt;
  }
  return value.get_object();
}

// Reads `+N}` or `}` at the start of `text`: the rest of an address token.
// Sets `length` to what it took.
std::optional<std::int64_t> ParseAddressOffset(std::string_view text,
                                               std::size_t& length) {
  const std::size_t close = text.find('}');
  if (close == std::string_view::npos) {
    return std::nullopt;
  }
  length = close + 1;
  if (close == 0) {
    return 0;
  }
  if (text.front() != '+' || close == 1 || text[1] == '-') {
    return std::nullopt;
  }
  return ParseNumber<std::int64_t>(text.substr(1, close - 1));
}

}  // namespace

StatusOr<TemplateParameters> ParseTemplateParameters(std::string_view text) {
  TemplateParameters parameters;
  if (text.empty()) {
    return parameters;
  }
  const auto object = ParseObject(text);
  if (!object) {
    return StatusCode::Bad_CantParseString;
  }
  for (const auto& [key, value] : *object) {
    if (key == "name" && value.is_string()) {
      parameters.name = value.get_string();
    } else if (key == "device" && value.is_string()) {
      parameters.device = value.get_string();
    } else if (key == "address" && value.is_int64()) {
      parameters.address = value.get_int64();
    } else {
      return StatusCode::Bad_CantParseString;
    }
  }
  return parameters;
}

std::string FormatTemplateParameters(const TemplateParameters& parameters) {
  boost::json::object object;
  if (!parameters.name.empty()) {
    object["name"] = parameters.name;
  }
  if (!parameters.device.empty()) {
    object["device"] = parameters.device;
  }
  if (parameters.address) {
    object["address"] = *parameters.address;
  }
  return boost::json::serialize(object);
}

StatusOr<TemplateSettings> ParseTemplateSettings(std::string_view text) {
  TemplateSettings settings;
  if (text.empty()) {
    return settings;
  }
  const auto object = ParseObject(text);
  if (!object) {
    return StatusCode::Bad_CantParseString;
  }
  for (const auto& [key, value] : *object) {
    if (!value.is_string()) {
      return StatusCode::Bad_CantParseString;
    }
    settings.emplace(key, value.get_string());
  }
  return settings;
}

std::string FormatTemplateSettings(const TemplateSettings& settings) {
  boost::json::object object;
  for (const auto& [name, value] : settings) {
    object[name] = value;
  }
  return boost::json::serialize(object);
}

StatusOr<std::string> ExpandTemplateText(std::string_view text,
                                         const TemplateParameters& parameters) {
  std::string result;
  while (!text.empty()) {
    if (text.starts_with(kNameToken)) {
      result += parameters.name;
      text.remove_prefix(kNameToken.size());
    } else if (text.starts_with(kDeviceToken)) {
      if (parameters.device.empty()) {
        return StatusCode::Bad_WrongCallArguments;
      }
      result += parameters.device;
      text.remove_prefix(kDeviceToken.size());
    } else if (text.starts_with(kAddressPrefix)) {
      text.remove_prefix(kAddressPrefix.size());
      std::size_t length = 0;
      const std::optional<std::int64_t> offset =
          ParseAddressOffset(text, length);
      if (!offset) {
        return StatusCode::Bad_CantParseString;
      }
      if (!parameters.address) {
        return StatusCode::Bad_WrongCallArguments;
      }
      if (*parameters.address >
          std::numeric_limits<std::int64_t>::max() - *offset) {
        return StatusCode::Bad_CantParseString;
      }
      result += std::to_string(*parameters.address + *offset);
      text.remove_prefix(length);
    } else {
      result += text.front();
      text.remove_prefix(1);
    }
  }
  return result;
}

StatusOr<Variant> ParseTemplateValue(std::string_view text,
                                     Variant::Type type) {
  if (text.empty()) {
    return Variant{};
  }
  switch (type) {
    case Variant::BOOL:
      if (text == "true" || text == "false") {
        return Variant{text == "true"};
      }
      return StatusCode::Bad_WrongTypeId;
    case Variant::STRING:
      return Variant{String{text}};
    case Variant::LOCALIZED_TEXT:
      return Variant{LocalizedText{UtfConvert<char16_t>(text)}};
    case Variant::NODE_ID: {
      const NodeId node_id =
          NodeIdFromStoredString(text, NamespaceIndexForUri{});
      if (node_id.is_null()) {
        return StatusCode::Bad_WrongTypeId;
      }
      return Variant{node_id};
    }
    case Variant::DOUBLE:
      // A NaN never equals itself, so it would always look changed by hand.
      if (const auto number = ParseNumber<double>(text);
          number && std::isfinite(*number)) {
        return Variant{*number};
      }
      return StatusCode::Bad_WrongTypeId;
    case Variant::INT8:
    case Variant::UINT8:
    case Variant::INT16:
    case Variant::UINT16:
    case Variant::INT32:
    case Variant::UINT32:
    case Variant::INT64:
    case Variant::UINT64:
      if (const auto number = ParseNumber<std::int64_t>(text)) {
        Variant value{*number};
        // The conversion back catches a number the narrower type cut off.
        if (Variant narrow = value; narrow.ChangeType(type)) {
          Variant check = narrow;
          if (check.ChangeType(Variant::INT64) && check == value) {
            return narrow;
          }
        }
      }
      return StatusCode::Bad_WrongTypeId;
    default:
      return StatusCode::Bad_WrongTypeId;
  }
}

}  // namespace scada
