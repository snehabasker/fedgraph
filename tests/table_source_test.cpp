#include <gtest/gtest.h>

#include "fixture.hpp"

using namespace fedgraph;
using fedgraph::testing::Lei;
using fedgraph::testing::World;

TEST(TableSource, StatsAndSelectivity) {
  World w;
  EXPECT_EQ(w.table->row_count(), 13u);
  EXPECT_DOUBLE_EQ(w.table->EqSelectivity("country", "FR"), 4.0 / 13.0);
  EXPECT_DOUBLE_EQ(w.table->EqSelectivity("country", "JP"), 0.0);
  EXPECT_DOUBLE_EQ(w.table->NonNullFraction("hq_country"), 11.0 / 13.0);
  EXPECT_EQ(w.table->Stats("country").ndv, 5u);  // FR DE US GB IE
}

TEST(TableSource, ScanPushesFiltersAndDropsNullOutputs) {
  World w;
  AttrUnit u;
  u.subject = Term::Var("x");
  u.filters = {{"country", "US"}};
  u.outputs = {{"hq_country", "h"}};
  Metrics m;
  const Bindings b = w.table->Scan(u, m);
  // US: 3 (Delta), 4 (Epsilon, hq NULL -> dropped), 11 (Lambda).
  EXPECT_EQ(b.num_rows, 2u);
  EXPECT_EQ(m.sql_queries, 1u);
  EXPECT_EQ(m.rows_from_sql, 2u);
  EXPECT_EQ(b.vars, (std::vector<std::string>{"x", "h"}));
}

TEST(TableSource, SameVarOnTwoColumnsMeansEqual) {
  World w;
  AttrUnit u;
  u.subject = Term::Var("x");
  u.outputs = {{"country", "c"}, {"hq_country", "c"}};
  const std::string sql = TableSource::ScanSql(u, false);
  EXPECT_NE(sql.find("e.country = e.hq_country"), std::string::npos);
  Metrics m;
  const Bindings b = w.table->Scan(u, m);
  EXPECT_EQ(b.vars.size(), 2u);  // ?x and ?c once
  // Equal & non-NULL: 0,2,3,6,8,9,10,11,13 -> 9 rows
  EXPECT_EQ(b.num_rows, 9u);
}

TEST(TableSource, LookupOnlyReturnsShippedKeys) {
  World w;
  AttrUnit u;
  u.subject = Term::Var("x");
  u.filters = {{"category", "FUND"}};
  std::vector<TermId> keys = {w.dict.GetOrAdd(Lei(2)), w.dict.GetOrAdd(Lei(3)),
                              w.dict.GetOrAdd(Lei(9))};
  Metrics m;
  const Bindings b = w.table->Lookup(u, keys, m);
  EXPECT_EQ(m.keys_to_sql, 3u);
  EXPECT_EQ(b.num_rows, 2u);  // 2 and 9 are funds, 3 is not
  // A second lookup must not see the first call's keys.
  std::vector<TermId> one = {w.dict.GetOrAdd(Lei(6))};
  EXPECT_EQ(w.table->Lookup(u, one, m).num_rows, 1u);
}

TEST(TableSource, ConstantSubjectAndQuotedValue) {
  World w;
  AttrUnit u;
  u.subject = Term::Const(Lei(8));
  u.filters = {{"name", "O'Brien Capital"}};
  Metrics m;
  const Bindings b = w.table->Scan(u, m);
  EXPECT_EQ(b.num_rows, 1u);
  EXPECT_TRUE(b.vars.empty());
}
