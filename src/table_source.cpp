#include "fedgraph/table_source.hpp"

#include <algorithm>
#include <stdexcept>

namespace fedgraph {

namespace {

// Columns whose exact value frequencies are worth keeping for estimates.
constexpr std::size_t kMaxTrackedNdv = 5000;

}  // namespace

std::vector<std::string> AttrUnit::Vars() const {
  std::vector<std::string> v;
  if (subject.IsVar()) v.push_back(subject.text);
  for (const auto& o : outputs) {
    if (std::find(v.begin(), v.end(), o.var) == v.end()) v.push_back(o.var);
  }
  return v;
}

std::string AttrUnit::Describe() const {
  std::string s = subject.IsVar() ? "?" + subject.text : "\"" + subject.text + "\"";
  s += " {";
  bool first = true;
  for (const auto& f : filters) {
    s += (first ? "" : ", ") + f.column + "=\"" + f.value + "\"";
    first = false;
  }
  for (const auto& o : outputs) {
    s += (first ? "" : ", ") + o.column + "->?" + o.var;
    first = false;
  }
  return s + "}";
}

const std::vector<std::string>& TableSource::Columns() {
  static const std::vector<std::string> cols = {
      "name",     "country",    "hq_country", "city",       "jurisdiction",
      "category", "legal_form", "status",     "reg_status",
  };
  return cols;
}

bool TableSource::IsColumn(std::string_view name) {
  const auto& c = Columns();
  return std::find(c.begin(), c.end(), name) != c.end();
}

TableSource::TableSource(const std::filesystem::path& db_file, Dictionary& dict)
    : TableSource(std::make_shared<DuckDatabase>(db_file.string(), /*read_only=*/true), dict) {}

TableSource::TableSource(std::shared_ptr<DuckDatabase> db, Dictionary& dict)
    : db_(std::move(db)), con_(std::make_unique<DuckConnection>(*db_)), dict_(dict) {
  con_->Exec("CREATE TEMP TABLE fg_keys (lei VARCHAR)");
  CollectStats();
}

void TableSource::CollectStats() {
  rows_ = static_cast<std::size_t>(con_->ScalarInt("SELECT count(*) FROM entity"));
  for (const auto& col : Columns()) {
    ColumnStats st;
    con_->Query("SELECT count(" + col + "), count(DISTINCT " + col + ") FROM entity",
                [&](const DuckChunk& c) {
                  st.non_null = static_cast<std::size_t>(c.Int(0, 0).value_or(0));
                  st.ndv = static_cast<std::size_t>(c.Int(1, 0).value_or(0));
                });
    if (st.ndv <= kMaxTrackedNdv) {
      con_->Query("SELECT " + col + ", count(*) FROM entity WHERE " + col +
                      " IS NOT NULL GROUP BY 1",
                  [&](const DuckChunk& c) {
                    for (std::size_t r = 0; r < c.size(); ++r) {
                      st.freq.emplace(std::string(*c.String(0, r)),
                                      static_cast<std::size_t>(*c.Int(1, r)));
                    }
                  });
    }
    stats_.emplace(col, std::move(st));
  }
}

const ColumnStats& TableSource::Stats(const std::string& column) const {
  auto it = stats_.find(column);
  if (it == stats_.end()) throw std::invalid_argument("unknown column " + column);
  return it->second;
}

double TableSource::EqSelectivity(const std::string& column, const std::string& value) const {
  if (rows_ == 0) return 0.0;
  const ColumnStats& st = Stats(column);
  if (st.ndv <= kMaxTrackedNdv) {
    auto it = st.freq.find(value);
    return it == st.freq.end() ? 0.0
                               : static_cast<double>(it->second) / static_cast<double>(rows_);
  }
  // Uniformity assumption for high-cardinality columns (names, cities).
  return st.ndv == 0 ? 0.0
                     : static_cast<double>(st.non_null) / static_cast<double>(st.ndv) /
                           static_cast<double>(rows_);
}

double TableSource::NonNullFraction(const std::string& column) const {
  return rows_ == 0 ? 0.0
                    : static_cast<double>(Stats(column).non_null) / static_cast<double>(rows_);
}

std::string TableSource::ScanSql(const AttrUnit& u, bool restrict_to_keys) {
  std::string sql = "SELECT e.lei";
  for (const auto& o : u.outputs) sql += ", e." + o.column;
  sql += " FROM entity e";
  if (restrict_to_keys) sql += " JOIN fg_keys k ON k.lei = e.lei";
  std::vector<std::string> where;
  if (!u.subject.IsVar()) where.push_back("e.lei = " + SqlQuote(u.subject.text));
  for (const auto& f : u.filters) where.push_back("e." + f.column + " = " + SqlQuote(f.value));
  for (std::size_t i = 0; i < u.outputs.size(); ++i) {
    const auto& o = u.outputs[i];
    where.push_back("e." + o.column + " IS NOT NULL");
    // The same ?var bound to two columns means the columns must be equal.
    for (std::size_t j = 0; j < i; ++j) {
      if (u.outputs[j].var == o.var) {
        where.push_back("e." + u.outputs[j].column + " = e." + o.column);
      }
    }
  }
  for (std::size_t i = 0; i < where.size(); ++i) sql += (i == 0 ? " WHERE " : " AND ") + where[i];
  return sql;
}

Bindings TableSource::Run(const AttrUnit& u, const std::string& sql, Metrics& m) {
  Bindings out;
  std::vector<TermId>* subject_col = u.subject.IsVar() ? &out.AddColumn(u.subject.text) : nullptr;
  // One output column per distinct variable; result column index per variable.
  std::vector<std::pair<std::vector<TermId>*, std::size_t>> value_cols;
  for (std::size_t i = 0; i < u.outputs.size(); ++i) {
    if (out.Index(u.outputs[i].var) >= 0) continue;
    value_cols.emplace_back(&out.AddColumn(u.outputs[i].var), i + 1);
  }
  // AddColumn may reallocate `cols`; re-take pointers now that all exist.
  std::size_t next = 0;
  if (subject_col != nullptr) subject_col = &out.cols[next++];
  for (auto& vc : value_cols) vc.first = &out.cols[next++];

  ++m.sql_queries;
  con_->Query(sql, [&](const DuckChunk& c) {
    const std::size_t n = c.size();
    for (std::size_t r = 0; r < n; ++r) {
      if (subject_col != nullptr) subject_col->push_back(dict_.GetOrAdd(*c.String(0, r)));
      for (auto& [col, idx] : value_cols) col->push_back(dict_.GetOrAdd(*c.String(idx, r)));
    }
    out.num_rows += n;
  });
  m.rows_from_sql += out.num_rows;
  return out;
}

Bindings TableSource::Scan(const AttrUnit& u, Metrics& m) {
  return Run(u, ScanSql(u, /*restrict_to_keys=*/false), m);
}

Bindings TableSource::Lookup(const AttrUnit& u, std::span<const TermId> keys, Metrics& m) {
  if (!u.subject.IsVar()) throw std::logic_error("Lookup needs a variable subject");
  con_->Exec("DELETE FROM fg_keys");
  std::vector<std::string_view> leis;
  leis.reserve(keys.size());
  for (const TermId k : keys) leis.push_back(dict_.Get(k));
  con_->AppendStrings("fg_keys", leis);
  m.keys_to_sql += keys.size();
  return Run(u, ScanSql(u, /*restrict_to_keys=*/true), m);
}

}  // namespace fedgraph
