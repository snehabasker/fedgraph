// The SQL source: entity attributes in a DuckDB database (table `entity`,
// one row per LEI). The engine sends it whole subqueries, so filters and
// projections run inside DuckDB ("pushdown"), and only matching rows come
// back. Two access paths:
//   Scan   - SELECT lei, <outputs> FROM entity WHERE <filters>
//   Lookup - the same, restricted to keys the engine already has (a bind
//            join: keys are appended to a temp table and joined in DuckDB)
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "fedgraph/bindings.hpp"
#include "fedgraph/dictionary.hpp"
#include "fedgraph/duck.hpp"
#include "fedgraph/query.hpp"

namespace fedgraph {

// All attribute patterns that share one subject, evaluated as one SQL query.
struct AttrUnit {
  Term subject;  // entity variable, or a constant LEI
  struct Filter {
    std::string column;
    std::string value;
  };
  struct Output {
    std::string column;
    std::string var;
  };
  std::vector<Filter> filters;  // column = 'value'
  std::vector<Output> outputs;  // binds ?var to the column (must be non-NULL)

  [[nodiscard]] std::vector<std::string> Vars() const;
  [[nodiscard]] std::string Describe() const;
};

struct ColumnStats {
  std::size_t non_null = 0;
  std::size_t ndv = 0;
  // Exact value -> row count, kept for low-cardinality columns only.
  std::unordered_map<std::string, std::size_t> freq;
};

class TableSource {
public:
  TableSource(const std::filesystem::path& db_file, Dictionary& dict);
  // For tests: wrap an already-populated database.
  TableSource(std::shared_ptr<DuckDatabase> db, Dictionary& dict);

  static const std::vector<std::string>& Columns();  // queryable attribute names
  static bool IsColumn(std::string_view name);

  Bindings Scan(const AttrUnit& u, Metrics& m);
  Bindings Lookup(const AttrUnit& u, std::span<const TermId> keys, Metrics& m);

  [[nodiscard]] std::size_t row_count() const { return rows_; }
  [[nodiscard]] const ColumnStats& Stats(const std::string& column) const;
  // Estimated fraction of rows with column = value (exact when tracked).
  [[nodiscard]] double EqSelectivity(const std::string& column, const std::string& value) const;
  [[nodiscard]] double NonNullFraction(const std::string& column) const;

  // The SQL that Scan / Lookup send (also shown by EXPLAIN).
  [[nodiscard]] static std::string ScanSql(const AttrUnit& u, bool restrict_to_keys);

private:
  void CollectStats();
  Bindings Run(const AttrUnit& u, const std::string& sql, Metrics& m);

  std::shared_ptr<DuckDatabase> db_;
  std::unique_ptr<DuckConnection> con_;
  Dictionary& dict_;
  std::size_t rows_ = 0;
  std::map<std::string, ColumnStats> stats_;
};

}  // namespace fedgraph
