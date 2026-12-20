#include <gtest/gtest.h>

#include "fedgraph/query.hpp"

using namespace fedgraph;

TEST(Query, ParsesSelectWithPatterns) {
  const Query q = ParseQuery(R"(
    # French subsidiaries of US groups
    SELECT ?a ?b WHERE {
      ?a <IS_ULTIMATELY_CONSOLIDATED_BY> ?b .
      ?a <country> "FR" .
      ?b <country> "US"
    })");
  ASSERT_EQ(q.where.size(), 3u);
  EXPECT_EQ(q.select, (std::vector<std::string>{"a", "b"}));
  EXPECT_EQ(q.where[0].pred, "IS_ULTIMATELY_CONSOLIDATED_BY");
  EXPECT_TRUE(q.where[1].s.IsVar());
  EXPECT_EQ(q.where[2].o, Term::Const("US"));
}

TEST(Query, SelectStarProjectsAllVarsInOrder) {
  const Query q = ParseQuery("select * where { ?x <name> ?n . ?x <R> ?y . }");
  EXPECT_TRUE(q.select_all);
  EXPECT_EQ(q.Projection(), (std::vector<std::string>{"x", "n", "y"}));
}

TEST(Query, EscapedQuoteInLiteral) {
  const Query q = ParseQuery(R"(SELECT ?x WHERE { ?x <name> "O\"Brien" })");
  EXPECT_EQ(q.where[0].o.text, "O\"Brien");
}

TEST(Query, Errors) {
  EXPECT_THROW(ParseQuery("WHERE { ?a <r> ?b }"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?a { ?a <r> ?b }"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?a WHERE { }"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?a WHERE { ?a <r> \"open }"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?a WHERE { ?a <r ?b }"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?z WHERE { ?a <r> ?b }"), ParseError);  // ?z not in WHERE
  EXPECT_THROW(ParseQuery("SELECT ?a WHERE { ?a <r> ?b } trailing"), ParseError);
  EXPECT_THROW(ParseQuery("SELECT ?a WHERE { ?a <r> ?b ?c <r> ?d }"), ParseError);  // missing '.'
}
