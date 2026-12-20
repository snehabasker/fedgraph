// fedgraph CLI.
//
//   fedgraph --data data -e 'SELECT ...' [--plan cost|naive] [--explain] [--check] [--limit N]
//   fedgraph --data data -f query.rq ...
//   fedgraph --data data --bench bench/queries [--reps 5] [--json results.json]
//
// --check runs the same query on the single-engine oracle (data/all.duckdb)
// and compares the answers; --bench times naive vs cost-based plans vs the
// oracle for every *.rq file and checks they agree.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "fedgraph/executor.hpp"
#include "fedgraph/graph_store.hpp"
#include "fedgraph/oracle.hpp"
#include "fedgraph/planner.hpp"
#include "fedgraph/query.hpp"
#include "fedgraph/table_source.hpp"

namespace fs = std::filesystem;
using namespace fedgraph;

namespace {

struct Args {
  fs::path data = "data";
  std::string query;
  std::string plan = "cost";
  bool explain = false;
  bool check = false;
  std::size_t limit = 10;
  fs::path bench;
  int reps = 5;
  fs::path json;
};

[[noreturn]] void Usage(const std::string& msg) {
  std::fprintf(stderr,
               "%s\nusage: fedgraph --data DIR (-e QUERY | -f FILE) [--plan cost|naive] "
               "[--explain] [--check] [--limit N]\n"
               "       fedgraph --data DIR --bench QUERY_DIR [--reps N] [--json OUT]\n",
               msg.c_str());
  std::exit(1);
}

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) Usage("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

Args Parse(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto next = [&]() -> std::string {
      if (i + 1 >= argc) Usage("missing value for " + arg);
      return argv[++i];
    };
    if (arg == "--data") a.data = next();
    else if (arg == "-e") a.query = next();
    else if (arg == "-f") a.query = ReadText(next());
    else if (arg == "--plan") a.plan = next();
    else if (arg == "--explain") a.explain = true;
    else if (arg == "--check") a.check = true;
    else if (arg == "--limit") a.limit = std::stoul(next());
    else if (arg == "--bench") a.bench = next();
    else if (arg == "--reps") a.reps = std::stoi(next());
    else if (arg == "--json") a.json = next();
    else Usage("unknown argument " + arg);
  }
  if (a.query.empty() == a.bench.empty()) Usage("give exactly one of -e/-f or --bench");
  if (a.plan != "cost" && a.plan != "naive") Usage("--plan must be cost or naive");
  if (a.reps < 1) Usage("--reps must be >= 1");
  return a;
}

double MsSince(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::vector<std::string> RelationNames(const GraphStore& g) {
  std::vector<std::string> names;
  for (const auto& r : g.relations()) names.push_back(r.name);
  return names;
}

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  const std::size_t n = v.size();
  return n % 2 == 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

std::string JsonEscape(const std::string& s) {
  std::string o;
  for (const char c : s) {
    if (c == '"' || c == '\\') o.push_back('\\');
    if (c == '\n') { o += "\\n"; continue; }
    o.push_back(c);
  }
  return o;
}

int RunOne(const Args& a, Catalog& cat) {
  const Query q = ParseQuery(a.query);
  const PlannerMode mode = a.plan == "naive" ? PlannerMode::kNaive : PlannerMode::kCost;
  const auto t0 = std::chrono::steady_clock::now();
  const Plan plan = MakePlan(q, cat, mode);
  const double plan_ms = MsSince(t0);
  const ExecResult res = Execute(plan, cat);
  auto rows = Materialize(res.bindings, plan.projection, cat.dict);

  if (a.explain) std::printf("%s", plan.Explain(&res.step_rows).c_str());
  std::printf("%zu row(s) in %.1f ms (planning %.2f ms); sql queries %zu, rows from sql %zu, "
              "keys to sql %zu, edges touched %zu\n",
              rows.size(), res.total_ms + plan_ms, plan_ms, res.metrics.sql_queries,
              res.metrics.rows_from_sql, res.metrics.keys_to_sql, res.metrics.edges_touched);
  for (std::size_t i = 0; i < rows.size() && i < a.limit; ++i) {
    std::string line;
    for (std::size_t c = 0; c < rows[i].size(); ++c) line += (c ? "\t" : "") + rows[i][c];
    std::printf("  %s\n", line.c_str());
  }

  if (a.check) {
    DuckDatabase all((a.data / "all.duckdb").string(), /*read_only=*/true);
    DuckConnection con(all);
    auto expected = RunOracle(con, q, RelationNames(cat.graph));
    std::sort(rows.begin(), rows.end());
    std::sort(expected.begin(), expected.end());
    if (rows != expected) {
      std::printf("CHECK FAILED: fedgraph %zu rows, oracle %zu rows\n", rows.size(), expected.size());
      return 2;
    }
    std::printf("check OK: identical to the single-engine oracle (%zu rows)\n", rows.size());
  }
  return 0;
}

int RunBench(const Args& a, Catalog& cat) {
  std::vector<fs::path> files;
  for (const auto& e : fs::directory_iterator(a.bench)) {
    if (e.path().extension() == ".rq") files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  if (files.empty()) Usage("no *.rq files in " + a.bench.string());

  DuckDatabase all((a.data / "all.duckdb").string(), /*read_only=*/true);
  DuckConnection oracle(all);
  const auto relations = RelationNames(cat.graph);

  std::ostringstream json;
  json << "[\n";
  std::printf("| query | rows | naive ms | cost ms | speedup | oracle ms | naive rows from SQL | "
              "cost rows from SQL | cost keys to SQL | agree |\n|---|---|---|---|---|---|---|---|---|---|\n");
  int failures = 0;
  for (std::size_t fi = 0; fi < files.size(); ++fi) {
    const std::string name = files[fi].stem().string();
    const Query q = ParseQuery(ReadText(files[fi]));
    std::map<std::string, double> ms;
    std::map<std::string, Metrics> met;
    std::map<std::string, std::vector<std::vector<std::string>>> answers;
    std::map<std::string, std::string> explain;
    for (const auto& [label, mode] :
         std::vector<std::pair<std::string, PlannerMode>>{{"naive", PlannerMode::kNaive},
                                                          {"cost", PlannerMode::kCost}}) {
      std::vector<double> times;
      for (int r = 0; r < a.reps; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        const Plan plan = MakePlan(q, cat, mode);
        const ExecResult res = Execute(plan, cat);
        times.push_back(MsSince(t0));
        if (r == 0) {
          answers[label] = Materialize(res.bindings, plan.projection, cat.dict);
          met[label] = res.metrics;
          explain[label] = plan.Explain(&res.step_rows);
        }
      }
      ms[label] = Median(times);
    }
    std::vector<double> otimes;
    for (int r = 0; r < a.reps; ++r) {
      const auto t0 = std::chrono::steady_clock::now();
      auto rows = RunOracle(oracle, q, relations);
      otimes.push_back(MsSince(t0));
      if (r == 0) answers["oracle"] = std::move(rows);
    }
    ms["oracle"] = Median(otimes);
    for (auto& [k, v] : answers) std::sort(v.begin(), v.end());
    const bool agree = answers["naive"] == answers["oracle"] && answers["cost"] == answers["oracle"];
    if (!agree) ++failures;

    std::printf("| %s | %zu | %.1f | %.1f | %.1fx | %.1f | %zu | %zu | %zu | %s |\n", name.c_str(),
                answers["oracle"].size(), ms["naive"], ms["cost"], ms["naive"] / ms["cost"],
                ms["oracle"], met["naive"].rows_from_sql, met["cost"].rows_from_sql,
                met["cost"].keys_to_sql, agree ? "yes" : "NO");
    json << "  {\"query\": \"" << name << "\", \"rows\": " << answers["oracle"].size()
         << ", \"agree\": " << (agree ? "true" : "false");
    for (const char* label : {"naive", "cost", "oracle"}) {
      json << ", \"" << label << "_ms\": " << ms[label];
    }
    for (const char* label : {"naive", "cost"}) {
      const Metrics& m = met[label];
      json << ", \"" << label << "\": {\"sql_queries\": " << m.sql_queries
           << ", \"rows_from_sql\": " << m.rows_from_sql << ", \"keys_to_sql\": " << m.keys_to_sql
           << ", \"edges_touched\": " << m.edges_touched << ", \"plan\": \""
           << JsonEscape(explain[label]) << "\"}";
    }
    json << "}" << (fi + 1 < files.size() ? "," : "") << "\n";
  }
  json << "]\n";
  if (!a.json.empty()) {
    std::ofstream out(a.json, std::ios::binary);
    out << json.str();
  }
  return failures == 0 ? 0 : 2;
}

}  // namespace

int main(int argc, char** argv) {
  const Args a = Parse(argc, argv);
  try {
    const auto t0 = std::chrono::steady_clock::now();
    Dictionary dict;
    GraphStore graph = GraphStore::Load(a.data / "graph", dict);
    const double graph_ms = MsSince(t0);
    const auto t1 = std::chrono::steady_clock::now();
    TableSource table(a.data / "attrs.duckdb", dict);
    std::fprintf(stderr,
                 "loaded graph: %zu nodes, %zu edges, %zu relations (%.0f ms); "
                 "entity table: %zu rows, stats in %.0f ms\n",
                 graph.num_nodes(), graph.num_edges(), graph.relations().size(), graph_ms,
                 table.row_count(), MsSince(t1));
    Catalog cat{graph, table, dict};
    return a.bench.empty() ? RunOne(a, cat) : RunBench(a, cat);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
