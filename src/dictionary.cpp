#include "fedgraph/dictionary.hpp"

#include <limits>
#include <stdexcept>

namespace fedgraph {

TermId Dictionary::GetOrAdd(std::string_view s) {
  if (auto it = index_.find(s); it != index_.end()) {
    return it->second;
  }
  if (strings_.size() >= std::numeric_limits<TermId>::max()) {
    throw std::length_error("dictionary full");
  }
  const auto id = static_cast<TermId>(strings_.size());
  const std::string& stored = strings_.emplace_back(s);
  index_.emplace(std::string_view(stored), id);
  return id;
}

std::optional<TermId> Dictionary::Find(std::string_view s) const {
  if (auto it = index_.find(s); it != index_.end()) {
    return it->second;
  }
  return std::nullopt;
}

std::string_view Dictionary::Get(TermId id) const {
  if (id >= strings_.size()) {
    throw std::out_of_range("unknown term id");
  }
  return strings_[id];
}

}  // namespace fedgraph
