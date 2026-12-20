#include <gtest/gtest.h>

#include "fixture.hpp"

using namespace fedgraph;
using fedgraph::testing::Lei;
using fedgraph::testing::World;

TEST(HashJoin, JoinsOnAllSharedVariables) {
  Bindings l, r;
  l.vars = {"a", "b"};
  l.cols = {{1, 1, 2}, {10, 11, 10}};
  l.num_rows = 3;
  r.vars = {"b", "a", "c"};
  r.cols = {{10, 10, 11}, {1, 2, 2}, {100, 200, 300}};
  r.num_rows = 3;
  const Bindings out = HashJoin(l, r);
  EXPECT_EQ(out.vars, (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_EQ(out.num_rows, 2u);  // (1,10,100) and (2,10,200); (2,11) has no left match
}

TEST(HashJoin, ThreeSharedVariablesAreAllChecked) {
  // Key packs only the first two columns; the third must be verified on probe.
  Bindings l, r;
  l.vars = {"a", "b", "c"};
  l.cols = {{1, 1}, {2, 2}, {3, 4}};
  l.num_rows = 2;
  r.vars = {"a", "b", "c"};
  r.cols = {{1}, {2}, {4}};
  r.num_rows = 1;
  EXPECT_EQ(HashJoin(l, r).num_rows, 1u);
}

TEST(HashJoin, NoSharedVariablesIsACrossProduct) {
  Bindings l, r;
  l.vars = {"a"};
  l.cols = {{1, 2}};
  l.num_rows = 2;
  r.num_rows = 1;  // zero columns, one row: "a constant pattern matched"
  EXPECT_EQ(HashJoin(l, r).num_rows, 2u);
  r.num_rows = 0;
  EXPECT_EQ(HashJoin(l, r).num_rows, 0u);
}

class AgainstOracle : public ::testing::TestWithParam<std::string> {};

// Every query must give the oracle's answer under both planners.
TEST_P(AgainstOracle, BothPlannersMatch) {
  World w;
  const std::string q = GetParam();
  const auto expected = w.Oracle(q);
  EXPECT_EQ(w.Run(q, PlannerMode::kNaive), expected) << q;
  EXPECT_EQ(w.Run(q, PlannerMode::kCost), expected) << q;
}

INSTANTIATE_TEST_SUITE_P(
    Queries, AgainstOracle,
    ::testing::Values(
        // federated: graph pattern + attribute filters on both ends
        "SELECT ?a ?b WHERE { ?a <PARENT> ?b . ?a <country> \"FR\" . ?b <country> \"DE\" }",
        // two hops
        "SELECT ?a ?c WHERE { ?a <PARENT> ?b . ?b <PARENT> ?c }",
        // cycle closing: both ends already bound when the second edge runs
        "SELECT ?a ?b WHERE { ?a <PARENT> ?b . ?b <PARENT> ?a }",
        // constant object (fan-in), with names
        "SELECT ?a ?n WHERE { ?a <PARENT> \"" + Lei(3) + "\" . ?a <name> ?n }",
        // constant subject
        "SELECT ?m WHERE { \"" + Lei(0) + "\" <MANAGED> ?m }",
        // both constants (zero-column result)
        "SELECT * WHERE { \"" + Lei(0) + "\" <PARENT> \"" + Lei(1) + "\" . ?x <country> \"IE\" }",
        // a constant LEI that does not exist
        "SELECT ?a WHERE { ?a <PARENT> \"NOSUCHLEI0000000000\" }",
        // node 5 is missing from the table: joins must drop it
        "SELECT ?a ?c WHERE { ?a <PARENT> \"" + Lei(3) + "\" . ?a <country> ?c }",
        // value variable shared across two table units (same country)
        "SELECT ?a ?b WHERE { ?a <PARENT> ?b . ?a <country> ?c . ?b <country> ?c }",
        // two relations, mixed
        "SELECT ?a ?b ?m WHERE { ?a <PARENT> ?b . ?a <MANAGED> ?m . ?m <category> \"GENERAL\" }",
        // table-only query
        "SELECT ?x ?n WHERE { ?x <category> \"FUND\" . ?x <name> ?n }",
        // a filter that matches nothing
        "SELECT ?a WHERE { ?a <PARENT> ?b . ?b <country> \"JP\" }",
        // disconnected patterns: cross product
        "SELECT ?a ?x WHERE { ?a <MANAGED> \"" + Lei(9) + "\" . ?x <country> \"GB\" }",
        // quote in a value
        "SELECT ?a WHERE { ?a <MANAGED> ?m . ?m <name> \"O'Brien Capital\" }"));
