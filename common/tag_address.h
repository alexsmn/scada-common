#pragma once

#include "scada/node_id.h"

#include <string>
#include <string_view>
#include <unordered_map>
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

// Takes any text apart; one that is no address becomes a plain name.
TagAddress ParseTagAddress(std::string_view text);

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
class TagAddressIndex {
 public:
  // What an address names. `node_id` is null when nothing matches and when
  // several items do, which `ambiguous` tells apart.
  struct Match {
    NodeId node_id;
    bool ambiguous = false;
  };

  // Records that the data item `target` has the alias `alias`.
  void Add(std::string_view alias, const NodeId& target);

  Match Find(std::string_view address) const;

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

  size_t size_ = 0;
  Entries by_name_;
  // By `Program.Name\Item` without version and `DA`: what rule 3 looks up.
  Entries by_program_;
};

}  // namespace scada
