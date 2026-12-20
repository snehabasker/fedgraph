#include <gtest/gtest.h>

#include "fixture.hpp"

using namespace fedgraph;
using fedgraph::testing::Lei;
using fedgraph::testing::World;

TEST(Planner, GroupsAttributePatternsBySubject) {
  World w;
  const auto units = BuildUnits(
      ParseQuery("SELECT * WHERE { ?a <PARENT> ?b . ?a <country> \"FR\" . ?a <name> ?n . "
                 "?b <country> \"US\" }"),
      *w.cat);
  ASSERT_EQ(units.size(), 3u);  // graph, table(?a: 2 patterns), table(?b)
  EXPECT_EQ(units[1].kind, Unit::Kind::kTable);
  EXPECT_EQ(units[1].attr.filters.size(), 1u);
  EXPECT_EQ(units[1].attr.outputs.size(), 1u);
  EXPECT_EQ(units[1].vars, (std::vector<std::string>{"a", "n"}));
}

TEST(Planner, RejectsUnknownPredicateAndTypeConflicts) {
  World w;
  EXPECT_THROW(BuildUnits(ParseQuery("SELECT * WHERE { ?a <NOPE> ?b }"), *w.cat), PlanError);
  // ?n is an attribute value, then used as an entity.
  EXPECT_THROW(BuildUnits(ParseQuery("SELECT * WHERE { ?a <name> ?n . ?n <PARENT> ?b }"), *w.cat),
               PlanError);
}

TEST(Planner, EstimatesUseStatsAndExactConstantDegrees) {
  World w;
  const auto units = BuildUnits(
      ParseQuery("SELECT * WHERE { ?a <PARENT> \"" + Lei(3) + "\" . ?b <country> \"FR\" . "
                 "?c <PARENT> ?d }"),
      *w.cat);
  EXPECT_DOUBLE_EQ(units[0].est_rows, 3.0);  // exact in-degree of node 3
  EXPECT_DOUBLE_EQ(units[1].est_rows, 4.0);  // 13 rows * 4/13
  EXPECT_DOUBLE_EQ(units[2].est_rows, 7.0);  // PARENT edges after dedup
}

TEST(Planner, NaiveKeepsQueryOrderAndOnlyScans) {
  World w;
  const Plan p = MakePlan(
      ParseQuery("SELECT * WHERE { ?a <PARENT> ?b . ?b <country> \"US\" }"), *w.cat,
      PlannerMode::kNaive);
  ASSERT_EQ(p.steps.size(), 2u);
  EXPECT_EQ(p.steps[0].unit, 0u);
  EXPECT_EQ(p.steps[1].unit, 1u);
  for (const auto& s : p.steps) EXPECT_EQ(s.method, Method::kScan);
}

TEST(Planner, CostStartsSmallAndBindsIntoTheGraph) {
  World w;
  // The constant-subject pattern has 1 row; everything else should bind off it.
  const Plan p = MakePlan(
      ParseQuery("SELECT * WHERE { ?x <PARENT> ?y . \"" + Lei(0) + "\" <PARENT> ?x }"), *w.cat,
      PlannerMode::kCost);
  ASSERT_EQ(p.steps.size(), 2u);
  EXPECT_EQ(p.steps[0].unit, 1u);
  EXPECT_EQ(p.steps[1].method, Method::kBind);
  EXPECT_EQ(p.steps[1].bind_var, "x");
}

TEST(Planner, ExplainShowsEstimatesAndQError) {
  World w;
  const Plan p = MakePlan(ParseQuery("SELECT * WHERE { ?a <PARENT> ?b }"), *w.cat,
                          PlannerMode::kCost);
  const std::vector<std::size_t> actual = {14};
  const std::string text = p.Explain(&actual);
  EXPECT_NE(text.find("est rows 7"), std::string::npos);
  EXPECT_NE(text.find("q-error 2.0"), std::string::npos);
}
