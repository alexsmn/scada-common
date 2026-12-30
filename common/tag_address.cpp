#include "common/tag_address.h"

#include <algorithm>
#include <optional>

namespace scada {

namespace {

constexpr std::string_view kHostPrefix = R"(\\)";

// Letter case of ASCII only: program names are ASCII, and folding the rest
// takes tables that the two clients would have to share.
std::string Fold(std::string_view text) {
  std::string folded{text};
  for (char& c : folded) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  return folded;
}

std::string_view Trim(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  return text;
}

// Drops the prefix telling a data tag from an alarm tag.
void DropKind(std::string_view& text) {
  const std::string kind = Fold(text.substr(0, 3));
  if (kind == "da:" || kind == "ae:")
    text.remove_prefix(3);
}

// `program` without its version, a last `.<digits>`.
std::string_view WithoutVersion(std::string_view program) {
  const size_t dot = program.find_last_of('.');
  if (dot == std::string_view::npos || dot + 1 == program.size())
    return program;
  const std::string_view version = program.substr(dot + 1);
  return version.find_first_not_of("0123456789") == std::string_view::npos
             ? program.substr(0, dot)
             : program;
}

struct ProgramItem {
  std::string_view program;
  std::string_view item;
};

// Splits a folded `program\item`, or nullopt for any other name.
std::optional<ProgramItem> SplitProgram(std::string_view name) {
  const size_t delimiter = name.find('\\');
  if (delimiter == std::string_view::npos || name.starts_with('['))
    return std::nullopt;
  return ProgramItem{.program = WithoutVersion(name.substr(0, delimiter)),
                     .item = name.substr(delimiter + 1)};
}

std::string ProgramKey(std::string_view program, std::string_view item) {
  std::string key{program};
  key += '\\';
  key += item;
  return key;
}

}  // namespace

TagAddress ParseTagAddress(std::string_view text) {
  text = Trim(text);
  if (text.size() >= 2 && text.front() == '{' && text.back() == '}')
    text = Trim(text.substr(1, text.size() - 2));

  TagAddress address;
  DropKind(text);
  if (text.starts_with(kHostPrefix)) {
    const size_t end = text.find('\\', kHostPrefix.size());
    if (end != std::string_view::npos) {
      address.host =
          Fold(text.substr(kHostPrefix.size(), end - kHostPrefix.size()));
      text.remove_prefix(end + 1);
      DropKind(text);
    }
  }
  const bool is_address =
      text.starts_with('[') || text.find('\\') != std::string_view::npos;
  address.name = is_address ? Fold(text) : std::string{text};
  return address;
}

void TagAddressIndex::Add(std::string_view alias, const NodeId& target) {
  TagAddress address = ParseTagAddress(alias);
  if (address.name.empty() || target.is_null())
    return;
  ++size_;
  if (std::optional<ProgramItem> parts = SplitProgram(address.name)) {
    std::string_view program = parts->program;
    if (program.ends_with("da"))
      program.remove_suffix(2);
    by_program_[ProgramKey(program, parts->item)].push_back(
        {.host = address.host, .target = target});
  }
  by_name_[std::move(address.name)].push_back(
      {.host = std::move(address.host), .target = target});
}

TagAddressIndex::Match TagAddressIndex::Find(std::string_view text) const {
  const TagAddress address = ParseTagAddress(text);
  Match match = FindIn(by_name_, address.name, address.host);
  if (match.ambiguous || !match.node_id.is_null())
    return match;
  const std::optional<ProgramItem> parts = SplitProgram(address.name);
  if (!parts || !parts->program.ends_with("ae"))
    return match;
  return FindIn(by_program_,
                ProgramKey(parts->program.substr(0, parts->program.size() - 2),
                           parts->item),
                address.host);
}

// static
TagAddressIndex::Match TagAddressIndex::FindIn(const Entries& entries,
                                               const std::string& key,
                                               std::string_view host) {
  const auto i = entries.find(key);
  if (i == entries.end())
    return {};
  const std::vector<Entry>& found = i->second;
  // The address's own computer first, then an alias that names none.
  if (std::ranges::find(found, host, &Entry::host) == found.end())
    host = {};
  Match match;
  for (const Entry& entry : found) {
    if (entry.host != host || entry.target == match.node_id)
      continue;
    if (!match.node_id.is_null())
      return {.ambiguous = true};
    match.node_id = entry.target;
  }
  return match;
}

}  // namespace scada
