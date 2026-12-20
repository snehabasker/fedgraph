#include "fedgraph/planner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>

namespace fedgraph {

namespace {

std::string TermStr(const Term& t) { return t.IsVar() ? "?" + t.text : "\"" + t.text + "\""; }

std::string FormatCount(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.0f", v);
  std::string s(buf), out;
  const int n = static_cast<int>(s.size());
  for (int i = 0; i < n; ++i) {
    out.push_back(s[static_cast<std::size_t>(i)]);
    if (s[0] != '-' && (n - 1 - i) % 3 == 0 && i != n - 1) out.push_back(',');
  }
  return out;
}

// Exact degree of a constant LEI, or 0 if it is not a graph node.
double ConstDegree(const Catalog& cat, const Relation* r, const Term& t, bool out) {
  if (r == nullptr) return 0.0;
  const auto id = cat.dict.Find(t.text);
  if (!id) return 0.0;
  return static_cast<double>(out ? cat.graph.Out(*r, *id).size() : cat.graph.In(*r, *id).size());
}

void EstimateGraph(Unit& u, const Catalog& cat) {
  const Relation* r = u.relation;
  const double edges = r ? static_cast<double>(r->edges) : 0.0;
  const Term& s = u.rel.s;
  const Term& o = u.rel.o;
  if (s.IsVar() && o.IsVar() && s.text == o.text) {
    u.est_rows = 1.0;  // self-loops: prep removes them, so ~none
    u.est_ndv[s.text] = 1.0;
  } else if (s.IsVar() && o.IsVar()) {
    u.est_rows = edges;
    u.est_ndv[s.text] = r ? static_cast<double>(r->distinct_subjects) : 0.0;
    u.est_ndv[o.text] = r ? static_cast<double>(r->distinct_objects) : 0.0;
  } else if (!s.IsVar() && o.IsVar()) {
    u.est_rows = ConstDegree(cat, r, s, /*out=*/true);
    u.est_ndv[o.text] = u.est_rows;
  } else if (s.IsVar() && !o.IsVar()) {
    u.est_rows = ConstDegree(cat, r, o, /*out=*/false);
    u.est_ndv[s.text] = u.est_rows;
  } else {
    u.est_rows = std::min(1.0, ConstDegree(cat, r, s, /*out=*/true));
  }
}

void EstimateTable(Unit& u, const Catalog& cat) {
  const TableSource& t = cat.table;
  double rows = static_cast<double>(t.row_count());
  for (const auto& f : u.attr.filters) rows *= t.EqSelectivity(f.column, f.value);
  std::set<std::string> seen_cols;
  for (const auto& o : u.attr.outputs) {
    if (seen_cols.insert(o.column).second) rows *= t.NonNullFraction(o.column);
  }
  if (!u.attr.subject.IsVar()) rows = std::min(1.0, rows);
  u.est_rows = rows;
  if (u.attr.subject.IsVar()) u.est_ndv[u.attr.subject.text] = rows;  // lei is unique
  for (const auto& o : u.attr.outputs) {
    const double col_ndv = static_cast<double>(t.Stats(o.column).ndv);
    const double prev = u.est_ndv.count(o.var) ? u.est_ndv[o.var] : col_ndv;
    u.est_ndv[o.var] = std::min({rows, col_ndv, prev});
  }
}

// State of a partial plan: estimated rows and distinct values per variable.
struct Estimate {
  double rows = 0;
  std::map<std::string, double> ndv;
};

std::vector<std::string> SharedVars(const Estimate& cur, const Unit& u) {
  std::vector<std::string> shared;
  for (const auto& v : u.vars) {
    if (cur.ndv.count(v)) shared.push_back(v);
  }
  return shared;
}

// Classic independence estimate: |C join U| = |C| |U| / prod max(ndv_C(v), ndv_U(v)).
Estimate JoinEstimate(const Estimate& cur, const Unit& u) {
  Estimate out;
  double rows = cur.rows * u.est_rows;
  for (const auto& v : SharedVars(cur, u)) {
    const double d = std::max({cur.ndv.at(v), u.est_ndv.at(v), 1.0});
    rows /= d;
  }
  out.rows = rows;
  out.ndv = cur.ndv;
  for (const auto& v : u.vars) {
    const double du = u.est_ndv.at(v);
    out.ndv[v] = cur.ndv.count(v) ? std::min(cur.ndv.at(v), du) : du;
  }
  for (auto& [v, d] : out.ndv) d = std::min(d, std::max(rows, 0.0));
  return out;
}

double ScanCost(const Unit& u, const Catalog& cat) {
  if (u.kind == Unit::Kind::kTable) {
    return CostModel::kSqlScanPerRow * static_cast<double>(cat.table.row_count()) +
           CostModel::kTransferPerRow * u.est_rows;
  }
  const bool full = u.rel.s.IsVar() && u.rel.o.IsVar();
  const double touched = full ? static_cast<double>(u.relation ? u.relation->edges : 0) : u.est_rows;
  return CostModel::kGraphPerEdge * touched + CostModel::kJoinPerRow * u.est_rows;
}

// Which variable a bind join on `u` would ship, or "" if bind is impossible.
std::string BindVar(const Estimate& cur, const Unit& u) {
  if (u.kind == Unit::Kind::kTable) {
    const Term& s = u.attr.subject;
    return (s.IsVar() && cur.ndv.count(s.text)) ? s.text : "";
  }
  if (u.rel.s.IsVar() && cur.ndv.count(u.rel.s.text)) return u.rel.s.text;
  if (u.rel.o.IsVar() && cur.ndv.count(u.rel.o.text)) return u.rel.o.text;
  return "";
}

double BindCost(const Estimate& cur, const Unit& u, const std::string& var,
                const Estimate& out, const Catalog& cat) {
  const double keys = cur.ndv.at(var);
  if (u.kind == Unit::Kind::kTable) {
    // Semi-join inside DuckDB: rows of U whose subject is among the keys.
    const double returned = u.est_rows * std::min(1.0, keys / std::max(u.est_ndv.at(var), 1.0));
    return CostModel::kShipPerKey * keys +
           CostModel::kSqlScanPerRow * static_cast<double>(cat.table.row_count()) +
           CostModel::kTransferPerRow * returned +
           CostModel::kJoinPerRow * (cur.rows + returned + out.rows);
  }
  // One adjacency lookup per current row; touched entries ~ output rows.
  return CostModel::kGraphPerEdge * (cur.rows + out.rows) + CostModel::kJoinPerRow * out.rows;
}

double HashJoinCost(const Estimate& cur, const Unit& u, const Estimate& out) {
  return CostModel::kJoinPerRow * (cur.rows + u.est_rows + out.rows);
}

}  // namespace

std::string Unit::Describe() const {
  if (kind == Kind::kTable) return "table " + attr.Describe();
  return "graph " + TermStr(rel.s) + " <" + rel.pred + "> " + TermStr(rel.o);
}

std::vector<Unit> BuildUnits(const Query& q, const Catalog& cat) {
  // Type every variable: entity (an LEI) or value (an attribute value).
  std::map<std::string, bool> is_entity;
  auto type = [&](const Term& t, bool entity) {
    if (!t.IsVar()) return;
    auto [it, inserted] = is_entity.emplace(t.text, entity);
    if (!inserted && it->second != entity) {
      throw PlanError("?" + t.text + " is used both as an entity and as an attribute value");
    }
  };

  std::vector<Unit> units;
  std::map<std::string, std::size_t> table_unit_of;  // subject key -> unit index
  for (const auto& p : q.where) {
    if (const Relation* r = cat.graph.Find(p.pred); r != nullptr || !TableSource::IsColumn(p.pred)) {
      if (r == nullptr && !TableSource::IsColumn(p.pred)) {
        std::string known;
        for (const auto& rel : cat.graph.relations()) known += " " + rel.name;
        for (const auto& c : TableSource::Columns()) known += " " + c;
        throw PlanError("unknown predicate <" + p.pred + ">; known:" + known);
      }
      type(p.s, true);
      type(p.o, true);
      Unit u;
      u.kind = Unit::Kind::kGraph;
      u.rel = p;
      u.relation = r;
      units.push_back(std::move(u));
    } else {
      type(p.s, true);
      type(p.o, false);
      const std::string key = (p.s.IsVar() ? "?" : "=") + p.s.text;
      auto it = table_unit_of.find(key);
      if (it == table_unit_of.end()) {
        Unit u;
        u.kind = Unit::Kind::kTable;
        u.attr.subject = p.s;
        it = table_unit_of.emplace(key, units.size()).first;
        units.push_back(std::move(u));
      }
      AttrUnit& a = units[it->second].attr;
      if (p.o.IsVar()) a.outputs.push_back({p.pred, p.o.text});
      else a.filters.push_back({p.pred, p.o.text});
    }
  }
  for (auto& u : units) {
    if (u.kind == Unit::Kind::kGraph) {
      if (u.rel.s.IsVar()) u.vars.push_back(u.rel.s.text);
      if (u.rel.o.IsVar() && u.rel.o.text != u.rel.s.text) u.vars.push_back(u.rel.o.text);
      EstimateGraph(u, cat);
    } else {
      u.vars = u.attr.Vars();
      EstimateTable(u, cat);
    }
  }
  return units;
}

Plan MakePlan(const Query& q, const Catalog& cat, PlannerMode mode) {
  Plan plan;
  plan.mode = mode;
  plan.units = BuildUnits(q, cat);
  plan.projection = q.Projection();
  const std::size_t n = plan.units.size();

  Estimate cur;
  std::vector<bool> used(n, false);
  for (std::size_t k = 0; k < n; ++k) {
    std::size_t pick = n;
    Step step;
    if (mode == PlannerMode::kNaive) {
      pick = k;
      const Unit& u = plan.units[pick];
      const Estimate out = k == 0 ? Estimate{u.est_rows, u.est_ndv} : JoinEstimate(cur, u);
      step = {pick, Method::kScan, "", out.rows,
              ScanCost(u, cat) + (k == 0 ? 0.0 : HashJoinCost(cur, u, out))};
      cur = out;
    } else {
      // Greedy: smallest estimated result among connected units (any unit if none).
      double best_rows = std::numeric_limits<double>::infinity();
      bool best_connected = false;
      for (std::size_t i = 0; i < n; ++i) {
        if (used[i]) continue;
        const Unit& u = plan.units[i];
        const bool connected = k == 0 || !SharedVars(cur, u).empty();
        const double rows = k == 0 ? u.est_rows : JoinEstimate(cur, u).rows;
        if ((connected && !best_connected) || (connected == best_connected && rows < best_rows)) {
          pick = i;
          best_rows = rows;
          best_connected = connected;
        }
      }
      const Unit& u = plan.units[pick];
      if (k == 0) {
        step = {pick, Method::kScan, "", u.est_rows, ScanCost(u, cat)};
        cur = Estimate{u.est_rows, u.est_ndv};
      } else {
        const Estimate out = JoinEstimate(cur, u);
        const double scan = ScanCost(u, cat) + HashJoinCost(cur, u, out);
        const std::string var = BindVar(cur, u);
        const double bind =
            var.empty() ? std::numeric_limits<double>::infinity() : BindCost(cur, u, var, out, cat);
        step = bind < scan ? Step{pick, Method::kBind, var, out.rows, bind}
                           : Step{pick, Method::kScan, "", out.rows, scan};
        cur = out;
      }
    }
    used[pick] = true;
    plan.steps.push_back(step);
  }
  return plan;
}

std::string Plan::Explain(const std::vector<std::size_t>* actual_rows) const {
  std::string s = mode == PlannerMode::kNaive ? "plan (naive)\n" : "plan (cost-based)\n";
  double total = 0;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const Step& st = steps[i];
    total += st.est_cost;
    std::string line = "  " + std::to_string(i + 1) + ". ";
    line += st.method == Method::kBind ? "BIND on ?" + st.bind_var + "  " : "SCAN  ";
    line += units[st.unit].Describe();
    line += "\n       est rows " + FormatCount(st.est_rows_out) + ", cost " + FormatCount(st.est_cost);
    if (actual_rows != nullptr && i < actual_rows->size()) {
      const double a = static_cast<double>((*actual_rows)[i]);
      const double e = st.est_rows_out;
      const double qerr = (a < 1 && e < 1) ? 1.0 : std::max(std::max(a, 1.0) / std::max(e, 1.0),
                                                            std::max(e, 1.0) / std::max(a, 1.0));
      char buf[64];
      std::snprintf(buf, sizeof buf, ", actual %s, q-error %.1f", FormatCount(a).c_str(), qerr);
      line += buf;
    }
    s += line + "\n";
  }
  s += "  total est cost " + FormatCount(total) + "\n";
  return s;
}

}  // namespace fedgraph
