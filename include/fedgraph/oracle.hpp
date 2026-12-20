// Correctness oracle and single-engine baseline: the same query translated to
// SQL over ONE DuckDB database that holds both the entity table and the edge
// table (data/all.duckdb) - i.e. what you get if you move all the data into
// one engine first. Tests compare fedgraph's answers to it row for row.
#pragma once

#include <string>
#include <vector>

#include "fedgraph/duck.hpp"
#include "fedgraph/query.hpp"

namespace fedgraph {

// Requires that every predicate is a relation name (`relations`) or an
// entity column; throws std::invalid_argument otherwise.
std::string QueryToSql(const Query& q, const std::vector<std::string>& relations);

std::vector<std::vector<std::string>> RunOracle(DuckConnection& con, const Query& q,
                                                const std::vector<std::string>& relations);

}  // namespace fedgraph
