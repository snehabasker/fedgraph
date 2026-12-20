// Property test: random basic graph patterns over the fixture must give the
// oracle's answer under both planners. Seeded, so failures reproduce.
#include <gtest/gtest.h>

#include <random>

#include "fixture.hpp"

using namespace fedgraph;
using fedgraph::testing::Lei;
using fedgraph::testing::World;

namespace {

std::string RandomQuery(std::mt19937& rng) {
  const std::vector<std::string> rels = {"PARENT", "MANAGED"};
  const std::vector<std::pair<std::string, std::vector<std::string>>> attrs = {
      {"country", {"FR", "DE", "US", "GB", "IE"}},
      {"category", {"GENERAL", "FUND"}},
      {"hq_country", {"FR", "DE", "US"}},
  };
  const std::vector<std::string> evars = {"a", "b", "c", "d"};
  auto pick = [&](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng); };
  auto entity_term = [&]() -> std::string {
    if (pick(6) == 0) return "\"" + Lei(static_cast<int>(pick(12))) + "\"";
    return "?" + evars[pick(evars.size())];
  };

  const std::size_t n_patterns = 1 + pick(4);
  std::string body;
  for (std::size_t i = 0; i < n_patterns; ++i) {
    if (pick(3) != 0) {
      body += entity_term() + " <" + rels[pick(rels.size())] + "> " + entity_term() + " . ";
    } else {
      const auto& [col, values] = attrs[pick(attrs.size())];
      const std::string obj = pick(3) == 0 ? "?v" + col : "\"" + values[pick(values.size())] + "\"";
      body += entity_term() + " <" + col + "> " + obj + " . ";
    }
  }
  return "SELECT * WHERE { " + body + "}";
}

}  // namespace

TEST(RandomQueries, BothPlannersMatchTheOracle) {
  World w;
  std::mt19937 rng(20261220);
  int checked = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string q = RandomQuery(rng);
    std::vector<std::vector<std::string>> expected;
    try {
      expected = w.Oracle(q);
    } catch (const std::exception&) {
      continue;  // e.g. SELECT * with no variables is still valid; oracle errors are not
    }
    ASSERT_EQ(w.Run(q, PlannerMode::kNaive), expected) << q;
    ASSERT_EQ(w.Run(q, PlannerMode::kCost), expected) << q;
    ++checked;
  }
  EXPECT_GT(checked, 350);
}
