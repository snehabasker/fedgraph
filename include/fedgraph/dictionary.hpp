// Global string dictionary: every LEI and attribute value the engine sees is
// encoded as a 32-bit TermId, so joins across sources compare integers.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace fedgraph {

using TermId = std::uint32_t;

class Dictionary {
public:
  TermId GetOrAdd(std::string_view s);
  [[nodiscard]] std::optional<TermId> Find(std::string_view s) const;
  [[nodiscard]] std::string_view Get(TermId id) const;
  [[nodiscard]] std::size_t size() const { return strings_.size(); }

private:
  std::deque<std::string> strings_;  // deque: element addresses never move
  std::unordered_map<std::string_view, TermId> index_;  // views into strings_
};

}  // namespace fedgraph
