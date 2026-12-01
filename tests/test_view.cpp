#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <sys/xattr.h>
#include <nlohmann/json.hpp>
#include "../src/pipeline/commands/view/json_file.hpp"
#endif

#include "../vendor/httplib/httplib.h"

#include "../src/pipeline/commands/view.hpp"
#include "../src/pipeline/commands/view/json.hpp"
#include "../src/pipeline/commands/view/sql.hpp"
#include "common_test_utils.hpp"

using namespace csvzall;

namespace {

std::filesystem::path WriteTempCsv(const std::string& text, const std::string& name) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream output(path, std::ios::binary);
  output << text;
  output.close();
  return path;
}

std::vector<std::vector<std::string>> ReadAllRows(const std::filesystem::path& path) {
  csv::CSVReader reader(path.string(), csv::CSVFormat().header_row(0));
  std::vector<std::vector<std::string>> rows;
  for (auto& row : reader) {
    rows.emplace_back(std::vector<std::string>(row));
  }
  return rows;
}

std::vector<std::string> ReadHeaders(const std::filesystem::path& path) {
  csv::CSVReader reader(path.string(), csv::CSVFormat().header_row(0));
  return reader.get_col_names();
}

std::filesystem::path WriteTempViewerAssets(const std::string& name) {
  const auto dir = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  {
    std::ofstream output(dir / "index.html", std::ios::binary);
    output << "<!doctype html><title>dev viewer</title>";
  }
  {
    std::ofstream output(dir / "viewer.css", std::ios::binary);
    output << "body { color: rgb(1, 2, 3); }";
  }
  {
    std::ofstream output(dir / "viewer.js", std::ios::binary);
    output << "window.csvzallDevViewer = true;";
  }
  std::filesystem::create_directories(dir / "modules");
  {
    std::ofstream output(dir / "modules" / "sql.mjs", std::ios::binary);
    output << "export const csvzallDevSqlModule = true;";
  }
  std::filesystem::create_directories(dir / "modules" / "features");
  {
    std::ofstream output(dir / "modules" / "features" / "probe.css", std::ios::binary);
    output << ".probe { color: green; }";
  }
  {
    // Must not be readable through a module route containing '..'.
    std::ofstream output(dir / "private.mjs", std::ios::binary);
    output << "private fixture contents";
  }
  return dir;
}

std::filesystem::path TempDir(const std::string& name) {
  const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
  auto path = std::filesystem::temp_directory_path() / (name + "_" + std::to_string(suffix));
  std::filesystem::create_directories(path);
  return path;
}

std::string ReadTextFile(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  REQUIRE(input.is_open());
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

}  // namespace

#if defined(__linux__) || defined(__APPLE__)
TEST_CASE("view JSON: save preserves user file attributes") {
  const auto dir = TempDir("csvzall_json_attribute");
  const auto path = dir / "source.json";
  std::ofstream(path) << "{}";
  constexpr char attribute[] = "user.csvzall-test";
  constexpr char tag[] = "work";
#ifdef __APPLE__
  const auto result = setxattr(path.c_str(), attribute, tag, sizeof(tag), 0, 0);
#else
  const auto result = setxattr(path.c_str(), attribute, tag, sizeof(tag), 0);
#endif
  if (result < 0 && errno == ENOTSUP) {
    std::filesystem::remove_all(dir);
    SKIP("Temporary filesystem has no extended attributes");
  }
  REQUIRE(result == 0);
  pipeline::commands::view_internal::JsonFile file(path);
  const auto document = nlohmann::json::parse(file.Document(true));
  file.Save(document.at("revision").get<std::string>(), "[]");
  char value[sizeof(tag)]{};
#ifdef __APPLE__
  REQUIRE(getxattr(path.c_str(), attribute, value, sizeof(value), 0, 0) == sizeof(tag));
#else
  REQUIRE(getxattr(path.c_str(), attribute, value, sizeof(value)) == sizeof(tag));
#endif
  REQUIRE(std::string(value, sizeof(value)) == std::string(tag, sizeof(tag)));
  std::filesystem::remove_all(dir);
}
#endif

TEST_CASE("view: loads CSV rows with shared parser behavior") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall view's sample.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  pipeline::RunStats stats;
  const auto data = pipeline::commands::CsvIndexedFile::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  REQUIRE(data.file_name() == "csvzall view's sample.csv");
  REQUIRE(data.headers() == std::vector<std::string>{"name", "value"});
  REQUIRE(data.row_count() == 2);
  REQUIRE(data.read_rows(1, 1) == std::vector<std::vector<std::string>>{{"bob", "20"}});
  REQUIRE(stats.rows_processed == 2);

  std::filesystem::remove(path);
}

TEST_CASE("view: empty CSV reports a helpful header message") {
  const auto path = WriteTempCsv("", "csvzall_view_empty.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  pipeline::RunStats stats;
  std::ostringstream output;
  std::string error;
  auto logger = tests::MakeNullLogger();
  logger.error = [&error](const std::string& message) {
    error = message;
  };

  const auto rc = pipeline::commands::RunView(
      path.string(), output, options, logger, stats, 0, false, true, true);

  REQUIRE(rc == 1);
  CHECK(error.find("CSV file is empty") != std::string::npos);
  CHECK(error.find("header row") != std::string::npos);
  CHECK(output.str().empty());

  std::filesystem::remove(path);
}

TEST_CASE("csv-parser: CSVRow byte_offset reports data row source offsets") {
  SECTION("LF rows") {
    const auto text = std::string{"a,b\n1,2\n3,4\n"};
    const auto path = WriteTempCsv(text, "csvzall_view_offsets_lf.csv");
    csv::CSVReader reader(path.string(), csv::CSVFormat().header_row(0));
    auto it = reader.begin();
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 4);
    ++it;
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 8);
    std::filesystem::remove(path);
  }

  SECTION("CRLF rows") {
    const auto text = std::string{"a,b\r\n1,2\r\n3,4\r\n"};
    const auto path = WriteTempCsv(text, "csvzall_view_offsets_crlf.csv");
    csv::CSVReader reader(path.string(), csv::CSVFormat().header_row(0));
    auto it = reader.begin();
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 5);
    ++it;
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 10);
    std::filesystem::remove(path);
  }

  SECTION("quoted multiline rows") {
    const auto text = std::string{"a,b\n\"x\ny\",2\nz,3\n"};
    const auto path = WriteTempCsv(text, "csvzall_view_offsets_multiline.csv");
    csv::CSVReader reader(path.string(), csv::CSVFormat().header_row(0));
    auto it = reader.begin();
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 4);
    ++it;
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 12);
    std::filesystem::remove(path);
  }

  SECTION("stream rows") {
    std::stringstream input{"a,b\n1,2\n3,4\n"};
    csv::CSVReader reader(input, csv::CSVFormat().header_row(0));
    auto it = reader.begin();
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 4);
    ++it;
    REQUIRE(it != reader.end());
    REQUIRE(it->byte_offset() == 8);
  }
}

TEST_CASE("view: indexed reader returns requested row windows without storing all cells") {
  const auto csv = std::string{
      "name,note\n"
      "alice,first\n"
      "\"bob\nsmith\",multiline\n"
      "charlie,last\n"};
  const auto path = WriteTempCsv(csv, "csvzall_view_indexed_windows.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  pipeline::RunStats stats;
  const auto indexed = pipeline::commands::CsvIndexedFile::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  REQUIRE(indexed.headers() == std::vector<std::string>{"name", "note"});
  REQUIRE(indexed.row_count() == 3);
  REQUIRE(indexed.read_rows(0, 1) == std::vector<std::vector<std::string>>{{"alice", "first"}});
  REQUIRE(indexed.read_rows(1, 2) == std::vector<std::vector<std::string>>{
      {"bob\nsmith", "multiline"},
      {"charlie", "last"}});
  REQUIRE(indexed.read_rows(3, 10).empty());

  std::filesystem::remove(path);
}

TEST_CASE("view: auto mode uses row-offset paging for ordinary files") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_auto_paged.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Auto;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  REQUIRE(data.mode() == pipeline::commands::CsvViewDataMode::Paged);
  REQUIRE(data.mode_name() == "paged");
  REQUIRE(data.headers() == std::vector<std::string>{"name", "value"});
  REQUIRE(data.row_count() == 3);
  REQUIRE(data.read_rows(0, 3) == std::vector<std::vector<std::string>>{
      {"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  REQUIRE(stats.rows_processed == 3);

  std::filesystem::remove(path);
}

TEST_CASE("view: forced paged mode keeps row-offset paging for ordinary files") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_forced_paged.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  REQUIRE(data.mode() == pipeline::commands::CsvViewDataMode::Paged);
  REQUIRE(data.mode_name() == "paged");
  REQUIRE(data.read_rows(1, 1) == std::vector<std::vector<std::string>>{{"bob", "20"}});

  std::filesystem::remove(path);
}

TEST_CASE("view: serves token-gated schema and row pages over localhost") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_server.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);

  httplib::Headers headers{{"X-Session-Token", "test-token"}};
  httplib::Result ready;
  for (int attempt = 0; attempt < 20; ++attempt) {
    ready = client.Get("/api/health", headers);
    if (ready && ready->status == 200) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
  REQUIRE(ready);
  REQUIRE(ready->status == 200);

  const auto unauthorized = client.Get("/");
  REQUIRE(unauthorized);
  REQUIRE(unauthorized->status == 403);

  const auto viewer = client.Get("/?token=test-token");
  REQUIRE(viewer);
  REQUIRE(viewer->status == 200);
  REQUIRE(viewer->body.find("csvzall view") != std::string::npos);
  REQUIRE(viewer->body.find("type=\"module\" src=\"/assets/viewer.js\"") != std::string::npos);
  REQUIRE(viewer->body.find("heatmap-chart-form") == std::string::npos);
  // Every transitive module and optional stylesheet must be reachable from a
  // production binary. Nested feature routes are covered as HTTP, not just
  // entries in the generated asset table.
  for (const auto* route : {"shell.mjs", "shell-markup.mjs", "csv-options.mjs", "compact-layout.mjs", "host-grid.mjs", "save-state.mjs", "local-file.mjs", "note-export.mjs",
       "adapters/native.mjs", "features/sql.mjs", "features/charts.mjs", "features/style.mjs", "chart-form.mjs"}) {
    const auto module = client.Get(std::string("/assets/modules/") + route);
    INFO(route);
    REQUIRE(module);
    REQUIRE(module->status == 200);
    REQUIRE_FALSE(module->body.empty());
    REQUIRE(module->get_header_value("Content-Type") == "application/javascript");
  }
  for (const auto* name : {"sql", "charts"}) {
    const auto style = client.Get(std::string("/assets/modules/features/") + name + ".css");
    REQUIRE(style);
    REQUIRE(style->status == 200);
    REQUIRE(style->get_header_value("Content-Type") == "text/css");
  }
  const auto shell = client.Get("/assets/modules/shell.mjs");
  REQUIRE(shell->body.find("createViewerShell") != std::string::npos);
  REQUIRE(shell->body.find("sourceRowId") != std::string::npos);
  REQUIRE(shell->body.find("/api/sql-query") == std::string::npos);
  REQUIRE(shell->body.find("mountChartForm") == std::string::npos);
  const auto viewer_js = client.Get("/assets/viewer.js");
  REQUIRE(viewer_js);
  REQUIRE(viewer_js->status == 200);
  REQUIRE(viewer_js->body.find("createContextMenu") != std::string::npos);

  const auto sql_module = client.Get("/assets/modules/sql.mjs");
  REQUIRE(sql_module);
  REQUIRE(sql_module->status == 200);
  REQUIRE(sql_module->body.find("VIEWER_SQL_TABLE_NAME") != std::string::npos);
  REQUIRE(sql_module->body.find("defaultSqlQuery") != std::string::npos);
  REQUIRE(sql_module->body.find("installSqlViewer") != std::string::npos);
  REQUIRE(sql_module->get_header_value("Content-Type") == "application/javascript");

  const auto grid_module = client.Get("/assets/modules/grid.mjs");
  REQUIRE(grid_module);
  REQUIRE(grid_module->status == 200);
  REQUIRE(grid_module->body.find("Query column") != std::string::npos);
  REQUIRE(grid_module->body.find("Rename Column") != std::string::npos);

  const auto table_form = client.Get("/assets/modules/table-form.mjs");
  REQUIRE(table_form);
  REQUIRE(table_form->status == 200);
  REQUIRE(table_form->body.find("mountTableForm") != std::string::npos);
  REQUIRE(table_form->body.find("Select at least one column.") != std::string::npos);
  REQUIRE(table_form->body.find("SQLite query") != std::string::npos);
  REQUIRE(table_form->get_header_value("Content-Type") == "application/javascript");

  const auto ag_grid_css = client.Get("/assets/ag-grid.css");
  REQUIRE(ag_grid_css);
  REQUIRE(ag_grid_css->status == 200);
  REQUIRE(ag_grid_css->body.find(".ag-") != std::string::npos);

  const auto popright_css = client.Get("/assets/popright/styles.css");
  REQUIRE(popright_css);
  REQUIRE(popright_css->status == 200);
  REQUIRE(popright_css->body.find("popright-menu") != std::string::npos);

  const auto popright_js = client.Get("/assets/popright/index.js");
  REQUIRE(popright_js);
  REQUIRE(popright_js->status == 200);
  REQUIRE(popright_js->body.find("createContextMenu") != std::string::npos);
  REQUIRE(popright_js->body.find("createDropdownMenu") != std::string::npos);

  const auto popright_render_js = client.Get("/assets/popright/render/root.js");
  REQUIRE(popright_render_js);
  REQUIRE(popright_render_js->status == 200);
  REQUIRE(popright_render_js->body.find("createMenuRoot") != std::string::npos);

  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  REQUIRE(schema->status == 200);
  REQUIRE(
      schema->body ==
      R"({"file":"csvzall_view_server.csv","columns":["name","value"],"columnIds":["@csvzall:0","@csvzall:1"],"generatedColumns":[false,false],"indexComplete":true,"readOnly":true,"editable":false,"mode":"paged","totalRows":3,"sqlTableName":"data","csvOptions":{"delimiter":",","quote":"\"","hasHeaders":true,"bom":false}})");

  const auto rows = client.Get("/api/rows?offset=1&limit=1", headers);
  REQUIRE(rows);
  REQUIRE(rows->status == 200);
  REQUIRE(rows->body.find("\"offset\":1") != std::string::npos);
  REQUIRE(rows->body.find("\"limit\":1") != std::string::npos);
  REQUIRE(rows->body.find("\"totalRows\":3") != std::string::npos);
  REQUIRE(rows->body.find("\"rows\":[[\"bob\",\"20\"]]") != std::string::npos);
  REQUIRE(rows->body.find("charlie") == std::string::npos);

  const auto clamped_rows = client.Get("/api/rows?offset=0&limit=999999", headers);
  REQUIRE(clamped_rows);
  REQUIRE(clamped_rows->status == 200);
  REQUIRE(clamped_rows->body.find("\"limit\":3") != std::string::npos);

  const auto invalid_rows = client.Get("/api/rows?offset=-1&limit=1", headers);
  REQUIRE(invalid_rows);
  REQUIRE(invalid_rows->status == 400);

  const auto sorted = client.Get("/api/rows?offset=1&limit=2&sortColumn=value&sortDirection=desc", headers);
  REQUIRE(sorted);
  REQUIRE(sorted->status == 200);
  CHECK(sorted->body.find("\"rows\":[[\"bob\",\"20\"],[\"alice\",\"10\"]]") != std::string::npos);
  CHECK(sorted->body.find("\"rowIds\":[1,0]") != std::string::npos);

  const auto invalid_sort = client.Get("/api/rows?sortColumn=missing&sortDirection=asc", headers);
  REQUIRE(invalid_sort);
  CHECK(invalid_sort->status == 400);

  const auto sql = client.Post(
      "/api/sql-query",
      headers,
      R"({"sql":"SELECT name AS person, value + 5 AS adjusted FROM data WHERE value >= 20 ORDER BY adjusted DESC"})",
      "application/json");
  REQUIRE(sql);
  REQUIRE(sql->status == 200);
  REQUIRE(sql->body.find("\"columns\":[\"person\",\"adjusted\"]") != std::string::npos);
  REQUIRE(sql->body.find("\"rows\":[[\"charlie\",\"35\"],[\"bob\",\"25\"]]") != std::string::npos);

  const auto empty_sql = client.Post("/api/sql-query", headers, R"({"sql":""})", "application/json");
  REQUIRE(empty_sql);
  REQUIRE(empty_sql->status == 200);
  REQUIRE(empty_sql->body.find("\"columns\":[\"name\",\"value\"]") != std::string::npos);
  REQUIRE(empty_sql->body.find("\"totalRows\":3") != std::string::npos);

  const auto bad_sql = client.Post(
      "/api/sql-query", headers, R"({"sql":"SELECT missing FROM data"})", "application/json");
  REQUIRE(bad_sql);
  REQUIRE(bad_sql->status == 400);
  REQUIRE(bad_sql->body.find("no such column") != std::string::npos);

  const auto quoted_semicolon = client.Post("/api/sql-query", headers,
      R"({"sql":"/* comment ; */ SELECT ';' AS label; -- trailing ; comment"})", "application/json");
  REQUIRE(quoted_semicolon);
  CHECK(quoted_semicolon->status == 200);
  CHECK(quoted_semicolon->body.find("\"rows\":[[\";\"]]") != std::string::npos);
  for (const auto& query_text : {"SELECT * FROM data; DELETE FROM data", "WITH x AS (SELECT 1) DELETE FROM data RETURNING name"}) {
    const auto invalid_query = client.Post("/api/sql-query", headers,
        std::string("{\"sql\":\"") + query_text + "\"}", "application/json");
    REQUIRE(invalid_query);
    CHECK(invalid_query->status == 400);
  }

  const auto health = client.Get("/api/health", headers);
  REQUIRE(health);
  REQUIRE(health->status == 200);
  REQUIRE(health->body.find("\"readOnly\":true") != std::string::npos);

  const auto forbidden = client.Get("/api/schema");
  REQUIRE(forbidden);
  REQUIRE(forbidden->status == 403);

  const auto wrong_token = client.Get("/api/schema", httplib::Headers{{"X-Session-Token", "wrong-token"}});
  REQUIRE(wrong_token);
  REQUIRE(wrong_token->status == 403);

  const auto post_rows = client.Post("/api/rows", headers, "", "application/json");
  REQUIRE(post_rows);
  REQUIRE(post_rows->status == 404);

  server.Stop();
  std::filesystem::remove(path);
}

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint creates heatmap config and missing SVG output without editing CSV") {
#else
TEST_CASE("view: Add chart endpoint creates heatmap config without editing CSV") {
#endif
  const auto dir = TempDir("csvzall_view_chart_config");
  const auto path = dir / "gym.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "date,count,note\n2026-01-01,1,Gym\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);

  const auto unauthorized = client.Post(
      "/api/chart-config/heatmap",
      R"({"id":"gym-heatmap","date":"date","value":"count","label":"note","start":"2026-01-01","end":"2026-12-31","output":"charts/gym.svg","runOnSave":true})",
      "application/json");
  REQUIRE(unauthorized);
  REQUIRE(unauthorized->status == 403);

  httplib::Headers headers{{"X-Session-Token", "test-token"}};
  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"id":"gym-heatmap","date":"date","value":"count","label":"note","start":"2026-01-01","end":"2026-12-31","title":"Gym","output":"charts/gym.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
#ifdef CSVZALL_HAVE_SVGPLOT
  REQUIRE(response->status == 200);
  REQUIRE(response->body.find("\"ok\":true") != std::string::npos);
  REQUIRE(response->body.find("\"generated\":true") != std::string::npos);
#else
  REQUIRE(response->status == 400);
  REQUIRE(response->body.find("SVG chart rendering is disabled") != std::string::npos);
#endif

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("\"id\": \"gym-heatmap\"") != std::string::npos);
  CHECK(config_text.find("\"type\": \"heatmap\"") != std::string::npos);
  CHECK(config_text.find("\"input\": \"gym.csv\"") != std::string::npos);
  CHECK(config_text.find("\"output\": \"charts/gym.svg\"") != std::string::npos);
  CHECK(config_text.find("\"date\": \"date\"") != std::string::npos);
  CHECK(config_text.find("\"value\": \"count\"") != std::string::npos);
  CHECK(config_text.find("\"label\": \"note\"") != std::string::npos);
  CHECK(config_text.find("\"runOnSave\": true") != std::string::npos);
  CHECK(ReadTextFile(path).find("2026-01-01,1,Gym") != std::string::npos);
#ifdef CSVZALL_HAVE_SVGPLOT
  const auto chart_output = dir / "charts" / "gym.svg";
  CHECK(std::filesystem::exists(chart_output));
  const auto svg = ReadTextFile(chart_output);
  CHECK(svg.find("<svg") != std::string::npos);
  CHECK(svg.find("Gym") != std::string::npos);
#endif

  std::filesystem::remove_all(dir);
}

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint creates markdown table config and output") {
  const auto dir = TempDir("csvzall_view_markdown_table_config");
  const auto path = dir / "events.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "date,content,count\n2026-01-01,Gym|Lift,1\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"type":"markdown-table","id":"events-table","columns":["content","date"],"output":"charts/events.md","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);
  REQUIRE(response->body.find("\"generated\":true") != std::string::npos);

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("\"type\": \"markdown-table\"") != std::string::npos);
  CHECK(config_text.find("\"columns\":") != std::string::npos);
  CHECK(config_text.find("\"content\"") != std::string::npos);
  CHECK(config_text.find("\"date\"") != std::string::npos);
  CHECK(config_text.find("\"output\": \"charts/events.md\"") != std::string::npos);

  const auto markdown = ReadTextFile(dir / "charts" / "events.md");
  CHECK(markdown.find("| content   | date       |") != std::string::npos);
  CHECK(markdown.find("Gym\\|Lift") != std::string::npos);
  CHECK(markdown.find("count") == std::string::npos);

  std::filesystem::remove_all(dir);
}
#endif

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view edit: save regenerates runOnSave markdown table outputs") {
  const bool obsidian = GENERATE(false, true);
  const auto dir = TempDir("csvzall_view_markdown_table_save");
  const auto path = dir / "events.csv";
  std::filesystem::create_directories(dir / ".csvzall");
  {
    std::ofstream output(path, std::ios::binary);
    output << "name,value\nalpha,1\ngamma,3\n";
  }
  {
    std::ofstream config(dir / ".csvzall" / "charts.json", std::ios::binary);
    config
        << "{\n"
        << "  \"charts\": [\n"
        << "    {\"id\":\"events-table\",\"type\":\"markdown-table\",\"input\":\"events.csv\","
        << "\"output\":\"charts/events.md\",\"runOnSave\":true,"
        << "\"options\":{\"columns\":[\"name\",\"value\"]}}\n"
        << "  ]\n"
        << "}\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token", {}, obsidian}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto insert = client.Post(
      "/api/insert-row", headers, R"({"row":1,"values":["beta","2"]})",
      "application/json");
  REQUIRE(insert);
  REQUIRE(insert->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  CHECK(save->body.find(obsidian ? "\"chartsGenerated\":0" : "\"chartsGenerated\":1") != std::string::npos);
  if (obsidian) {
    CHECK_FALSE(std::filesystem::exists(dir / "charts" / "events.md"));
    const auto generate = client.Post("/api/chart-config/generate", headers,
        R"({"id":"events-table"})", "application/json");
    REQUIRE(generate);
    CHECK(generate->status == 200);
  }
  server.Stop();

  const auto markdown = ReadTextFile(dir / "charts" / "events.md");
  CHECK(markdown.find("| beta  | 2     |") != std::string::npos);
  CHECK(markdown.find("| gamma | 3     |") != std::string::npos);

  std::filesystem::remove_all(dir);
}
#endif

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint keeps config-only sql when the form omits it") {
  const auto dir = TempDir("csvzall_view_chart_sql_preserved");
  const auto path = dir / "rides.csv";
  std::filesystem::create_directories(dir / ".csvzall");
  {
    std::ofstream output(path, std::ios::binary);
    output << "day,miles\n2026-01-01,3\n2026-01-15,4\n2026-02-01,5\n";
  }
  {
    std::ofstream config(dir / ".csvzall" / "charts.json", std::ios::binary);
    config << R"({"charts":[{"id":"monthly","type":"bar","input":"rides.csv","output":"charts/monthly.svg",)"
           << R"("options":{"sql":"SELECT substr(day,1,7) AS month, SUM(miles) AS miles FROM data GROUP BY month","label":"month","values":[{"column":"miles","label":"Distance","color":"#123456"}],"xLabel":"Month","yLabel":"Miles"}}]})";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"type":"bar","id":"monthly","label":"month","value":"miles","title":"Monthly","output":"charts/monthly.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("GROUP BY month") != std::string::npos);
  CHECK(config_text.find("\"title\": \"Monthly\"") != std::string::npos);
  const auto svg = ReadTextFile(dir / "charts" / "monthly.svg");
  CHECK(svg.find(">2026-01</text>") != std::string::npos);
  CHECK(svg.find(">2026-01-15</text>") == std::string::npos);
  CHECK(config_text.find("Distance") != std::string::npos);
  CHECK(config_text.find("#123456") != std::string::npos);
  CHECK(config_text.find("Month") != std::string::npos);
  const auto legacy = client.Post(
      "/api/chart-config/heatmap", headers,
      R"({"type":"bar","id":"monthly","sql":"","label":"month","value":"miles","output":"charts/monthly.svg"})",
      "application/json");
  REQUIRE(legacy);
  REQUIRE(legacy->status == 200);
  CHECK(ReadTextFile(dir / ".csvzall" / "charts.json").find("GROUP BY month") != std::string::npos);
  const auto cleared = client.Post(
      "/api/chart-config/heatmap", headers,
      R"({"type":"bar","id":"monthly","sql":"","clearSql":true,"label":"day","value":"miles","xLabel":"Training day","yLabel":"Distance ridden","output":"charts/monthly.svg","runOnSave":false})",
      "application/json");
  REQUIRE(cleared);
  REQUIRE(cleared->status == 200);
  const auto cleared_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(cleared_text.find("GROUP BY month") == std::string::npos);
  CHECK(cleared_text.find("Distance") != std::string::npos);
  CHECK(cleared_text.find("#123456") != std::string::npos);
  CHECK(cleared_text.find("Training day") != std::string::npos);
  CHECK(cleared_text.find("Distance ridden") != std::string::npos);
  server.Stop();

  std::filesystem::remove_all(dir);
}
#endif

TEST_CASE("view: Add chart endpoint lists and upserts current CSV charts") {
  const auto dir = TempDir("csvzall_view_chart_config_existing");
  std::filesystem::create_directories(dir / ".csvzall");
  std::filesystem::create_directories(dir / "data");
  {
    std::ofstream config(dir / ".csvzall" / "charts.json", std::ios::binary);
    config
        << "{\n"
        << "  \"charts\": [\n"
        << "    {\"id\":\"existing\",\"type\":\"heatmap\",\"input\":\"old.csv\",\"output\":\"old.svg\",\"options\":{\"date\":\"date\",\"start\":\"2026-01-01\",\"end\":\"2026-01-31\"}},\n"
        << "    {\"id\":\"gym-heatmap\",\"type\":\"heatmap\",\"input\":\"data/gym.csv\",\"output\":\"charts/old.svg\",\"options\":{\"date\":\"date\",\"value\":\"count\",\"start\":\"2026-01-01\",\"end\":\"2026-01-31\"}},\n"
        << "    {\"id\":\"gym-heatmap\",\"type\":\"heatmap\",\"input\":\"data/gym.csv\",\"output\":\"charts/duplicate.svg\",\"options\":{\"date\":\"date\",\"value\":\"count\",\"start\":\"2026-02-01\",\"end\":\"2026-02-28\"}}\n"
        << "  ]\n"
        << "}\n";
  }
  const auto path = dir / "data" / "gym.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "date,count\n2026-01-01,1\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto list_before = client.Get("/api/chart-config", headers);
  REQUIRE(list_before);
  REQUIRE(list_before->status == 200);
  CHECK(list_before->body.find("\"id\":\"gym-heatmap\"") != std::string::npos);
  const auto listed_chart = list_before->body.find("\"id\":\"gym-heatmap\"");
  CHECK(list_before->body.find("\"id\":\"gym-heatmap\"", listed_chart + 1) == std::string::npos);
  CHECK(list_before->body.find("\"id\":\"existing\"") == std::string::npos);

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"id":"gym-heatmap","date":"date","value":"count","lookback":"365d","end":"2026-12-31","output":"charts/gym.svg","runOnSave":false})",
      "application/json");
  REQUIRE(response);
#ifdef CSVZALL_HAVE_SVGPLOT
  REQUIRE(response->status == 200);
  CHECK(response->body.find("\"action\":\"updated\"") != std::string::npos);
#else
  REQUIRE(response->status == 400);
#endif

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("\"id\": \"existing\"") != std::string::npos);
  CHECK(config_text.find("\"id\": \"gym-heatmap\"") != std::string::npos);
  CHECK(config_text.find("\"input\": \"data/gym.csv\"") != std::string::npos);
  CHECK(config_text.find("\"output\": \"charts/gym.svg\"") != std::string::npos);
  CHECK(config_text.find("\"lookback\": \"365d\"") != std::string::npos);
  CHECK(config_text.find("\"runOnSave\": false") != std::string::npos);
  CHECK(config_text.find("duplicate.svg") == std::string::npos);

#ifdef CSVZALL_HAVE_SVGPLOT
  const auto generate = client.Post(
      "/api/chart-config/generate",
      headers,
      R"({"id":"gym-heatmap"})",
      "application/json");
  REQUIRE(generate);
  REQUIRE(generate->status == 200);
  CHECK(generate->body.find("\"generated\":true") != std::string::npos);
  CHECK(std::filesystem::exists(dir / "charts" / "gym.svg"));
#endif

  std::filesystem::remove_all(dir);
}

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint creates bar chart configs") {
  const auto dir = TempDir("csvzall_view_bar_chart_config");
  const auto path = dir / "volume.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "week,volume,cardio\n1,100,25\n2,125,30\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"type":"bar","id":"volume-bar","label":"week","values":["volume","cardio"],"colorScheme":"diverging","presentation":"grouped","title":"Volume","output":"charts/volume.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("\"type\": \"bar\"") != std::string::npos);
  CHECK(config_text.find("\"label\": \"week\"") != std::string::npos);
  CHECK(config_text.find("\"column\": \"volume\"") != std::string::npos);
  CHECK(config_text.find("\"column\": \"cardio\"") != std::string::npos);
  CHECK(config_text.find("\"colorScheme\": \"diverging\"") != std::string::npos);
  CHECK(config_text.find("\"presentation\": \"grouped\"") != std::string::npos);
  CHECK(ReadTextFile(dir / "charts" / "volume.svg").find("class=\"bar bar-grouped") != std::string::npos);

  std::filesystem::remove_all(dir);
}
#endif

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint creates multi-value heatmap configs") {
  const auto dir = TempDir("csvzall_view_multi_value_chart_config");
  const auto path = dir / "training.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "date,gym,bike,note\n2026-01-01,1,0,Squat\n2026-01-02,1,1,Brick\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"id":"training-heatmap","date":"date","values":["gym","bike"],"label":"note","start":"2026-01-01","end":"2026-01-07","orientation":"months-vertical","title":"Training","output":"charts/training.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);

  const auto config_text = ReadTextFile(dir / ".csvzall" / "charts.json");
  CHECK(config_text.find("\"values\":") != std::string::npos);
  CHECK(config_text.find("\"column\": \"gym\"") != std::string::npos);
  CHECK(config_text.find("\"column\": \"bike\"") != std::string::npos);
  CHECK(config_text.find("\"orientation\": \"months-vertical\"") != std::string::npos);
  CHECK(ReadTextFile(dir / "charts" / "training.svg").find("gym + bike") != std::string::npos);

  std::filesystem::remove_all(dir);
}
#endif

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint returns CLI validation errors before writing config") {
  const auto dir = TempDir("csvzall_view_chart_cli_validation");
  const auto path = dir / "volume.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "week,volume\n1,100\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"type":"bar","id":"volume-bar","label":"","value":"volume","title":"Volume","output":"charts/volume.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 400);
  CHECK(response->body.find("bar: label column is required") != std::string::npos);
  CHECK_FALSE(std::filesystem::exists(dir / ".csvzall" / "charts.json"));
  CHECK_FALSE(std::filesystem::exists(dir / "charts" / "volume.svg"));

  std::filesystem::remove_all(dir);
}
#endif

#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: Add chart endpoint returns heatmap render diagnostics") {
  const auto dir = TempDir("csvzall_view_chart_config_diagnostics");
  const auto path = dir / "gym.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << "date,content\n2026-01-01,Gym\n";
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto response = client.Post(
      "/api/chart-config/heatmap",
      headers,
      R"({"id":"bad-value","date":"date","value":"content","lookback":"365d","end":"2026-01-01","output":"charts/bad.svg","runOnSave":true})",
      "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 400);
  CHECK(response->body.find("non-numeric heatmap value in column: content") != std::string::npos);
  CHECK(response->body.find("Choose no value/weight column") != std::string::npos);

  std::filesystem::remove_all(dir);
}
#endif

TEST_CASE("view: developer asset directory overrides first-party embedded viewer assets") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_dev_assets.csv");
  const auto asset_dir = WriteTempViewerAssets("csvzall_view_dev_assets");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token", asset_dir.string()}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto viewer = client.Get("/?token=test-token");
  REQUIRE(viewer);
  REQUIRE(viewer->status == 200);
  REQUIRE(viewer->body.find("dev viewer") != std::string::npos);

  const auto viewer_js = client.Get("/assets/viewer.js");
  REQUIRE(viewer_js);
  REQUIRE(viewer_js->status == 200);
  REQUIRE(viewer_js->body.find("csvzallDevViewer") != std::string::npos);

  const auto sql_module = client.Get("/assets/modules/sql.mjs");
  REQUIRE(sql_module);
  REQUIRE(sql_module->status == 200);
  REQUIRE(sql_module->body.find("csvzallDevSqlModule") != std::string::npos);
  REQUIRE(sql_module->get_header_value("Content-Type") == "application/javascript");

  const auto feature_style = client.Get("/assets/modules/features/probe.css");
  REQUIRE(feature_style);
  REQUIRE(feature_style->status == 200);
  REQUIRE(feature_style->body.find("color: green") != std::string::npos);
  REQUIRE(feature_style->get_header_value("Content-Type") == "text/css");
  for (const auto* route : {"/assets/modules/../private.mjs", "/assets/modules/features/../../private.mjs",
       "/assets/modules/%2e%2e/private.mjs", "/assets/modules/features//probe.css"}) {
    const auto rejected = client.Get(route);
    REQUIRE(rejected);
    REQUIRE(rejected->status == 404);
    REQUIRE(rejected->body.find("private fixture contents") == std::string::npos);
  }

  const auto ag_grid_css = client.Get("/assets/ag-grid.css");
  REQUIRE(ag_grid_css);
  REQUIRE(ag_grid_css->status == 200);
  REQUIRE(ag_grid_css->body.find(".ag-") != std::string::npos);

  server.Stop();
  std::filesystem::remove(path);
  std::filesystem::remove_all(asset_dir);
}

TEST_CASE("view: developer asset directory resolves relative to source tree") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_source_relative_dev_assets.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  const auto old_cwd = std::filesystem::current_path();
  std::filesystem::current_path(std::filesystem::temp_directory_path());
  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  const auto start_result = server.Start({0, false, false, "test-token", "src/viewer"});
  std::filesystem::current_path(old_cwd);
  REQUIRE(start_result == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto viewer = client.Get("/?token=test-token");
  REQUIRE(viewer);
  REQUIRE(viewer->status == 200);
  REQUIRE(viewer->body.find("csvzall view") != std::string::npos);

  server.Stop();
  std::filesystem::remove(path);
}

TEST_CASE("view: compatibility materialized mode uses paged backend") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_materialized_alias_server.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);

  httplib::Client client("127.0.0.1", server.bound_port());
  client.set_connection_timeout(2, 0);
  client.set_read_timeout(2, 0);
  client.set_write_timeout(2, 0);
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  REQUIRE(schema->status == 200);
  REQUIRE(schema->body.find(R"("mode":"paged")") != std::string::npos);

  const auto rows = client.Get("/api/rows?offset=0&limit=999999", headers);
  REQUIRE(rows);
  REQUIRE(rows->status == 200);
  REQUIRE(rows->body.find("\"limit\":3") != std::string::npos);
  REQUIRE(rows->body.find("\"rows\":[[\"alice\",\"10\"],[\"bob\",\"20\"],[\"charlie\",\"30\"]]") != std::string::npos);

  server.Stop();
  std::filesystem::remove(path);
}

TEST_CASE("view edit: cell edits persist through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_cell.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto edit = client.Post(
      "/api/edit-cell", headers, R"({"row":1,"column":"value","value":"25"})",
      "application/json");
  REQUIRE(edit);
  REQUIRE(edit->status == 200);
  // SQL includes the edit overlay without saving or mutating the source CSV.
  const auto sql = client.Post(
      "/api/sql-query", headers,
      R"({"sql":"SELECT name, value FROM data WHERE value = 25"})", "application/json");
  REQUIRE(sql);
  REQUIRE(sql->status == 200);
  REQUIRE(sql->body.find("\"rows\":[[\"bob\",\"25\"]]") != std::string::npos);
  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{{"alice", "10"}, {"bob", "20"}});
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{{"alice", "10"}, {"bob", "25"}});
  std::filesystem::remove(path);
}

TEST_CASE("view row serialization preserves embedded NULs and empty text") {
  const auto path = WriteTempCsv("name,detail\nsample,\n", "csvzall_view_text_lengths.csv");
  pipeline::RunOptions options;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(path.string(), options, tests::MakeNullLogger(), stats);
  data.edit_cell(0, "name", std::string("a\0b", 3));

  namespace view = pipeline::commands::view_internal;
  const auto page = view::BuildRowsJson(data, 0, 1, {}, {});
  CHECK(page.find(R"("rows":[["a\u0000b",""]])") != std::string::npos);
  const auto sql = view::BuildSqlQueryResultJson(data, "SELECT hex(name), typeof(detail), length(detail) FROM data");
  CHECK(sql.find(R"("rows":[["610062","text","0"]])") != std::string::npos);
  std::filesystem::remove(path);
}

TEST_CASE("view edit: save follows a source file renamed on disk") {
  const auto dir = TempDir("csvzall_view_edit_renamed_source");
  const auto path = dir / "before.csv";
  const auto renamed = dir / "after.csv";
  {
    std::ofstream output(path, std::ios::binary);
    output << tests::MakeTestCsv({"name", "value"}, {{"alice", "10"}, {"bob", "20"}});
  }

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  std::filesystem::rename(path, renamed);

  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  REQUIRE(schema->status == 200);
  REQUIRE(
      schema->body ==
      R"({"file":"after.csv","columns":["name","value"],"columnIds":["@csvzall:0","@csvzall:1"],"generatedColumns":[false,false],"indexComplete":true,"readOnly":false,"editable":true,"mode":"paged","totalRows":2,"sqlTableName":"data","csvOptions":{"delimiter":",","quote":"\"","hasHeaders":true,"bom":false}})");

  const auto edit = client.Post(
      "/api/edit-cell", headers, R"({"row":1,"column":"value","value":"25"})",
      "application/json");
  REQUIRE(edit);
  REQUIRE(edit->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE_FALSE(std::filesystem::exists(path));
  REQUIRE(ReadAllRows(renamed) == std::vector<std::vector<std::string>>{{"alice", "10"}, {"bob", "25"}});
  std::filesystem::remove_all(dir);
}

TEST_CASE("view edit: row deletion persists through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_delete.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto del = client.Post("/api/delete-row", headers, R"({"row":1})", "application/json");
  REQUIRE(del);
  REQUIRE(del->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{{"alice", "10"}, {"charlie", "30"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: arbitrary row insertion persists through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_insert.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto insert = client.Post(
      "/api/insert-row", headers, R"({"row":1,"values":["bob","20"]})",
      "application/json");
  REQUIRE(insert);
  REQUIRE(insert->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: row swaps persist through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}, {"charlie", "30"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_swap.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto swap = client.Post(
      "/api/swap-rows", headers, R"({"first":1,"second":2})",
      "application/json");
  REQUIRE(swap);
  REQUIRE(swap->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"alice", "10"}, {"charlie", "30"}, {"bob", "20"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: column insertion persists through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_insert_column.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto insert = client.Post(
      "/api/insert-column", headers, R"({"column":1,"name":"note","value":"x"})",
      "application/json");
  REQUIRE(insert);
  REQUIRE(insert->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadHeaders(path) == std::vector<std::string>{"name", "note", "value"});
  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"alice", "x", "10"}, {"bob", "x", "20"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: column deletion persists through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "note", "value"},
      {{"alice", "x", "10"}, {"bob", "y", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_delete_column.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto del = client.Post(
      "/api/delete-column", headers, R"({"column":"note"})", "application/json");
  REQUIRE(del);
  REQUIRE(del->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadHeaders(path) == std::vector<std::string>{"name", "value"});
  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"alice", "10"}, {"bob", "20"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: column rename persists through save") {
  const auto csv = tests::MakeTestCsv(
      {"name", "note", "value"},
      {{"alice", "x", "10"}, {"bob", "y", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_rename_column.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto rename = client.Post(
      "/api/rename-column", headers, R"({"column":"note","name":"status"})",
      "application/json");
  REQUIRE(rename);
  REQUIRE(rename->status == 200);
  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);
  server.Stop();

  REQUIRE(ReadHeaders(path) == std::vector<std::string>{"name", "status", "value"});
  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"alice", "x", "10"}, {"bob", "y", "20"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: save applies column order with pending edits atomically") {
  const auto csv = tests::MakeTestCsv(
      {"name", "note", "value"},
      {{"alice", "x", "10"}, {"bob", "y", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_reorder_column.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto edit = client.Post(
      "/api/edit-cell", headers, R"({"row":1,"column":"note","value":"edited"})",
      "application/json");
  REQUIRE(edit);
  REQUIRE(edit->status == 200);
  const auto save = client.Post(
      "/api/save", headers, R"({"columns":["value","name","note"]})",
      "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 200);

  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  REQUIRE(schema->status == 200);
  REQUIRE(
      schema->body ==
      R"({"file":"csvzall_view_edit_reorder_column.csv","columns":["value","name","note"],"columnIds":["@csvzall:2","@csvzall:0","@csvzall:1"],"generatedColumns":[false,false,false],"indexComplete":true,"readOnly":false,"editable":true,"mode":"paged","totalRows":2,"sqlTableName":"data","csvOptions":{"delimiter":",","quote":"\"","hasHeaders":true,"bom":false}})");

  const auto rows = client.Get("/api/rows?offset=0&limit=2", headers);
  REQUIRE(rows);
  REQUIRE(rows->status == 200);
  REQUIRE(rows->body.find("\"rows\":[[\"10\",\"alice\",\"x\"],[\"20\",\"bob\",\"edited\"]]") !=
          std::string::npos);
  server.Stop();

  REQUIRE(ReadHeaders(path) == std::vector<std::string>{"value", "name", "note"});
  REQUIRE(ReadAllRows(path) == std::vector<std::vector<std::string>>{
      {"10", "alice", "x"}, {"20", "bob", "edited"}});
  std::filesystem::remove(path);
}

TEST_CASE("view edit: reset reloads source from disk and discards unsaved changes") {
  const auto csv = tests::MakeTestCsv(
      {"name", "value"},
      {{"alice", "10"}, {"bob", "20"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_reset.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto edit = client.Post(
      "/api/edit-cell", headers, R"({"row":0,"column":"value","value":"99"})",
      "application/json");
  REQUIRE(edit);
  REQUIRE(edit->status == 200);
  const auto insert_column = client.Post(
      "/api/insert-column", headers, R"({"column":1,"name":"note","value":""})",
      "application/json");
  REQUIRE(insert_column);
  REQUIRE(insert_column->status == 200);

  const auto reset = client.Post("/api/reset", headers, "{}", "application/json");
  REQUIRE(reset);
  REQUIRE(reset->status == 200);

  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  REQUIRE(schema->status == 200);
  REQUIRE(
      schema->body ==
      R"({"file":"csvzall_view_edit_reset.csv","columns":["name","value"],"columnIds":["@csvzall:0","@csvzall:1"],"generatedColumns":[false,false],"indexComplete":true,"readOnly":false,"editable":true,"mode":"paged","totalRows":2,"sqlTableName":"data","csvOptions":{"delimiter":",","quote":"\"","hasHeaders":true,"bom":false}})");

  const auto rows = client.Get("/api/rows?offset=0&limit=2", headers);
  REQUIRE(rows);
  REQUIRE(rows->status == 200);
  REQUIRE(rows->body.find("\"rows\":[[\"alice\",\"10\"],[\"bob\",\"20\"]]") != std::string::npos);

  server.Stop();
  std::filesystem::remove(path);
}

TEST_CASE("view edit: save is token-gated and read-only mode rejects mutations") {
  const auto csv = tests::MakeTestCsv({"name", "value"}, {{"alice", "10"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_auth.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  const auto no_token = client.Post("/api/save", "{}", "application/json");
  REQUIRE(no_token);
  REQUIRE(no_token->status == 403);
  const auto readonly = client.Post(
      "/api/edit-cell", headers, R"({"row":0,"column":"value","value":"11"})",
      "application/json");
  REQUIRE(readonly);
  REQUIRE(readonly->status == 405);

  server.Stop();
  std::filesystem::remove(path);
}

TEST_CASE("view edit: save refuses when source file changed externally") {
  const auto csv = tests::MakeTestCsv({"name", "value"}, {{"alice", "10"}});
  const auto path = WriteTempCsv(csv, "csvzall_view_edit_conflict.csv");

  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_edit = true;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(
      path.string(), options, tests::MakeNullLogger(), stats);

  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};

  {
    std::ofstream external(path, std::ios::app | std::ios::binary);
    external << "external,99\n";
  }

  const auto save = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(save);
  REQUIRE(save->status == 409);
  REQUIRE(save->body.find("changed externally") != std::string::npos);

  server.Stop();
  std::filesystem::remove(path);
}

TEST_CASE("view: startup-json wraps the tokenized localhost URL") {
  const std::string url = "http://127.0.0.1:49152/?token=abc123";

  REQUIRE(pipeline::commands::FormatViewStartupOutput(url, false) == url);
  REQUIRE(pipeline::commands::FormatViewStartupOutput(url, false, true) == url);
  const auto hosted = pipeline::commands::FormatViewStartupOutput(url, true, true);
  CHECK(hosted.find("\"version\":1") != std::string::npos);
  CHECK(hosted.find("\"chartAutomation\":\"host\"") != std::string::npos);
  REQUIRE(
      pipeline::commands::FormatViewStartupOutput(url, true) ==
      R"({"url":"http://127.0.0.1:49152/?token=abc123"})");
}


#ifdef CSVZALL_HAVE_SVGPLOT
TEST_CASE("view: chart previews render current options without saving or overwriting output") {
  const auto dir = TempDir("csvzall_view_chart_preview");
  const auto path = dir / "volume.csv";
  { std::ofstream output(path); output << "week,volume\n1,100\n2,125\n"; }
  { std::ofstream output(dir / "original.svg"); output << "original output"; }
  pipeline::RunOptions options;
  options.input_path = path.string();
  options.view_mode = pipeline::ViewModeSelection::Paged;
  pipeline::RunStats stats;
  auto data = pipeline::commands::CsvViewData::Open(path.string(), options, tests::MakeNullLogger(), stats);
  pipeline::commands::ViewServer server(std::move(data), tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, false, "test-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  httplib::Headers headers{{"X-Session-Token", "test-token"}};
  const std::string body = R"({"type":"bar","id":"preview","label":"week","value":"volume","title":"Unsaved title","output":"original.svg"})";
  const auto denied = client.Post("/api/chart-config/preview", body, "application/json");
  REQUIRE(denied); CHECK(denied->status == 403);
  const auto response = client.Post("/api/chart-config/preview", headers, body, "application/json");
  REQUIRE(response); REQUIRE(response->status == 200);
  CHECK(response->body.find("<svg") != std::string::npos);
  CHECK(response->body.find("Unsaved title") != std::string::npos);
  CHECK_FALSE(std::filesystem::exists(dir / ".csvzall" / "charts.json"));
  CHECK(ReadTextFile(dir / "original.svg") == "original output");
  const auto invalid = client.Post("/api/chart-config/preview", headers,
      R"({"type":"bar","id":"preview","label":"missing","value":"volume","output":"original.svg"})", "application/json");
  REQUIRE(invalid); CHECK(invalid->status == 400);
  CHECK(ReadTextFile(dir / "original.svg") == "original output");
  server.Stop();
  std::filesystem::remove_all(dir);
}
#endif
