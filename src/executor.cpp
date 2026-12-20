#include "fedgraph/executor.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>

namespace fedgraph {

namespace {

constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

double MsSince(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::optional<TermId> ResolveConst(const Catalog& cat, const Term& t) { return cat.dict.Find(t.text); }

bool Contains(std::span<const TermId> sorted, TermId v) {
  return std::binary_search(sorted.begin(), sorted.end(), v);
}

Bindings GraphScan(const Unit& u, Catalog& cat, Metrics& m) {
  Bindings out;
  const Relation* r = u.relation;
  const Term& s = u.rel.s;
  const Term& o = u.rel.o;
  const GraphStore& g = cat.graph;

  if (s.IsVar() && o.IsVar() && s.text == o.text) {
    auto& col = out.AddColumn(s.text);
    if (r != nullptr) {
      for (TermId n = 0; n < g.num_nodes(); ++n) {
        const auto row = g.Out(*r, n);
        m.edges_touched += row.size();
        if (Contains(row, n)) col.push_back(n);
      }
    }
    out.num_rows = col.size();
  } else if (s.IsVar() && o.IsVar()) {
    out.vars = {s.text, o.text};
    out.cols.resize(2);
    auto& cs = out.cols[0];
    auto& co = out.cols[1];
    if (r != nullptr) {
      cs.reserve(r->edges);
      co.reserve(r->edges);
      for (TermId n = 0; n < g.num_nodes(); ++n) {
        for (const TermId t : g.Out(*r, n)) {
          cs.push_back(n);
          co.push_back(t);
        }
      }
      m.edges_touched += r->edges;
    }
    out.num_rows = co.size();
  } else if (!s.IsVar() && o.IsVar()) {
    auto& col = out.AddColumn(o.text);
    if (const auto sid = ResolveConst(cat, s); sid && r != nullptr) {
      const auto row = g.Out(*r, *sid);
      col.assign(row.begin(), row.end());
      m.edges_touched += row.size();
    }
    out.num_rows = col.size();
  } else if (s.IsVar() && !o.IsVar()) {
    auto& col = out.AddColumn(s.text);
    if (const auto oid = ResolveConst(cat, o); oid && r != nullptr) {
      const auto row = g.In(*r, *oid);
      col.assign(row.begin(), row.end());
      m.edges_touched += row.size();
    }
    out.num_rows = col.size();
  } else {
    const auto sid = ResolveConst(cat, s);
    const auto oid = ResolveConst(cat, o);
    out.num_rows = (r != nullptr && sid && oid && Contains(g.Out(*r, *sid), *oid)) ? 1 : 0;
  }
  return out;
}

// Index nested-loop join into the graph store: for each current row, follow
// the bound endpoint's adjacency; extend with the other endpoint, or check it
// if it is already bound / constant.
Bindings GraphBind(const Bindings& cur, const Unit& u, const std::string& bind_var, Catalog& cat,
                   Metrics& m) {
  const Relation* r = u.relation;
  const Term& s = u.rel.s;
  const Term& o = u.rel.o;
  const bool from_subject = s.IsVar() && s.text == bind_var;
  const Term& other = from_subject ? o : s;
  const int bind_idx = cur.Index(bind_var);
  if (bind_idx < 0) throw std::logic_error("bind variable not bound");

  // How the other endpoint is constrained.
  enum class Other { kNew, kBound, kConst, kSame } mode;
  int other_idx = -1;
  TermId other_const = 0;
  bool const_missing = false;
  if (other.IsVar() && other.text == bind_var) {
    mode = Other::kSame;
  } else if (other.IsVar() && cur.Index(other.text) >= 0) {
    mode = Other::kBound;
    other_idx = cur.Index(other.text);
  } else if (other.IsVar()) {
    mode = Other::kNew;
  } else {
    mode = Other::kConst;
    const auto id = ResolveConst(cat, other);
    const_missing = !id;
    other_const = id.value_or(0);
  }

  Bindings out;
  out.vars = cur.vars;
  out.cols.resize(cur.cols.size());
  if (mode == Other::kNew) out.AddColumn(other.text);
  if (r == nullptr || const_missing) return out;

  const auto& keys = cur.cols[static_cast<std::size_t>(bind_idx)];
  auto emit = [&](std::size_t row, const TermId* extra) {
    for (std::size_t c = 0; c < cur.cols.size(); ++c) out.cols[c].push_back(cur.cols[c][row]);
    if (extra != nullptr) out.cols.back().push_back(*extra);
    ++out.num_rows;
  };
  for (std::size_t row = 0; row < cur.num_rows; ++row) {
    const TermId k = keys[row];
    const auto adj = from_subject ? cat.graph.Out(*r, k) : cat.graph.In(*r, k);
    switch (mode) {
      case Other::kNew:
        m.edges_touched += adj.size();
        for (const TermId t : adj) emit(row, &t);
        break;
      case Other::kBound:
        m.edges_touched += 1;
        if (Contains(adj, cur.cols[static_cast<std::size_t>(other_idx)][row])) emit(row, nullptr);
        break;
      case Other::kConst:
        m.edges_touched += 1;
        if (Contains(adj, other_const)) emit(row, nullptr);
        break;
      case Other::kSame:
        m.edges_touched += 1;
        if (Contains(adj, k)) emit(row, nullptr);
        break;
    }
  }
  return out;
}

Bindings CrossProduct(const Bindings& l, const Bindings& r) {
  Bindings out;
  out.vars = l.vars;
  out.vars.insert(out.vars.end(), r.vars.begin(), r.vars.end());
  out.cols.resize(out.vars.size());
  for (std::size_t i = 0; i < l.num_rows; ++i) {
    for (std::size_t j = 0; j < r.num_rows; ++j) {
      for (std::size_t c = 0; c < l.cols.size(); ++c) out.cols[c].push_back(l.cols[c][i]);
      for (std::size_t c = 0; c < r.cols.size(); ++c) out.cols[l.cols.size() + c].push_back(r.cols[c][j]);
    }
  }
  out.num_rows = l.num_rows * r.num_rows;
  return out;
}

void EnsureColumns(Bindings& b, const std::vector<Unit>& units) {
  for (const auto& u : units) {
    for (const auto& v : u.vars) {
      if (b.Index(v) < 0) b.AddColumn(v).resize(b.num_rows);
    }
  }
}

}  // namespace

Bindings HashJoin(const Bindings& left, const Bindings& right) {
  std::vector<std::pair<std::size_t, std::size_t>> shared;  // (left col, right col)
  for (std::size_t j = 0; j < right.vars.size(); ++j) {
    const int i = left.Index(right.vars[j]);
    if (i >= 0) shared.emplace_back(static_cast<std::size_t>(i), j);
  }
  if (shared.empty()) return CrossProduct(left, right);

  // Build on the smaller input. Key = first two shared columns packed into
  // 64 bits (exact); any further shared columns are checked on probe.
  const bool build_left = left.num_rows <= right.num_rows;
  const Bindings& build = build_left ? left : right;
  const Bindings& probe = build_left ? right : left;
  auto col_of = [&](bool is_left, std::size_t k) {
    return is_left ? shared[k].first : shared[k].second;
  };
  auto key = [&](const Bindings& b, bool is_left, std::size_t row) {
    std::uint64_t k = b.cols[col_of(is_left, 0)][row];
    if (shared.size() > 1) k = (k << 32) | b.cols[col_of(is_left, 1)][row];
    return k;
  };

  std::unordered_map<std::uint64_t, std::uint32_t> head;
  head.reserve(build.num_rows);
  std::vector<std::uint32_t> next(build.num_rows, kNone);
  for (std::size_t r = 0; r < build.num_rows; ++r) {
    auto [it, inserted] = head.try_emplace(key(build, build_left, r), static_cast<std::uint32_t>(r));
    if (!inserted) {
      next[r] = it->second;
      it->second = static_cast<std::uint32_t>(r);
    }
  }

  Bindings out;
  out.vars = left.vars;
  std::vector<std::size_t> right_extra;  // right columns not already in left
  for (std::size_t j = 0; j < right.vars.size(); ++j) {
    if (left.Index(right.vars[j]) < 0) {
      out.vars.push_back(right.vars[j]);
      right_extra.push_back(j);
    }
  }
  out.cols.resize(out.vars.size());

  for (std::size_t p = 0; p < probe.num_rows; ++p) {
    const auto it = head.find(key(probe, !build_left, p));
    if (it == head.end()) continue;
    for (std::uint32_t b = it->second; b != kNone; b = next[b]) {
      const std::size_t lrow = build_left ? b : p;
      const std::size_t rrow = build_left ? p : b;
      bool match = true;
      for (std::size_t k = 2; k < shared.size() && match; ++k) {
        match = left.cols[shared[k].first][lrow] == right.cols[shared[k].second][rrow];
      }
      if (!match) continue;
      for (std::size_t c = 0; c < left.cols.size(); ++c) out.cols[c].push_back(left.cols[c][lrow]);
      for (std::size_t e = 0; e < right_extra.size(); ++e) {
        out.cols[left.cols.size() + e].push_back(right.cols[right_extra[e]][rrow]);
      }
      ++out.num_rows;
    }
  }
  return out;
}

ExecResult Execute(const Plan& plan, Catalog& cat) {
  ExecResult res;
  const auto t_all = std::chrono::steady_clock::now();
  bool started = false;
  for (const Step& st : plan.steps) {
    const auto t0 = std::chrono::steady_clock::now();
    const Unit& u = plan.units[st.unit];
    if (!started) {
      res.bindings = u.kind == Unit::Kind::kGraph ? GraphScan(u, cat, res.metrics)
                                                  : cat.table.Scan(u.attr, res.metrics);
      started = true;
    } else if (res.bindings.num_rows == 0) {
      // Empty so far: the answer is empty; skip the remaining source calls.
    } else if (st.method == Method::kScan) {
      Bindings part = u.kind == Unit::Kind::kGraph ? GraphScan(u, cat, res.metrics)
                                                   : cat.table.Scan(u.attr, res.metrics);
      res.bindings = HashJoin(res.bindings, part);
    } else if (u.kind == Unit::Kind::kGraph) {
      res.bindings = GraphBind(res.bindings, u, st.bind_var, cat, res.metrics);
    } else {
      const int idx = res.bindings.Index(st.bind_var);
      std::vector<TermId> keys = res.bindings.cols[static_cast<std::size_t>(idx)];
      std::sort(keys.begin(), keys.end());
      keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
      Bindings part = cat.table.Lookup(u.attr, keys, res.metrics);
      res.bindings = HashJoin(res.bindings, part);
    }
    res.step_rows.push_back(res.bindings.num_rows);
    res.step_ms.push_back(MsSince(t0));
  }
  EnsureColumns(res.bindings, plan.units);
  res.total_ms = MsSince(t_all);
  return res;
}

std::vector<std::vector<std::string>> Materialize(const Bindings& b,
                                                  const std::vector<std::string>& projection,
                                                  const Dictionary& dict) {
  std::vector<std::size_t> idx;
  for (const auto& v : projection) {
    const int i = b.Index(v);
    if (i < 0) throw std::invalid_argument("projection variable ?" + v + " is not bound");
    idx.push_back(static_cast<std::size_t>(i));
  }
  std::vector<std::vector<std::string>> rows(b.num_rows);
  for (std::size_t r = 0; r < b.num_rows; ++r) {
    rows[r].reserve(idx.size());
    for (const std::size_t c : idx) rows[r].emplace_back(dict.Get(b.cols[c][r]));
  }
  return rows;
}

}  // namespace fedgraph
