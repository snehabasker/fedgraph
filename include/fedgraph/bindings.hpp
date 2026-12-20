// Intermediate results: a column-major table of TermIds, one column per
// variable. Row count is stored explicitly so a pattern with no variables
// (all constants) can still say "1 row: it matched" or "0 rows".
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "fedgraph/dictionary.hpp"

namespace fedgraph {

struct Bindings {
  std::vector<std::string> vars;
  std::vector<std::vector<TermId>> cols;
  std::size_t num_rows = 0;

  [[nodiscard]] int Index(std::string_view var) const {
    for (std::size_t i = 0; i < vars.size(); ++i) {
      if (vars[i] == var) return static_cast<int>(i);
    }
    return -1;
  }
  std::vector<TermId>& AddColumn(std::string var) {
    vars.push_back(std::move(var));
    return cols.emplace_back();
  }
};

// What the executor measured: how much data crossed each source boundary.
struct Metrics {
  std::size_t sql_queries = 0;
  std::size_t rows_from_sql = 0;  // rows DuckDB returned to the engine
  std::size_t keys_to_sql = 0;    // keys the engine shipped to DuckDB (bind joins)
  std::size_t edges_touched = 0;  // adjacency entries read in the graph store
};

}  // namespace fedgraph
