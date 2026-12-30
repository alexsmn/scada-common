#pragma once

#include "base/lifetime.h"
#include "scada/node_id.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scada {

// A tag address of a Vidicon display, taken apart for comparison:
//
//   {DA:\\HOST\Program.Name.3\Item.Path}
//
// The brace, the `DA:`/`AE:` prefix (before or after the computer's name) and
// letter case do not count. A name that is no address -- `u35_s1` -- is kept
// letter for letter, as aliases have always been compared.
struct TagAddress {
  // The computer's name, or empty when the address gives none.
  std::string host;
  // `Program.Name.3\Item.Path`, `[Short]Item.Path` or the plain name.
  std::string name;
};

// The short names of a project: `[Name]` in a tag address stands for the text
// configured for it on the server, which may use other short names. The rule,
// which the web client follows too (`tag-address.ts`):
//
// - The text is put in place of the name, brackets and all, and read again from
//   the same place, until no short name is left.
// - Letter case of the name does not count.
// - A name that is not configured, or is configured with different texts, stays
//   as written, and so does the rest of the address.
// - Names standing for each other without end leave the address as written.
class ShortNames {
 public:
  // Records that `name`, without its brackets, stands for `text`. An empty
  // text is one that is not configured yet.
  void Add(std::string_view name, std::string_view text);

  // `address` with its short names replaced.
  std::string Expand(std::string_view address) const;

  // The number of different names.
  size_t size() const { return texts_.size(); }

 private:
  // By the name in lower case; nullopt for a name with different texts.
  std::unordered_map<std::string, std::optional<std::string>> texts_;
};

// Takes any text apart; one that is no address becomes a plain name.
TagAddress ParseTagAddress(std::string_view text);

// Whether `text` is a tag address -- it names a computer or a program, or has a
// short name in it -- and not a plain name.
bool IsTagAddress(std::string_view text);

// The data items by the aliases configured for them, asked which one a tag
// address names. The rule, which the web client follows too
// (`tag-address.ts`; both are held to testdata/tag_address_cases.txt):
//
// 1. The alias must equal the whole address. A part of it never matches.
// 2. An address with a computer's name takes the alias with the same one, and
//    otherwise one that names no computer. An alias naming a computer answers
//    no other address.
// 3. An alarm server's address (`Program.NameAE.1\Item`) with no alias of its
//    own takes the item of that program's data server, `Program.Name` or
//    `Program.NameDA` of any version.
// 4. Several different items match: none is chosen.
//
// Short names are replaced first, in the address and in the aliases alike.
class TagAddressIndex {
 public:
  explicit TagAddressIndex(ShortNames short_names = {})
      : short_names_{std::move(short_names)} {}

  // What an address names. `node_id` is null when nothing matches and when
  // several items do, which `ambiguous` tells apart.
  struct Match {
    NodeId node_id;
    bool ambiguous = false;
  };

  // Records that the data item `target` has the alias `alias`.
  void Add(std::string_view alias, const NodeId& target);

  Match Find(std::string_view address) const;

  const ShortNames& short_names() const SCADA_LIFETIME_BOUND {
    return short_names_;
  }

  // The number of aliases recorded.
  size_t size() const { return size_; }

 private:
  struct Entry {
    std::string host;
    NodeId target;
  };
  using Entries = std::unordered_map<std::string, std::vector<Entry>>;

  static Match FindIn(const Entries& entries,
                      const std::string& key,
                      std::string_view host);

  ShortNames short_names_;
  size_t size_ = 0;
  Entries by_name_;
  // By `Program.Name\Item` without version and `DA`: what rule 3 looks up.
  Entries by_program_;
};

}  // namespace scada
