#pragma once

#include "scada/node_id.h"
#include "scada/status_or.h"
#include "scada/variant.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// Object types as templates of ordinary tags (ADR 0019,
// docs/adr/0019-object-types-as-templates.md): the two texts the
// configuration stores for them, and what fills them in. A type is an
// ObjectTemplateType node, its tags are TemplateTagType nodes, and an object
// is a DataGroupType node with a HasTemplate reference.
namespace scada {

// What an object was created from its type with, stored on its group as the
// JSON text of DataGroupType.TemplateParameters. Kept rather than read back
// from the group, so that renaming the object does not make its tags look
// changed by hand.
struct TemplateParameters {
  // The object's name when it was created.
  std::string name;
  // The source device, as a formula names one: `MODBUS_DEVICES.3`. May be
  // empty when no setting of the type uses it.
  std::string device;
  // The first address of the object on that device.
  std::optional<std::int64_t> address;

  bool operator==(const TemplateParameters&) const = default;
};

// The settings of a type's tag, stored as the JSON text of
// TemplateTagType.Settings: text by the BrowseName of a property (`LimitHi`)
// or reference (`HasTsFormat`) of the tag's type.
using TemplateSettings = std::map<std::string, std::string>;

// Reads TemplateParameters: a JSON object of `name`, `device` (strings) and
// `address` (an integer), each optional. An empty text is empty parameters.
// Bad_CantParseString for anything else, an unknown member included.
StatusOr<TemplateParameters> ParseTemplateParameters(std::string_view text);

// Writes `parameters` as ParseTemplateParameters reads them, members in a
// fixed order and unset ones left out.
std::string FormatTemplateParameters(const TemplateParameters& parameters);

// Reads TemplateSettings: a JSON object whose values are all strings. An
// empty text is no settings; Bad_CantParseString for anything else.
StatusOr<TemplateSettings> ParseTemplateSettings(std::string_view text);

// Writes `settings` as ParseTemplateSettings reads them, sorted by name, so
// equal settings give equal text.
std::string FormatTemplateSettings(const TemplateSettings& settings);

// Fills `{name}`, `{device}`, `{address}` and `{address+N}` in `text` from
// `parameters`. Every other brace is kept as it is, since a formula braces
// its operands: `{{device}!HOLDREG:INT16:{address+2}}` becomes
// `{MODBUS_DEVICES.3!HOLDREG:INT16:102}`. Bad_CantParseString when `{address`
// is followed by anything else or the sum overflows, and
// Bad_WrongCallArguments when `text` needs a device or an address the
// parameters do not have.
StatusOr<std::string> ExpandTemplateText(std::string_view text,
                                         const TemplateParameters& parameters);

// Reads an expanded setting as a value of `type`, the type its property is
// stored with. Booleans are `true` and `false`; a NodeId is written as a
// stored reference is (`TS_PARAMS.3` or `nsu=<uri>;i=3`). An empty text is a
// null value, whatever the type. Bad_WrongTypeId when `text` is not such a
// value, or the type has no text form here.
StatusOr<Variant> ParseTemplateValue(std::string_view text, Variant::Type type);

}  // namespace scada
