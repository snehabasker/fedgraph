#include "fedgraph/oracle.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>

#include "fedgraph/table_source.hpp"

namespace fedgraph {

std::string QueryToSql(const Query& q, const std::vector<std::string>& relations) {
  std::vector<std::string> from;
  std::vector<std::string> where;
  std::map<std::string, std::string> var_expr;  // first SQL expression bound to each variable

  auto bind = [&](const Term& t, const std::string& expr) {
    if (!t.IsVar()) {
      where.push_back(expr + " = " + SqlQuote(t.text));
      return;
    }
    auto [it, inserted] = var_expr.emplace(t.text, expr);
    if (!inserted) where.push_back(it->second + " = " + expr);
  };

  for (std::size_t i = 0; i < q.where.size(); ++i) {
    const TriplePattern& p = q.where[i];
    const std::string alias = "t" + std::to_string(i);
    if (std::find(relations.begin(), relations.end(), p.pred) != relations.end()) {
      from.push_back("edge " + alias);
      where.push_back(alias + ".rel = " + SqlQuote(p.pred));
      bind(p.s, alias + ".src");
      bind(p.o, alias + ".dst");
    } else if (TableSource::IsColumn(p.pred)) {
      from.push_back("entity " + alias);
      bind(p.s, alias + ".lei");
      if (p.o.IsVar()) where.push_back(alias + "." + p.pred + " IS NOT NULL");
      bind(p.o, alias + "." + p.pred);
    } else {
      throw std::invalid_argument("unknown predicate <" + p.pred + ">");
    }
  }

  std::string sql = "SELECT ";
  const auto proj = q.Projection();
  if (proj.empty()) {
    sql += "1";
  } else {
    for (std::size_t i = 0; i < proj.size(); ++i) {
      sql += (i ? ", " : "") + var_expr.at(proj[i]);
    }
  }
  sql += " FROM ";
  for (std::size_t i = 0; i < from.size(); ++i) sql += (i ? ", " : "") + from[i];
  for (std::size_t i = 0; i < where.size(); ++i) sql += (i ? " AND " : " WHERE ") + where[i];
  return sql;
}

std::vector<std::vector<std::string>> RunOracle(DuckConnection& con, const Query& q,
                                                const std::vector<std::string>& relations) {
  const auto proj = q.Projection();
  std::vector<std::vector<std::string>> rows;
  con.Query(QueryToSql(q, relations), [&](const DuckChunk& c) {
    for (std::size_t r = 0; r < c.size(); ++r) {
      std::vector<std::string> row;
      for (std::size_t col = 0; col < proj.size(); ++col) {
        row.emplace_back(c.String(col, r).value_or(""));
      }
      rows.push_back(std::move(row));
    }
  });
  return rows;
}

}  // namespace fedgraph
