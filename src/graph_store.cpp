#include "fedgraph/graph_store.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace fedgraph {

std::span<const TermId> Csr::Row(TermId node) const {
  return {targets.data() + offsets[node], offsets[node + 1] - offsets[node]};
}

namespace {

using PairsByRel = std::map<std::string, std::vector<std::pair<TermId, TermId>>>;

std::string ReadFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::runtime_error("cannot open " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return std::move(ss).str();
}

// CSR from (from, to) pairs: sort, count degrees into offsets, prefix-sum.
// Sorting first leaves each row's targets sorted (binary-searchable).
Csr BuildCsr(std::vector<std::pair<TermId, TermId>> pairs, std::size_t num_nodes,
             std::size_t* distinct_from) {
  std::sort(pairs.begin(), pairs.end());
  pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
  Csr csr;
  csr.offsets.assign(num_nodes + 1, 0);
  for (const auto& pr : pairs) ++csr.offsets[pr.first + 1];
  std::size_t distinct = 0;
  for (std::size_t i = 0; i < num_nodes; ++i) {
    if (csr.offsets[i + 1] > 0) ++distinct;
    csr.offsets[i + 1] += csr.offsets[i];
  }
  csr.targets.reserve(pairs.size());
  for (const auto& pr : pairs) csr.targets.push_back(pr.second);
  *distinct_from = distinct;
  return csr;
}

std::vector<Relation> BuildRelations(std::size_t num_nodes, PairsByRel by_rel) {
  std::vector<Relation> rels;
  for (auto& [name, pairs] : by_rel) {
    Relation r;
    r.name = name;
    std::vector<std::pair<TermId, TermId>> reversed;
    reversed.reserve(pairs.size());
    for (const auto& [s, o] : pairs) reversed.emplace_back(o, s);
    r.fwd = BuildCsr(std::move(pairs), num_nodes, &r.distinct_subjects);
    r.rev = BuildCsr(std::move(reversed), num_nodes, &r.distinct_objects);
    r.edges = r.fwd.targets.size();
    rels.push_back(std::move(r));
  }
  return rels;
}

TermId ParseId(std::string_view field, std::size_t num_nodes, std::size_t line) {
  TermId v = 0;
  const auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), v);
  if (ec != std::errc{} || ptr != field.data() + field.size() || v >= num_nodes) {
    throw std::runtime_error("edges.tsv line " + std::to_string(line) + ": bad node id '" +
                             std::string(field) + "'");
  }
  return v;
}

}  // namespace

GraphStore GraphStore::Load(const std::filesystem::path& dir, Dictionary& dict) {
  if (dict.size() != 0) throw std::logic_error("GraphStore must be loaded into an empty dictionary");
  GraphStore g;

  const std::string nodes = ReadFile(dir / "nodes.tsv");
  std::size_t start = 0;
  while (start < nodes.size()) {
    std::size_t end = nodes.find('\n', start);
    if (end == std::string::npos) end = nodes.size();
    std::string_view lei(nodes.data() + start, end - start);
    if (!lei.empty() && lei.back() == '\r') lei.remove_suffix(1);
    if (!lei.empty()) {
      if (dict.GetOrAdd(lei) != g.num_nodes_) throw std::runtime_error("duplicate LEI in nodes.tsv");
      ++g.num_nodes_;
    }
    start = end + 1;
  }

  const std::string edges = ReadFile(dir / "edges.tsv");
  PairsByRel by_rel;
  std::size_t line = 0;
  start = 0;
  while (start < edges.size()) {
    std::size_t end = edges.find('\n', start);
    if (end == std::string::npos) end = edges.size();
    std::string_view row(edges.data() + start, end - start);
    start = end + 1;
    ++line;
    if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
    if (row.empty()) continue;
    const std::size_t t1 = row.find('\t');
    const std::size_t t2 = row.find('\t', t1 + 1);
    if (t1 == std::string_view::npos || t2 == std::string_view::npos) {
      throw std::runtime_error("edges.tsv line " + std::to_string(line) + ": expected 3 fields");
    }
    const TermId s = ParseId(row.substr(0, t1), g.num_nodes_, line);
    const TermId o = ParseId(row.substr(t2 + 1), g.num_nodes_, line);
    by_rel[std::string(row.substr(t1 + 1, t2 - t1 - 1))].emplace_back(s, o);
  }
  g.relations_ = BuildRelations(g.num_nodes_, std::move(by_rel));
  return g;
}

GraphStore GraphStore::Build(const std::vector<std::string>& node_leis,
                             const std::vector<Edge>& edges, Dictionary& dict) {
  if (dict.size() != 0) throw std::logic_error("GraphStore must be built into an empty dictionary");
  GraphStore g;
  for (const auto& lei : node_leis) {
    if (dict.GetOrAdd(lei) != g.num_nodes_) throw std::invalid_argument("duplicate LEI");
    ++g.num_nodes_;
  }
  PairsByRel by_rel;
  for (const auto& e : edges) {
    if (e.s >= g.num_nodes_ || e.o >= g.num_nodes_) throw std::out_of_range("edge node index");
    by_rel[e.rel].emplace_back(e.s, e.o);
  }
  g.relations_ = BuildRelations(g.num_nodes_, std::move(by_rel));
  return g;
}

const Relation* GraphStore::Find(std::string_view name) const {
  for (const auto& r : relations_) {
    if (r.name == name) return &r;
  }
  return nullptr;
}

std::size_t GraphStore::num_edges() const {
  std::size_t n = 0;
  for (const auto& r : relations_) n += r.edges;
  return n;
}

}  // namespace fedgraph
