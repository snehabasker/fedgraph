#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "fedgraph/graph_store.hpp"

using namespace fedgraph;
namespace fs = std::filesystem;

namespace {

std::vector<TermId> ToVec(std::span<const TermId> s) { return {s.begin(), s.end()}; }

}  // namespace

TEST(GraphStore, BuildsSortedDeduplicatedAdjacencyBothWays) {
  Dictionary d;
  const GraphStore g = GraphStore::Build(
      {"A", "B", "C", "D"},
      {{0, "R", 2}, {0, "R", 1}, {3, "R", 1}, {0, "R", 1}, {1, "S", 0}}, d);
  ASSERT_EQ(g.num_nodes(), 4u);
  const Relation* r = g.Find("R");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->edges, 3u);  // duplicate 0->1 stored once
  EXPECT_EQ(ToVec(g.Out(*r, 0)), (std::vector<TermId>{1, 2}));
  EXPECT_EQ(ToVec(g.In(*r, 1)), (std::vector<TermId>{0, 3}));
  EXPECT_EQ(r->distinct_subjects, 2u);
  EXPECT_EQ(r->distinct_objects, 2u);
  EXPECT_EQ(g.num_edges(), 4u);
  EXPECT_EQ(g.Find("missing"), nullptr);
}

TEST(GraphStore, TermsBeyondNodesHaveNoEdges) {
  Dictionary d;
  const GraphStore g = GraphStore::Build({"A", "B"}, {{0, "R", 1}}, d);
  const TermId later = d.GetOrAdd("only-in-duckdb");
  EXPECT_FALSE(g.IsNode(later));
  EXPECT_TRUE(g.Out(*g.Find("R"), later).empty());
}

TEST(GraphStore, RequiresEmptyDictionary) {
  Dictionary d;
  d.GetOrAdd("x");
  EXPECT_THROW(GraphStore::Build({"A"}, {}, d), std::logic_error);
}

TEST(GraphStore, LoadsTsvFiles) {
  const fs::path dir = fs::temp_directory_path() / "fedgraph_graph_load";
  fs::create_directories(dir);
  std::ofstream(dir / "nodes.tsv", std::ios::binary) << "AAA\r\nBBB\nCCC\n";
  std::ofstream(dir / "edges.tsv", std::ios::binary) << "0\tR\t1\n2\tR\t1\n1\tS\t0\n";
  Dictionary d;
  const GraphStore g = GraphStore::Load(dir, d);
  EXPECT_EQ(g.num_nodes(), 3u);
  EXPECT_EQ(d.Get(0), "AAA");  // CR stripped
  EXPECT_EQ(ToVec(g.In(*g.Find("R"), 1)), (std::vector<TermId>{0, 2}));
  fs::remove_all(dir);
}

TEST(GraphStore, LoadRejectsBadNodeId) {
  const fs::path dir = fs::temp_directory_path() / "fedgraph_graph_bad";
  fs::create_directories(dir);
  std::ofstream(dir / "nodes.tsv", std::ios::binary) << "AAA\nBBB\n";
  std::ofstream(dir / "edges.tsv", std::ios::binary) << "0\tR\t7\n";
  Dictionary d;
  EXPECT_THROW(GraphStore::Load(dir, d), std::runtime_error);
  fs::remove_all(dir);
}
