// Thin RAII wrappers over DuckDB's C API (the release ships a C ABI, so the
// prebuilt library links from any compiler, MinGW included).
#pragma once

#include <duckdb.h>

#include <cstdint>

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fedgraph {

class DuckError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class DuckDatabase {
public:
  // path "" = in-memory database.
  explicit DuckDatabase(const std::string& path, bool read_only = false);
  ~DuckDatabase();
  DuckDatabase(const DuckDatabase&) = delete;
  DuckDatabase& operator=(const DuckDatabase&) = delete;
  [[nodiscard]] duckdb_database get() const { return db_; }

private:
  duckdb_database db_ = nullptr;
};

// One fetched chunk; column accessors for the two types fedgraph reads.
class DuckChunk {
public:
  explicit DuckChunk(duckdb_data_chunk c) : chunk_(c) {}
  ~DuckChunk() { duckdb_destroy_data_chunk(&chunk_); }
  DuckChunk(const DuckChunk&) = delete;
  DuckChunk& operator=(const DuckChunk&) = delete;

  [[nodiscard]] std::size_t size() const { return duckdb_data_chunk_get_size(chunk_); }
  // VARCHAR column value; nullopt for NULL. The view is valid until the chunk dies.
  [[nodiscard]] std::optional<std::string_view> String(std::size_t col, std::size_t row) const;
  [[nodiscard]] std::optional<std::int64_t> Int(std::size_t col, std::size_t row) const;

private:
  duckdb_data_chunk chunk_;
};

class DuckConnection {
public:
  explicit DuckConnection(const DuckDatabase& db);
  ~DuckConnection();
  DuckConnection(const DuckConnection&) = delete;
  DuckConnection& operator=(const DuckConnection&) = delete;

  void Exec(const std::string& sql);
  // Runs `sql` and calls `on_chunk` for every result chunk.
  void Query(const std::string& sql, const std::function<void(const DuckChunk&)>& on_chunk);
  // Convenience: first column of the first row as an integer.
  std::int64_t ScalarInt(const std::string& sql);
  // Bulk-load one VARCHAR column into an existing table via the appender.
  void AppendStrings(const std::string& table, const std::vector<std::string_view>& values);

  [[nodiscard]] duckdb_connection get() const { return con_; }

private:
  duckdb_connection con_ = nullptr;
};

// SQL string literal with quotes doubled: O'Brien -> 'O''Brien'.
std::string SqlQuote(std::string_view s);

}  // namespace fedgraph
