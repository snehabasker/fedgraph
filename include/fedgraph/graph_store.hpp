// In-memory graph source: one forward and one reverse CSR adjacency per
// relation type. Node i of nodes.tsv is TermId i in the global dictionary
// (the store is loaded first), so adjacency is indexed by TermId directly;
// terms added later (LEIs only DuckDB knows) simply have no edges.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fedgraph/dictionary.hpp"

namespace fedgraph {

struct Csr {
  std::vector<std::uint32_t> offsets;  // size num_nodes + 1
  std::vector<TermId> targets;         // sorted within each node's range
  [[nodiscard]] std::span<const TermId> Row(TermId node) const;
};

struct Relation {
  std::string name;
  Csr fwd;  // subject -> objects
  Csr rev;  // object -> subjects
  std::size_t edges = 0;
  std::size_t distinct_subjects = 0;
  std::size_t distinct_objects = 0;
};

struct Edge {
  TermId s;
  std::string rel;
  TermId o;
};

class GraphStore {
public:
  // Reads <dir>/nodes.tsv and <dir>/edges.tsv. `dict` must be empty.
  static GraphStore Load(const std::filesystem::path& dir, Dictionary& dict);
  // For tests: build from LEIs + edges given by node index.
  static GraphStore Build(const std::vector<std::string>& node_leis,
                          const std::vector<Edge>& edges, Dictionary& dict);

  [[nodiscard]] const Relation* Find(std::string_view name) const;
  [[nodiscard]] const std::vector<Relation>& relations() const { return relations_; }
  [[nodiscard]] std::size_t num_nodes() const { return num_nodes_; }
  [[nodiscard]] std::size_t num_edges() const;
  [[nodiscard]] bool IsNode(TermId t) const { return t < num_nodes_; }

  [[nodiscard]] std::span<const TermId> Out(const Relation& r, TermId s) const {
    return IsNode(s) ? r.fwd.Row(s) : std::span<const TermId>{};
  }
  [[nodiscard]] std::span<const TermId> In(const Relation& r, TermId o) const {
    return IsNode(o) ? r.rev.Row(o) : std::span<const TermId>{};
  }

private:
  std::size_t num_nodes_ = 0;
  std::vector<Relation> relations_;
};

}  // namespace fedgraph
