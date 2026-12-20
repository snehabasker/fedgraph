// A small SPARQL subset: a SELECT over one basic graph pattern.
//
//   SELECT ?a ?b WHERE {
//     ?a <IS_ULTIMATELY_CONSOLIDATED_BY> ?b .
//     ?a <country> "FR" .
//     ?b <country> "US" .
//   }
//
// Predicates are relation types (answered by the graph store) or entity
// attribute columns (answered by DuckDB); see Catalog for which is which.
// Terms are ?variables or "quoted constants" (an LEI, or an attribute value).
#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fedgraph {

struct Term {
  enum class Kind { kVar, kConst };
  Kind kind = Kind::kVar;
  std::string text;  // variable name without '?', or the constant's value

  [[nodiscard]] bool IsVar() const { return kind == Kind::kVar; }
  static Term Var(std::string name) { return {Kind::kVar, std::move(name)}; }
  static Term Const(std::string value) { return {Kind::kConst, std::move(value)}; }
  bool operator==(const Term&) const = default;
};

struct TriplePattern {
  Term s;
  std::string pred;
  Term o;
};

struct Query {
  std::vector<std::string> select;  // empty with select_all = SELECT *
  bool select_all = false;
  std::vector<TriplePattern> where;

  // Variables in order of first appearance in WHERE (what SELECT * returns).
  [[nodiscard]] std::vector<std::string> AllVars() const;
  // The projection: `select`, or AllVars() for SELECT *.
  [[nodiscard]] std::vector<std::string> Projection() const;
};

class ParseError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

Query ParseQuery(std::string_view text);

}  // namespace fedgraph
