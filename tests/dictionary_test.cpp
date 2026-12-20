#include <gtest/gtest.h>

#include <string>

#include "fedgraph/dictionary.hpp"

using fedgraph::Dictionary;

TEST(Dictionary, SameStringSameId) {
  Dictionary d;
  const auto a = d.GetOrAdd("FR");
  const auto b = d.GetOrAdd("US");
  EXPECT_NE(a, b);
  EXPECT_EQ(d.GetOrAdd("FR"), a);
  EXPECT_EQ(d.size(), 2u);
  EXPECT_EQ(d.Get(b), "US");
}

TEST(Dictionary, FindDoesNotInsert) {
  Dictionary d;
  EXPECT_FALSE(d.Find("missing").has_value());
  EXPECT_EQ(d.size(), 0u);
}

TEST(Dictionary, ViewsStayValidWhileGrowing) {
  // Keys are string_views into stored strings; growth must not move them.
  Dictionary d;
  for (int i = 0; i < 10000; ++i) d.GetOrAdd("value-" + std::to_string(i));
  for (int i = 0; i < 10000; ++i) {
    ASSERT_EQ(d.Find("value-" + std::to_string(i)), static_cast<fedgraph::TermId>(i));
  }
}

TEST(Dictionary, UnknownIdThrows) {
  Dictionary d;
  EXPECT_THROW((void)d.Get(0), std::out_of_range);
}
