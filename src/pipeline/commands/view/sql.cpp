#include "sql.hpp"

#include "../../common/column_lookup.hpp"
#include "../../../sqlite/csv_loader.hpp"
#include "../../../sqlite/sqlite_db.hpp"

#include <SQLiteCpp/SQLiteCpp.h>
#include <csv.hpp>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <unordered_set>

namespace csvzall::pipeline::commands::view_internal {
namespace {

using Json = nlohmann::ordered_json;

struct AffinityStats {
  bool saw_numeric = false;
  bool needs_text = false;
};

bool IsSqliteNumericType(csv::DataType type) {
  return (type >= csv::DataType::CSV_INT8 && type <= csv::DataType::CSV_INT64) ||
         type == csv::DataType::CSV_DOUBLE;
}

void ObserveType(AffinityStats& stats, csv::DataType type) {
  if (type == csv::DataType::CSV_NULL) {
    return;
  }
  if (IsSqliteNumericType(type)) {
    stats.saw_numeric = true;
    return;
  }
  stats.needs_text = true;
}

const char* AffinitySql(sqlite::SqliteColumnAffinity affinity) {
  switch (affinity) {
    case sqlite::SqliteColumnAffinity::Numeric:
      return "NUMERIC";
    case sqlite::SqliteColumnAffinity::Text:
    default:
      return "TEXT";
  }
}

void ValidateReadOnlyQuery(SQLite::Database& db, const std::string& sql) {
  sqlite3_stmt* statement = nullptr;
  const char* tail = nullptr;
  const auto rc = sqlite3_prepare_v2(db.getHandle(), sql.c_str(), -1, &statement, &tail);
  const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> prepared(statement, sqlite3_finalize);
  if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db.getHandle()));
  if (!statement || !sqlite3_stmt_readonly(statement) || sqlite3_column_count(statement) <= 0) {
    throw std::runtime_error("SQL preview only supports read-only queries returning a result set.");
  }
  // Ask SQLite where the first statement ends: semicolons in strings/comments
  // are data. Preparing the remaining tail accepts comments but no second SQL.
  sqlite3_stmt* extra = nullptr;
  const auto tail_rc = sqlite3_prepare_v2(db.getHandle(), tail, -1, &extra, nullptr);
  const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> remaining(extra, sqlite3_finalize);
  if (tail_rc != SQLITE_OK || extra) throw std::runtime_error("SQL preview accepts one statement at a time.");
}

std::vector<sqlite::SqliteColumnAffinity> InferAffinitiesFromRows(const CsvViewData& data) {
  std::vector<AffinityStats> stats(data.headers().size());
  data.visit_rows(0, data.row_count(), [&](std::uint64_t, std::span<const std::string_view> row) {
    for (std::size_t i = 0; i < row.size(); ++i) {
      if (!stats[i].needs_text) ObserveType(stats[i], csv::internals::data_type(row[i]));
    }
  });

  std::vector<sqlite::SqliteColumnAffinity> affinities;
  affinities.reserve(stats.size());
  for (const auto& column_stats : stats) {
    affinities.push_back(column_stats.saw_numeric && !column_stats.needs_text
                             ? sqlite::SqliteColumnAffinity::Numeric
                             : sqlite::SqliteColumnAffinity::Text);
  }
  return affinities;
}

std::string BuildCreateTableSql(const std::vector<std::string>& headers,
                                const std::vector<sqlite::SqliteColumnAffinity>& affinities) {
  std::ostringstream sql;
  sql << "CREATE TABLE " << sqlite::QuoteIdentifier(std::string(kViewerSqlTableName)) << " (";
  for (std::size_t i = 0; i < headers.size(); ++i) {
    if (i > 0) {
      sql << ", ";
    }
    sql << sqlite::QuoteIdentifier(headers[i]) << ' ' << AffinitySql(affinities[i]);
  }
  sql << ')';
  return sql.str();
}

std::string BuildInsertSql(std::size_t column_count) {
  std::ostringstream sql;
  sql << "INSERT INTO " << sqlite::QuoteIdentifier(std::string(kViewerSqlTableName)) << " VALUES (";
  for (std::size_t i = 0; i < column_count; ++i) {
    if (i > 0) {
      sql << ", ";
    }
    sql << '?';
  }
  sql << ')';
  return sql.str();
}

void LoadViewerDataIntoSqlite(SQLite::Database& db, const CsvViewData& data) {
  const auto headers = ViewerSqlColumns(data);
  const auto affinities = InferAffinitiesFromRows(data);
  db.exec("PRAGMA journal_mode = OFF");
  db.exec(BuildCreateTableSql(headers, affinities));

  SQLite::Statement insert(db, BuildInsertSql(headers.size()));
  SQLite::Transaction transaction(db);
  data.visit_rows(0, data.row_count(), [&](std::uint64_t, std::span<const std::string_view> row) {
    for (std::size_t i = 0; i < row.size(); ++i) {
      const auto value = row[i];
      if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::length_error("CSV field exceeds SQLite's text length limit");
      }
      insert.bind(static_cast<int>(i + 1), value.empty() ? "" : value.data(),
                  static_cast<int>(value.size()));
    }
    insert.exec();
    insert.reset();
  });
  if (data.source_changed()) {
    throw std::runtime_error("CSV changed while loading the SQL preview. Reload the file and try again.");
  }
  transaction.commit();
}

}  // namespace

std::string DefaultViewerSqlQuery() {
  return "SELECT *\nFROM " + std::string(kViewerSqlTableName) + "\nLIMIT 100;";
}

std::vector<std::string> ViewerSqlColumns(const CsvViewData& data) {
  const auto lowercase = [](std::string name) {
    std::ranges::transform(name, name.begin(), [](char c) {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return name;
  };
  const auto& names = data.headers();
  std::unordered_set<std::string> reserved;
  for (const auto& name : names) if (!name.empty()) reserved.insert(lowercase(name));
  std::unordered_set<std::string> used;
  auto aliases = names;
  for (std::size_t i = 0; i < aliases.size(); ++i) {
    auto& alias = aliases[i];
    if (!alias.empty() && used.insert(lowercase(alias)).second) continue;
    alias = "column_" + std::to_string(i + 1);
    while (reserved.contains(lowercase(alias)) || used.contains(lowercase(alias))) alias += '_';
    used.insert(lowercase(alias));
  }
  return aliases;
}

std::string BuildSqlQueryResultJson(CsvViewData& data, std::string_view sql) {
  data.finish_index();
  auto query_text = common::Trim(std::string(sql));
  if (query_text.empty()) {
    query_text = "SELECT * FROM " + std::string(kViewerSqlTableName);
  }
  SQLite::Database db(":memory:", SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
  sqlite::RegisterCsvzallSqliteFunctions(db);
  LoadViewerDataIntoSqlite(db, data);
  db.exec("PRAGMA query_only = ON");
  ValidateReadOnlyQuery(db, query_text);

  SQLite::Statement query(db, query_text);
  if (query.getColumnCount() <= 0) {
    throw std::runtime_error("SQL query must return a result set.");
  }

  Json rows = Json::array();
  while (query.executeStep()) {
    rows.push_back(sqlite::StatementRowValues(query));
  }

  Json result;
  result["ok"] = true;
  result["tableName"] = kViewerSqlTableName;
  result["columns"] = sqlite::StatementColumnNames(query);
  result["rows"] = std::move(rows);
  result["totalRows"] = result["rows"].size();
  return result.dump();
}

}  // namespace csvzall::pipeline::commands::view_internal
