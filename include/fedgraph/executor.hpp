// Executes a Plan: operator-at-a-time over materialized Bindings.
#pragma once

#include <string>
#include <vector>

#include "fedgraph/bindings.hpp"
#include "fedgraph/planner.hpp"

namespace fedgraph {

struct ExecResult {
  Bindings bindings;
  Metrics metrics;
  std::vector<std::size_t> step_rows;  // rows after each step (for EXPLAIN ANALYZE)
  std::vector<double> step_ms;
  double total_ms = 0;
};

ExecResult Execute(const Plan& plan, Catalog& cat);

// Rows as strings, in projection order (row count kept for zero-column projections).
std::vector<std::vector<std::string>> Materialize(const Bindings& b,
                                                  const std::vector<std::string>& projection,
                                                  const Dictionary& dict);

// Exposed for tests.
Bindings HashJoin(const Bindings& left, const Bindings& right);

}  // namespace fedgraph
