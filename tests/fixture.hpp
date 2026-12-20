// Small two-source world for tests: a graph store and an in-memory DuckDB
// holding `entity` (the SQL source) and `edge` (so the oracle can answer the
// same queries from one engine). Shapes worth testing are built in:
// a chain, a cycle, a fan-in, an entity missing from the table, entities
// with no edges, NULL attributes, and a value with a quote in it.
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "fedgraph/duck.hpp"
#include "fedgraph/executor.hpp"
#include "fedgraph/graph_store.hpp"
#include "fedgraph/oracle.hpp"
#include "fedgraph/planner.hpp"
#include "fedgraph/table_source.hpp"

namespace fedgraph::testing {

inline std::string Lei(int i) {
  std::string s = "LEI" + std::to_string(i);
  s.resize(18, 'X');
  return s + "00";
}

struct World {
  std::shared_ptr<DuckDatabase> db = std::make_shared<DuckDatabase>("");
  std::unique_ptr<DuckConnection> con;
  Dictionary dict;
  GraphStore graph;
  std::unique_ptr<TableSource> table;
  std::unique_ptr<Catalog> cat;
  std::vector<std::string> relations;

  World() {
    // Graph: nodes 0..9. OWNS-like relations named like GLEIF's.
    std::vector<std::string> nodes;
    for (int i = 0; i < 10; ++i) nodes.push_back(Lei(i));
    const std::vector<Edge> edges = {
        {0, "PARENT", 1}, {1, "PARENT", 2}, {2, "PARENT", 3},  // chain 0->1->2->3
        {4, "PARENT", 3}, {5, "PARENT", 3},                    // fan-in to 3
        {6, "PARENT", 7}, {7, "PARENT", 6},                    // 2-cycle
        {0, "MANAGED", 8}, {1, "MANAGED", 8}, {2, "MANAGED", 9},
        {9, "MANAGED", 8},
        {0, "PARENT", 1},  // duplicate: must be stored once
    };
    graph = GraphStore::Build(nodes, edges, dict);
    for (const auto& r : graph.relations()) relations.push_back(r.name);

    con = std::make_unique<DuckConnection>(*db);
    con->Exec(
        "CREATE TABLE entity (lei VARCHAR, name VARCHAR, country VARCHAR, hq_country VARCHAR, "
        "city VARCHAR, jurisdiction VARCHAR, category VARCHAR, legal_form VARCHAR, "
        "status VARCHAR, reg_status VARCHAR)");
    // Node 5 is missing from the table (like the 4 real LEIs). 10..13 have no edges.
    struct Row { int i; const char* name; const char* country; const char* hq; const char* cat; };
    const std::vector<Row> rows = {
        {0, "Alpha", "FR", "FR", "GENERAL"},  {1, "Beta", "FR", "DE", "GENERAL"},
        {2, "Gamma", "DE", "DE", "FUND"},     {3, "Delta", "US", "US", "GENERAL"},
        {4, "Epsilon", "US", nullptr, "GENERAL"}, {6, "Zeta", "GB", "GB", "FUND"},
        {7, "Eta", "GB", "FR", "FUND"},       {8, "O'Brien Capital", "IE", "IE", "GENERAL"},
        {9, "Iota", "FR", "FR", "FUND"},      {10, "Kappa", "FR", "FR", "GENERAL"},
        {11, "Lambda", "US", "US", "FUND"},   {12, "Mu", nullptr, nullptr, "GENERAL"},
        {13, "Nu", "DE", "DE", "GENERAL"},
    };
    auto q = [](const char* v) { return v ? SqlQuote(v) : std::string("NULL"); };
    for (const auto& r : rows) {
      con->Exec("INSERT INTO entity VALUES (" + SqlQuote(Lei(r.i)) + ", " + q(r.name) + ", " +
                q(r.country) + ", " + q(r.hq) + ", 'City', 'J', " + q(r.cat) +
                ", 'LF', 'ACTIVE', 'ISSUED')");
    }
    con->Exec("CREATE TABLE edge (src VARCHAR, rel VARCHAR, dst VARCHAR)");
    for (const auto& e : edges) {
      con->Exec("INSERT INTO edge SELECT " + SqlQuote(Lei(static_cast<int>(e.s))) + ", " +
                SqlQuote(e.rel) + ", " + SqlQuote(Lei(static_cast<int>(e.o))) +
                " WHERE NOT EXISTS (SELECT 1 FROM edge WHERE src = " +
                SqlQuote(Lei(static_cast<int>(e.s))) + " AND rel = " + SqlQuote(e.rel) +
                " AND dst = " + SqlQuote(Lei(static_cast<int>(e.o))) + ")");
    }
    table = std::make_unique<TableSource>(db, dict);
    cat = std::make_unique<Catalog>(Catalog{graph, *table, dict});
  }

  std::vector<std::vector<std::string>> Run(const std::string& text, PlannerMode mode) {
    const Query qy = ParseQuery(text);
    const Plan plan = MakePlan(qy, *cat, mode);
    const ExecResult res = Execute(plan, *cat);
    auto rows = Materialize(res.bindings, plan.projection, dict);
    std::sort(rows.begin(), rows.end());
    return rows;
  }

  std::vector<std::vector<std::string>> Oracle(const std::string& text) {
    auto rows = RunOracle(*con, ParseQuery(text), relations);
    std::sort(rows.begin(), rows.end());
    return rows;
  }
};

}  // namespace fedgraph::testing
