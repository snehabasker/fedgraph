#include "fedgraph/duck.hpp"

namespace fedgraph {

DuckDatabase::DuckDatabase(const std::string& path, bool read_only) {
  duckdb_config config = nullptr;
  if (duckdb_create_config(&config) != DuckDBSuccess) throw DuckError("duckdb_create_config failed");
  if (read_only) duckdb_set_config(config, "access_mode", "READ_ONLY");
  char* err = nullptr;
  const duckdb_state st =
      duckdb_open_ext(path.empty() ? nullptr : path.c_str(), &db_, config, &err);
  duckdb_destroy_config(&config);
  if (st != DuckDBSuccess) {
    std::string msg = err != nullptr ? err : "unknown error";
    duckdb_free(err);
    throw DuckError("cannot open DuckDB '" + path + "': " + msg);
  }
}

DuckDatabase::~DuckDatabase() { duckdb_close(&db_); }

std::optional<std::string_view> DuckChunk::String(std::size_t col, std::size_t row) const {
  duckdb_vector vec = duckdb_data_chunk_get_vector(chunk_, col);
  uint64_t* validity = duckdb_vector_get_validity(vec);
  if (validity != nullptr && !duckdb_validity_row_is_valid(validity, row)) return std::nullopt;
  auto* data = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec));
  const uint32_t len = duckdb_string_t_length(data[row]);
  return std::string_view(duckdb_string_t_data(&data[row]), len);
}

std::optional<std::int64_t> DuckChunk::Int(std::size_t col, std::size_t row) const {
  duckdb_vector vec = duckdb_data_chunk_get_vector(chunk_, col);
  uint64_t* validity = duckdb_vector_get_validity(vec);
  if (validity != nullptr && !duckdb_validity_row_is_valid(validity, row)) return std::nullopt;
  duckdb_logical_type type = duckdb_vector_get_column_type(vec);
  const duckdb_type id = duckdb_get_type_id(type);
  duckdb_destroy_logical_type(&type);
  void* data = duckdb_vector_get_data(vec);
  switch (id) {
    case DUCKDB_TYPE_BIGINT: return static_cast<const int64_t*>(data)[row];
    case DUCKDB_TYPE_INTEGER: return static_cast<const int32_t*>(data)[row];
    case DUCKDB_TYPE_UBIGINT: return static_cast<std::int64_t>(static_cast<const uint64_t*>(data)[row]);
    case DUCKDB_TYPE_HUGEINT: return static_cast<std::int64_t>(static_cast<const duckdb_hugeint*>(data)[row].lower);
    default: throw DuckError("DuckChunk::Int: column is not an integer type");
  }
}

DuckConnection::DuckConnection(const DuckDatabase& db) {
  if (duckdb_connect(db.get(), &con_) != DuckDBSuccess) throw DuckError("duckdb_connect failed");
}

DuckConnection::~DuckConnection() { duckdb_disconnect(&con_); }

namespace {

std::string AppenderMessage(duckdb_appender app) {
  duckdb_error_data e = duckdb_appender_error_data(app);
  std::string msg = duckdb_error_data_message(e);
  duckdb_destroy_error_data(&e);
  return msg;
}

struct ResultGuard {
  duckdb_result r{};
  ~ResultGuard() { duckdb_destroy_result(&r); }
};

}  // namespace

void DuckConnection::Exec(const std::string& sql) {
  ResultGuard g;
  if (duckdb_query(con_, sql.c_str(), &g.r) != DuckDBSuccess) {
    throw DuckError(std::string(duckdb_result_error(&g.r)) + "\nSQL: " + sql);
  }
}

void DuckConnection::Query(const std::string& sql,
                           const std::function<void(const DuckChunk&)>& on_chunk) {
  ResultGuard g;
  if (duckdb_query(con_, sql.c_str(), &g.r) != DuckDBSuccess) {
    throw DuckError(std::string(duckdb_result_error(&g.r)) + "\nSQL: " + sql);
  }
  while (true) {
    duckdb_data_chunk c = duckdb_fetch_chunk(g.r);
    if (c == nullptr) break;
    DuckChunk chunk(c);
    on_chunk(chunk);
  }
}

std::int64_t DuckConnection::ScalarInt(const std::string& sql) {
  std::optional<std::int64_t> v;
  Query(sql, [&](const DuckChunk& c) {
    if (!v && c.size() > 0) v = c.Int(0, 0);
  });
  if (!v) throw DuckError("scalar query returned no value: " + sql);
  return *v;
}

void DuckConnection::AppendStrings(const std::string& table,
                                   const std::vector<std::string_view>& values) {
  duckdb_appender app = nullptr;
  if (duckdb_appender_create(con_, nullptr, table.c_str(), &app) != DuckDBSuccess) {
    std::string msg = AppenderMessage(app);
    duckdb_appender_destroy(&app);
    throw DuckError("appender on " + table + ": " + msg);
  }
  for (const auto v : values) {
    if (duckdb_append_varchar_length(app, v.data(), v.size()) != DuckDBSuccess ||
        duckdb_appender_end_row(app) != DuckDBSuccess) {
      std::string msg = AppenderMessage(app);
      duckdb_appender_destroy(&app);
      throw DuckError("append to " + table + ": " + msg);
    }
  }
  const bool ok = duckdb_appender_destroy(&app) == DuckDBSuccess;  // flushes
  if (!ok) throw DuckError("appender flush on " + table + " failed");
}

std::string SqlQuote(std::string_view s) {
  std::string out = "'";
  for (const char c : s) {
    if (c == '\'') out += "''";
    else out.push_back(c);
  }
  out += "'";
  return out;
}

}  // namespace fedgraph
