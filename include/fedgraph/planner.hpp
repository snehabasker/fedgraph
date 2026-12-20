// Query planning for the two-source federation.
//
// 1. Decompose the query into units, one per source call: each relation
//    pattern is a graph unit; all attribute patterns on one subject form one
//    table unit (one SQL query, filters pushed down).
// 2. Estimate each unit's cardinality from source statistics (relation edge
//    counts and distinct endpoints, exact degrees for constants; column value
//    frequencies in DuckDB).
// 3. Order and choose a method per unit:
//    - naive: units in query order, each evaluated on its own at its source
//      (SCAN) and hash-joined in the engine.
//    - cost:  greedy - start from the smallest unit, then repeatedly add the
//      connected unit with the smallest estimated join result; for each, pick
//      SCAN + hash join or BIND (ship the current keys to the source: graph
//      adjacency lookups, or a key table joined inside DuckDB), whichever the
//      cost model says is cheaper.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "fedgraph/graph_store.hpp"
#include "fedgraph/query.hpp"
#include "fedgraph/table_source.hpp"

namespace fedgraph {

struct Catalog {
  GraphStore& graph;
  TableSource& table;
  Dictionary& dict;
};

struct Unit {
  enum class Kind { kGraph, kTable };
  Kind kind = Kind::kGraph;
  TriplePattern rel;                  // kGraph
  const Relation* relation = nullptr; // kGraph; null = relation never occurs
  AttrUnit attr;                      // kTable
  std::vector<std::string> vars;
  double est_rows = 0.0;              // evaluated on its own
  std::map<std::string, double> est_ndv;  // distinct values per variable

  [[nodiscard]] std::string Describe() const;
};

enum class PlannerMode { kNaive, kCost };
enum class Method { kScan, kBind };

struct Step {
  std::size_t unit = 0;
  Method method = Method::kScan;
  std::string bind_var;     // kBind: the variable whose values are shipped
  double est_rows_out = 0;  // estimated rows after this step
  double est_cost = 0;      // cost-model units, this step only
};

struct Plan {
  PlannerMode mode = PlannerMode::kCost;
  std::vector<Unit> units;
  std::vector<Step> steps;
  std::vector<std::string> projection;

  // Human-readable plan; with `actual_rows` (one per step) it adds the
  // measured rows and the q-error max(est/actual, actual/est).
  [[nodiscard]] std::string Explain(const std::vector<std::size_t>* actual_rows = nullptr) const;
};

class PlanError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

// Validates predicates and variable types, then decomposes + estimates.
std::vector<Unit> BuildUnits(const Query& q, const Catalog& cat);
Plan MakePlan(const Query& q, const Catalog& cat, PlannerMode mode);

// Cost-model constants (per row), shared by the planner and its tests.
struct CostModel {
  static constexpr double kSqlScanPerRow = 0.02;  // DuckDB vectorized scan + filter
  static constexpr double kTransferPerRow = 1.0;  // row returned: strings -> dictionary
  static constexpr double kShipPerKey = 1.0;      // key appended to DuckDB's key table
  static constexpr double kGraphPerEdge = 0.05;   // CSR adjacency entry read
  static constexpr double kJoinPerRow = 0.2;      // hash build / probe / emit
};

}  // namespace fedgraph
