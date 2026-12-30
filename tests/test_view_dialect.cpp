#include <catch2/catch_test_macros.hpp>

#include "../src/viewer_core/indexed_csv.hpp"
#include "../src/pipeline/commands/view.hpp"
#include "../vendor/httplib/httplib.h"
#include "common_test_utils.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

namespace {
struct CsvFixture {
  std::filesystem::path path = std::filesystem::temp_directory_path() /
      ("csvzall_dialect_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".csv");
  explicit CsvFixture(const std::string& bytes) { std::ofstream(path, std::ios::binary) << bytes; }
  ~CsvFixture() { std::error_code ec; std::filesystem::remove(path, ec); }
  std::string bytes() const {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  }
  auto open(csv::CSVFormat format = csv::CSVFormat().delimiter({',', '\t', ';', '|', '^'}).header_row(0)) const {
    return csvzall::viewer::CsvViewData::Open(path.string(), format);
  }
};
}

TEST_CASE("view dialect: ordinary saves preserve delimiter, quoting and BOM", "[view-dialect]") {
  for (const char delimiter : {',', '\t', ';', '|'}) {
    for (const char quote : {'"', '\''}) {
      for (const bool bom : {false, true}) {
        const std::string d(1, delimiter), q(1, quote);
        const auto prefix = bom ? std::string("\xEF\xBB\xBF") : std::string();
        CsvFixture file(prefix + "name" + d + "note\r\n" + q + "a" + d + "b" + q + d + q + "two\nlines" + q + "\r\n");
        auto data = file.open(csv::CSVFormat().delimiter(delimiter).quote(quote).header_row(0));
        CHECK(data.delimiter() == d);
        CHECK(data.quote() == q);
        CHECK(data.has_bom() == bom);
        data.save();
        CHECK(file.bytes() == prefix + "name" + d + "note\r\n" + q + "a" + d + "b" + q + d + q + "two\nlines" + q + "\r\n");
        data.edit_cell(0, "note", "one" + q + "quote");
        data.save();
        CHECK(data.read_rows(0, 1).at(0).at(1) == "one" + q + "quote");
        CHECK(file.bytes().find(d + q + "one" + q + q + "quote" + q) != std::string::npos);
        CHECK(data.has_bom() == bom);
      }
    }
  }
}

TEST_CASE("view dialect: toggling headers preserves first row and pending edits", "[view-dialect]") {
  CsvFixture file("name;note\nalice;original\n");
  auto data = file.open();
  data.edit_cell(0, "note", "edited");
  data.set_csv_options(";", "\"", false);
  CHECK(data.headers() == std::vector<std::string>{"A", "B"});
  CHECK(data.read_rows(0, 3) == std::vector<std::vector<std::string>>{{"name", "note"}, {"alice", "edited"}});
  data.set_csv_options(";", "\"", true);
  CHECK(data.headers() == std::vector<std::string>{"name", "note"});
  CHECK(data.read_rows(0, 3) == std::vector<std::vector<std::string>>{{"alice", "edited"}});
  data.set_csv_options(";", "\"", false);
  data.save();
  CHECK(file.bytes() == "name;note\nalice;edited\n");
  CHECK_FALSE(data.has_headers());
  CHECK(data.row_count() == 2);
  data.save();
  CHECK(file.bytes() == "name;note\nalice;edited\n");
}

TEST_CASE("view dialect: headerless edits and structural changes never serialize labels", "[view-dialect]") {
  CsvFixture file("alice|10\nbob|20\n");
  auto data = file.open(csv::CSVFormat().delimiter('|').no_header());
  CHECK(data.headers() == std::vector<std::string>{"A", "B"});
  data.edit_cell(0, "B", "11");
  data.insert_column(0, "", "prefix");
  CHECK(data.headers() == std::vector<std::string>{"A", "B", "C"});
  CHECK(data.read_rows(0, 1).at(0) == std::vector<std::string>{"prefix", "alice", "11"});
  data.delete_column("A");
  CHECK(data.read_rows(0, 1).at(0) == std::vector<std::string>{"alice", "11"});
  CHECK_THROWS(data.rename_column("A", "name"));
  data.save({"B", "A"});
  CHECK(file.bytes() == "11|alice\n20|bob\n");
  CHECK(data.headers() == std::vector<std::string>{"A", "B"});
}

TEST_CASE("view dialect: conversion preserves values and subsequent saves use selected dialect", "[view-dialect]") {
  CsvFixture file("\xEF\xBB\xBFname;note\r\na;\"x,y\"\r\n");
  auto data = file.open();
  data.set_csv_options(",", "'", true);
  CHECK(file.bytes() == "\xEF\xBB\xBFname;note\r\na;\"x,y\"\r\n");
  data.save();
  CHECK(file.bytes() == "\xEF\xBB\xBFname,note\r\na,'x,y'\r\n");
  data.edit_cell(0, "name", "b,c");
  data.save();
  CHECK(file.bytes() == "\xEF\xBB\xBFname,note\r\n'b,c','x,y'\r\n");
  data.set_csv_options("|", "\"", false);
  data.reset();
  CHECK(data.delimiter() == ",");
  CHECK(data.quote() == "'");
  CHECK(data.has_headers());
}

TEST_CASE("view save: projection retains multiple escaped fields from one row", "[view-dialect]") {
  CsvFixture file("id,first,second\nrow,\"one \"\"quoted\"\"\",\"two \"\"quoted\"\"\"\n");
  auto data = file.open();
  data.set_csv_options(";", "\"", true);
  const auto ids = data.column_ids();
  data.save({ids.at(2), ids.at(0), ids.at(1)});
  CHECK(file.bytes() == "second;id;first\n\"two \"\"quoted\"\"\";row;\"one \"\"quoted\"\"\"\n");
  CHECK(data.read_rows(0, 1) == std::vector<std::vector<std::string>>{{"two \"quoted\"", "row", "one \"quoted\""}});
}

TEST_CASE("view dialect: single rows, empty cells and empty sources", "[view-dialect]") {
  for (const bool bom : {false, true}) {
    const auto prefix = bom ? std::string("\xEF\xBB\xBF") : std::string();
    CsvFixture file(prefix + "only\n");
    auto data = file.open();
    CHECK(data.row_count() == 0);
    data.set_csv_options(",", "\"", false);
    CHECK(data.read_rows(0, 1).at(0).at(0) == "only");
    data.edit_cell(0, "A", "");
    data.save();
    CHECK(file.bytes() == prefix + "\"\"\n");
    CHECK(data.row_count() == 1);
    data.delete_row(0);
    data.save();
    CHECK(file.bytes() == prefix);
    CHECK(data.row_count() == 0);
    data.insert_row(0, {"again"});
    data.save();
    CHECK(file.bytes() == prefix + "again\n");
  }
  CsvFixture empty("");
  CHECK_THROWS(empty.open());
}

TEST_CASE("view dialect: apostrophe-wrapped CSV text stays literal without structural quote evidence", "[view-dialect]") {
  for (const auto& value : {"'hello'", "'semi;colon'", "'pipe|value'", "'it''s'", "O'Brien"}) {
    const auto original = std::string("name,note\na,") + value + "\n";
    CsvFixture file(original);
    auto data = file.open();
    CHECK(data.quote() == "\"");
    CHECK(data.read_rows(0, 1).at(0).at(1) == value);
    data.save();
    CHECK(file.bytes() == original);
  }
}

TEST_CASE("view dialect: explicit input characters recover ambiguous conversions without writing", "[view-dialect]") {
  for (const auto& quote : {std::string("'"), std::string("~")}) {
    CsvFixture file("name,note\na,O'Brien~literal\n");
    auto data = file.open();
    data.set_csv_options(",", quote, true);
    CHECK_THROWS(data.read_csv_options(",", quote, true));
    data.save();
    const auto converted = file.bytes();
    auto reopened = file.open();
    reopened.read_csv_options(",", quote, true);
    CHECK(reopened.read_rows(0, 1).at(0).at(1) == "O'Brien~literal");
    CHECK(file.bytes() == converted);
    CHECK_THROWS(reopened.read_csv_options(",", ",", true));
    CHECK(reopened.quote() == quote);
    reopened.edit_cell(0, "name", "changed");
    CHECK_THROWS(reopened.read_csv_options(";", "\"", false));
    CHECK(reopened.read_rows(0, 1).at(0).at(0) == "changed");
    reopened.reset();
    reopened.read_csv_options(",", quote, false);
    CHECK(reopened.headers() == std::vector<std::string>{"A", "B"});
    CHECK(reopened.row_count() == 2);
    reopened.save();
    CHECK(file.bytes() == converted);
  }
}

TEST_CASE("view dialect: synthetic labels beyond Z and failed options are safe", "[view-dialect]") {
  CsvFixture file("first,second\na,b\n");
  auto data = file.open();
  data.set_csv_options(",", "\"", false);
  for (int i = 0; i < 26; ++i) data.insert_column(data.headers().size(), "", "");
  CHECK(data.headers().at(25) == "Z");
  CHECK(data.headers().at(26) == "AA");
  CHECK(data.headers().at(27) == "AB");
  CHECK_THROWS(data.set_csv_options(";", ";", true));
  CHECK(data.delimiter() == ",");
  CHECK_FALSE(data.has_headers());
  CHECK(data.row_count() == 2);
  CHECK_THROWS(data.set_csv_options(";", ";", false));
  data.set_csv_options(";", "", false);
  data.edit_cell(0, "A", "contains;delimiter");
  const auto original = file.bytes();
  CHECK_THROWS(data.save());
  CHECK(file.bytes() == original);
}

TEST_CASE("view dialect: native options endpoint validates authentication and preserves state", "[view-dialect]") {
  CsvFixture file("\xEF\xBB\xBFname;note\nalice;'two;values'\n");
  csvzall::pipeline::RunOptions options;
  csvzall::pipeline::RunStats stats;
  auto data = csvzall::pipeline::commands::CsvViewData::Open(
      file.path.string(), options, csvzall::tests::MakeNullLogger(), stats);
  csvzall::pipeline::commands::ViewServer server(std::move(data), csvzall::tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "dialect-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  const httplib::Headers headers{{"X-Session-Token", "dialect-token"}};
  const auto schema = client.Get("/api/schema", headers);
  REQUIRE(schema);
  CHECK(schema->body.find(R"("csvOptions":{"delimiter":";","quote":"'","hasHeaders":true,"bom":true})") != std::string::npos);
  const auto unauthorized = client.Post("/api/csv-options", "{}", "application/json");
  REQUIRE(unauthorized);
  CHECK(unauthorized->status == 403);
  auto response = client.Post("/api/csv-options", headers,
      R"({"delimiter":",","quote":"\"","hasHeaders":false})", "application/json");
  REQUIRE(response);
  CHECK(response->status == 200);
  response = client.Get("/api/rows?offset=0&limit=2", headers);
  REQUIRE(response);
  CHECK(response->body.find(R"("rows":[["name","note"],["alice","two;values"]])") != std::string::npos);
  response = client.Post("/api/csv-options", headers,
      R"({"delimiter":",","quote":",","hasHeaders":true})", "application/json");
  REQUIRE(response);
  CHECK(response->status == 400);
  response = client.Post("/api/save", headers, "{}", "application/json");
  REQUIRE(response);
  CHECK(response->status == 200);
  CHECK(file.bytes() == "\xEF\xBB\xBFname,note\nalice,two;values\n");
  const auto saved_bytes = file.bytes();
  response = client.Post("/api/read-csv-options", headers,
      R"({"delimiter":",","quote":"\"","hasHeaders":true})", "application/json");
  REQUIRE(response);
  CHECK(response->status == 200);
  CHECK(file.bytes() == saved_bytes);
  response = client.Post("/api/edit-cell", headers,
      R"({"row":0,"column":"name","value":"edited"})", "application/json");
  REQUIRE(response);
  CHECK(response->status == 200);
  response = client.Post("/api/read-csv-options", headers,
      R"({"delimiter":",","quote":"\"","hasHeaders":false})", "application/json");
  REQUIRE(response);
  CHECK(response->status == 400);
  CHECK(file.bytes() == saved_bytes);
  server.Stop();
  CHECK(server.Wait() == 0);

  csvzall::pipeline::commands::ViewServer readonly(csvzall::pipeline::commands::CsvViewData::Open(
      file.path.string(), options, csvzall::tests::MakeNullLogger(), stats), csvzall::tests::MakeNullLogger());
  REQUIRE(readonly.Start({0, false, false, "dialect-token"}) == 0);
  httplib::Client readonly_client("127.0.0.1", readonly.bound_port());
  const auto denied = readonly_client.Post("/api/csv-options", headers, "{}", "application/json");
  REQUIRE(denied);
  CHECK(denied->status == 405);
  const auto reread_denied = readonly_client.Post("/api/read-csv-options", headers, "{}", "application/json");
  REQUIRE(reread_denied);
  CHECK(reread_denied->status == 405);
  readonly.Stop();
  CHECK(readonly.Wait() == 0);
}


TEST_CASE("view dialect: generated columns preserve the header and ragged widths", "[view-dialect]") {
  for (const char separator : {',', '\t'}) {
    const std::string d(1, separator);
    CsvFixture file("a" + d + "\n1" + d + "2\n3" + d + "4" + d + "EXTRA\n5" + d + "6\n7\n");
    auto data = file.open(csv::CSVFormat().delimiter(separator).header_row(0));
    CHECK(data.has_headers());
    CHECK(data.headers() == std::vector<std::string>{"a", "", "Column 3"});
    CHECK(data.generated_columns() == std::vector<bool>{false, false, true});
    CHECK(data.row_count() == 4);
    const std::vector<std::vector<std::string>> expected{
        {"1", "2", ""}, {"3", "4", "EXTRA"}, {"5", "6", ""}, {"7", "", ""}};
    CHECK(data.read_rows(0, 100) == expected);
    const auto original_ids = data.column_ids();
    data.set_csv_options(d, "\"", false);
    data.set_csv_options(d, "\"", true);
    CHECK(data.headers() == std::vector<std::string>{"a", "", "Column 3"});
    CHECK(data.generated_columns() == std::vector<bool>{false, false, true});
    CHECK(data.column_ids() == original_ids);
    for (std::size_t index = 0; index < expected.size(); ++index) {
      CHECK(data.read_rows(index, 1).at(0) == expected[index]);
    }
    const auto extra_id = data.column_ids().at(2);
    data.edit_cell(1, extra_id, "kept");
    data.save();
    CHECK(file.bytes() == "a" + d + "\n1" + d + "2\n3" + d + "4" + d + "kept\n5" + d + "6\n7\n");
    CHECK(data.column_ids().at(2) == extra_id);
    data.rename_column(extra_id, "extra");
    data.save();
    CHECK(file.bytes() == "a" + d + d + "extra\n1" + d + "2\n3" + d + "4" + d + "kept\n5" + d + "6\n7\n");
    CHECK(data.generated_columns() == std::vector<bool>{false, false, false});
    CHECK(data.column_ids().at(2) == extra_id);
  }
}

TEST_CASE("view dialect: shorter records retain headers and page without skipping", "[view-dialect]") {
  CsvFixture file("a,b,c\n1,2,3\n4\n5,6\n7,8,9\n");
  auto data = file.open();
  CHECK(data.has_headers());
  CHECK(data.headers_disabled_reason().empty());
  const std::vector<std::vector<std::string>> expected{{"1", "2", "3"}, {"4", "", ""},
      {"5", "6", ""}, {"7", "8", "9"}};
  CHECK(data.row_count() == expected.size());
  CHECK(data.read_rows(0, 100) == expected);
  for (std::size_t index = 0; index < expected.size(); ++index) CHECK(data.read_rows(index, 1).at(0) == expected[index]);
  data.save();
  CHECK(data.read_rows(0, 100) == expected);
}

TEST_CASE("view dialect: explicit input parsing can change the header shape", "[view-dialect]") {
  CsvFixture file("a;b,c\n1;2,3,extra\n");
  auto data = file.open(csv::CSVFormat().delimiter(',').header_row(0));
  REQUIRE(data.generated_columns() == std::vector<bool>{false, false, true});
  const auto original = file.bytes();
  data.read_csv_options(";", "\"", true);
  CHECK(data.has_headers());
  CHECK(data.generated_columns() == std::vector<bool>{false, false});
  CHECK(file.bytes() == original);
  CHECK(data.read_rows(0, 1).at(0) == std::vector<std::string>{"1", "2,3,extra"});
}

TEST_CASE("view: index continuation widens a native page without shifting its rows", "[view-dialect]") {
  std::string bytes = "a,b\n";
  for (int i = 0; i < 5100; ++i) bytes += std::to_string(i) + ",v\n";
  bytes += "5100,late,EXTRA\n";
  CsvFixture file(bytes);
  csvzall::pipeline::RunOptions options;
  csvzall::pipeline::RunStats stats;
  auto data = csvzall::pipeline::commands::CsvViewData::Open(
      file.path.string(), options, csvzall::tests::MakeNullLogger(), stats);
  CHECK_FALSE(data.index_complete());
  CHECK(data.row_count() == 500);
  const auto first_id = data.column_ids().front();
  csvzall::pipeline::commands::ViewServer server(std::move(data), csvzall::tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "ragged-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  const httplib::Headers headers{{"X-Session-Token", "ragged-token"}};
  auto response = client.Get("/api/rows?offset=0&limit=1", headers);
  REQUIRE(response);
  CHECK(response->body.find(R"("indexComplete":false)") != std::string::npos);
  CHECK(response->body.find(R"("totalRows":500)") != std::string::npos);
  CHECK(response->body.find(R"("rows":[["0","v"]])") != std::string::npos);

  response = client.Post("/api/index", "{}", "application/json");
  REQUIRE(response);
  CHECK(response->status == 403);
  response = client.Post("/api/index", headers, "{}", "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);
  CHECK(response->body.find(R"("indexComplete":false)") != std::string::npos);
  CHECK(response->body.find(R"("totalRows":4596)") != std::string::npos);
  CHECK(response->body.find(R"("columns":["a","b"])") != std::string::npos);

  const auto renamed = file.path.parent_path() / (file.path.stem().string() + "_renamed.csv");
  std::filesystem::rename(file.path, renamed);
  file.path = renamed;
  response = client.Post("/api/index", headers, "{}", "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);
  CHECK(response->body.find(R"("indexComplete":true)") != std::string::npos);
  CHECK(response->body.find(R"("totalRows":5101)") != std::string::npos);
  CHECK(response->body.find(R"("generatedColumns":[false,false,true])") != std::string::npos);
  CHECK(response->body.find(first_id) != std::string::npos);
  response = client.Get("/api/rows?offset=5100&limit=1", headers);
  REQUIRE(response);
  CHECK(response->body.find(R"("rows":[["5100","late","EXTRA"]])") != std::string::npos);
  server.Stop();
  CHECK(server.Wait() == 0);
}

TEST_CASE("view: append at EOF is distinct from inserting at the indexed bound", "[view-dialect]") {
  std::string bytes = "a,b\n";
  for (int i = 0; i < 510; ++i) bytes += std::to_string(i) + ",v\n";
  bytes += "510,late,EXTRA\n";
  CsvFixture file(bytes);
  auto data = file.open();
  REQUIRE_FALSE(data.index_complete());
  data.insert_row(data.row_count(), {"prefix", "row"});
  CHECK_FALSE(data.index_complete());
  data.append_row({"last", "row"});
  CHECK(data.index_complete());
  CHECK(data.read_rows(500, 2) ==
        std::vector<std::vector<std::string>>{{"prefix", "row", ""}, {"500", "v", ""}});
  CHECK(data.read_rows(511, 2) ==
        std::vector<std::vector<std::string>>{{"510", "late", "EXTRA"}, {"last", "row", ""}});
  data.save();
  CHECK(file.bytes().ends_with("510,late,EXTRA\nlast,row\n"));
}

TEST_CASE("view save: a missing header moved left becomes an explicit blank", "[view-dialect]") {
  CsvFixture file("a,b\r\n1,2,wide\r\n3\r\n");
  auto data = file.open();
  const auto ids = data.column_ids();
  data.save({ids.at(2), ids.at(0), ids.at(1)});
  const auto projected = ",a,b\r\nwide,1,2\r\n,3\r\n";
  CHECK(file.bytes() == projected);
  CHECK(data.headers() == std::vector<std::string>{"", "a", "b"});
  CHECK(data.column_ids() == std::vector<std::string>{ids.at(2), ids.at(0), ids.at(1)});
  CHECK(data.generated_columns() == std::vector<bool>{false, false, false});
  data.save();
  CHECK(file.bytes() == projected);
}

TEST_CASE("view save: removing draft columns avoids widening previously short rows", "[view-dialect]") {
  const std::string bytes = "a,b\n1\n";
  CsvFixture file(bytes);
  auto data = file.open(csv::CSVFormat().delimiter(',').header_row(0));
  data.insert_column(1, "left", "default left");
  data.insert_column(3, "right", "default right");
  CHECK(data.edit_cell(0, "right", ""));
  CHECK(data.read_rows(0, 1).at(0) == std::vector<std::string>{"1", "default left", "", ""});
  data.delete_column("right");
  data.delete_column("left");
  data.save();
  CHECK(file.bytes() == bytes);
}

TEST_CASE("view save: a byte-order mark in a first field remains data", "[view-dialect]") {
  const std::string first_value = "\xEF\xBB\xBF" "literal";
  CsvFixture file("ordinary,x\n" + first_value + ",y\n");
  auto data = file.open(csv::CSVFormat().delimiter(',').no_header());
  REQUIRE_FALSE(data.has_bom());
  data.swap_rows(0, 1);
  data.set_csv_options(";", "\"", false);
  data.save();
  CHECK(file.bytes() == "\"" + first_value + "\";y\nordinary;x\n");
  CHECK_FALSE(data.has_bom());
  CHECK(data.read_rows(0, 1).at(0).at(0) == first_value);
}

TEST_CASE("view row visitors preserve order and position across pages", "[view-dialect]") {
  std::string bytes = "id,score\n";
  for (int i = 0; i < 503; ++i) bytes += "record," + std::to_string(i) + "\n";
  CsvFixture file(bytes);
  auto data = file.open();
  const auto score = data.column_ids().at(1);
  data.finish_index();
  data.edit_cell(502, score, "-80");
  data.append_row({"new", "1000"});

  std::vector<std::pair<std::uint64_t, std::string>> seen;
  const auto collect = [&](auto row_id, std::span<const std::string_view> cells) {
    seen.emplace_back(row_id, cells[1]);
  };
  CHECK(data.visit_rows(0, 999, collect) == 504);
  CHECK(seen.front() == std::pair<std::uint64_t, std::string>{0, "0"});
  CHECK(seen.at(502) == std::pair<std::uint64_t, std::string>{502, "-80"});

  seen.clear();
  CHECK(data.visit_sorted_rows(0, 999, score, true, collect) == 504);
  CHECK(seen.front() == std::pair<std::uint64_t, std::string>{502, "-80"});
  CHECK(seen.at(502) == std::pair<std::uint64_t, std::string>{0, "0"});
  CHECK(seen.back() == std::pair<std::uint64_t, std::string>{503, "1000"});
}

TEST_CASE("view: SQL and edit IDs distinguish duplicate and unnamed columns", "[view-dialect]") {
  CsvFixture file("@csvzall:1,duplicate,duplicate,\n1,2,3,4,5\n");
  csvzall::pipeline::RunOptions options;
  csvzall::pipeline::RunStats stats;
  auto data = csvzall::pipeline::commands::CsvViewData::Open(
      file.path.string(), options, csvzall::tests::MakeNullLogger(), stats);
  REQUIRE(data.column_ids().size() == 5);
  const auto ids = data.column_ids();
  CHECK(ids.at(1) != "@csvzall:1");
  CHECK(data.edit_cell(0, "@csvzall:1", "first"));
  CHECK(data.edit_cell(0, ids.at(2), "third"));
  CHECK(data.row_changes(0).column_ids == std::vector<std::string>{ids.at(0), ids.at(2)});
  csvzall::pipeline::commands::ViewServer server(std::move(data), csvzall::tests::MakeNullLogger());
  REQUIRE(server.Start({0, false, true, "schema-id-token"}) == 0);
  httplib::Client client("127.0.0.1", server.bound_port());
  const httplib::Headers headers{{"X-Session-Token", "schema-id-token"}};
  const auto response = client.Post("/api/sql-query", headers, "{}", "application/json");
  REQUIRE(response);
  REQUIRE(response->status == 200);
  CHECK(response->body.find(R"("columns":["@csvzall:1","duplicate","column_3","column_4","Column 5"])") !=
        std::string::npos);
  CHECK(response->body.find(R"("rows":[["first","2","third","4","5"]])") != std::string::npos);
  server.Stop();
  CHECK(server.Wait() == 0);
}

TEST_CASE("view dialect: sparse ragged samples do not collapse to an absent delimiter", "[view-dialect]") {
  for (const char separator : {',', '\t'}) {
    const std::string d(1, separator);
    CsvFixture file("cargo" + d + "destination\nGlitter" + d + "Moon\nThunder" + d + "Cloud" + d + "EXTRA\nSpoon\n");
    auto data = file.open();
    CHECK(data.delimiter() == d);
    CHECK(data.has_headers());
    CHECK(data.row_count() == 3);
    CHECK(data.read_rows(1, 1).at(0) == std::vector<std::string>{"Thunder", "Cloud", "EXTRA"});
  }
  CsvFixture single("name; literal punctuation\nplain value\nanother value\n");
  auto data = single.open();
  CHECK(data.headers().size() == 1);
  CHECK(data.read_rows(0, 1).at(0) == std::vector<std::string>{"plain value"});
}

TEST_CASE("view dialect: later records preserve an inferred delimiter despite punctuation in the first row", "[view-dialect]") {
  for (const char separator : {'\t', ';'}) {
    const std::string d(1, separator);
    CsvFixture file("name, role\nAlice, admin" + d + "London\nBob" + d + "Paris\nCarol" + d + "Rome\nDan" + d + "Berlin\n");
    auto data = file.open();
    CHECK(data.delimiter() == d);
    CHECK(data.has_headers());
    CHECK(data.generated_columns() == std::vector<bool>{false, true});
    const std::vector<std::vector<std::string>> expected{
        {"Alice, admin", "London"}, {"Bob", "Paris"}, {"Carol", "Rome"}, {"Dan", "Berlin"}};
    CHECK(data.read_rows(0, 100) == expected);
    data.save();
    CHECK(file.bytes() == "name, role\nAlice, admin" + d + "London\nBob" + d + "Paris\nCarol" + d + "Rome\nDan" + d + "Berlin\n");
    CHECK(data.read_rows(0, 100) == expected);
  }
}

TEST_CASE("view save preparation and failed reset preserve the current draft", "[view-dialect]") {
  CsvFixture file("id,note\r\n1,original\r\n2,\"007\"");
  auto data = file.open();
  CHECK(data.edit_cell(0, "note", "first draft"));

  const auto original_path = file.path.parent_path() / (file.path.stem().string() + "_original.csv");
  std::filesystem::rename(file.path, original_path);
  { std::ofstream empty(file.path, std::ios::binary); }
  CHECK_THROWS(data.reset());
  std::filesystem::remove(file.path);
  std::filesystem::rename(original_path, file.path);
  CHECK(data.read_rows(0, 1).at(0).at(1) == "first draft");
  CHECK(data.row_changes(0).columns == std::vector<std::string>{"note"});

  const auto staged = file.path.parent_path() / (file.path.stem().string() + "_staged.csv");
  data.write_save_file(staged.string());
  CHECK(data.edit_cell(0, "note", "latest draft"));
  CHECK_THROWS(data.commit_save_file(staged.string()));
  std::filesystem::remove(staged);
  data.save();
  CHECK(file.bytes() == "id,note\r\n1,latest draft\r\n2,\"007\"");
  CHECK(data.row_changes(0).column_ids.empty());
  CHECK(data.read_rows(1, 1).at(0).at(1) == "007");
}

TEST_CASE("view dialect: blank records cannot shift page offsets", "[view-dialect]") {
  CsvFixture file("a,b\n1,2\n\n3,4\n");
  auto data = file.open(csv::CSVFormat().delimiter(',').header_row(0));
  const std::vector<std::vector<std::string>> expected{{"1", "2"}, {"", ""}, {"3", "4"}};
  CHECK(data.row_count() == expected.size());
  CHECK(data.read_rows(0, 100) == expected);
  for (std::size_t index = 0; index < expected.size(); ++index) CHECK(data.read_rows(index, 1).at(0) == expected[index]);
}

TEST_CASE("view drafts follow logical rows and stable column IDs until publication", "[view-dialect]") {
  CsvFixture file("id,score\r\na,10\r\nb,20\r\nc,30\r\n");
  auto data = file.open();
  const auto score = data.column_ids().at(1);
  REQUIRE(data.edit_cell(1, score, "99"));
  data.insert_row(0, {"draft", "100"});
  data.insert_row(1, {"drop", "0"});
  data.swap_rows(0, 3);
  data.delete_row(1);
  CHECK(data.row_changes(2).inserted);
  CHECK(data.row_changes(0).column_ids == std::vector<std::string>{score});
  data.insert_column(1, "review", "pending");
  const auto review = data.column_ids().at(1);
  data.rename_column(score, "points");
  CHECK(data.row_changes(0).columns == std::vector<std::string>{"points"});
  CHECK(data.edit_cell(0, review, "done"));
  CHECK_FALSE(data.edit_cell(0, review, "pending"));
  CHECK(data.row_changes(0).column_ids == std::vector<std::string>{score});
  const auto sorted = data.read_sorted_rows(0, 4, score, true);
  CHECK(sorted.row_ids == std::vector<std::uint64_t>{3, 0, 1, 2});
  CHECK(sorted.rows.at(1) == std::vector<std::string>{"b", "pending", "99"});
  data.save();
  CHECK(file.bytes() == "id,review,points\r\nb,pending,99\r\na,pending,10\r\ndraft,pending,100\r\nc,pending,30\r\n");
  CHECK_FALSE(data.row_changes(2).inserted);
  CHECK(data.row_changes(0).columns.empty());
  CHECK(data.read_sorted_rows(0, 1, score, true).row_ids.front() == 2);
}

TEST_CASE("view conversions preserve record separators and short generated headers", "[view-dialect]") {
  SECTION("retained columns do not leak internal IDs after deleting the widest row") {
    CsvFixture file("a,b\n1,2,3\n");
    auto data = file.open(csv::CSVFormat().delimiter(',').header_row(0));
    data.delete_row(0);
    data.save();
    CHECK(file.bytes() == "a,b\n");
    data.insert_row(0, {"4", "5", "6"});
    data.save();
    CHECK(file.bytes() == "a,b\n4,5,6\n");
  }
  SECTION("headerless multiline data uses the first logical record separator") {
    CsvFixture file("\"a\nb\",c\r\nd,e\r\n");
    auto data = file.open(csv::CSVFormat().delimiter(',').no_header());
    data.set_csv_options(";", "\"", false);
    data.save();
    CHECK(file.bytes() == "\"a\nb\";c\r\nd;e\r\n");
  }
  SECTION("demoting a short header must not materialize missing cells") {
    CsvFixture file("a,b\r\n1,2,3\r\n");
    auto data = file.open(csv::CSVFormat().delimiter(',').header_row(0));
    data.set_csv_options(",", "\"", false);
    data.save();
    CHECK(file.bytes() == "a,b\r\n1,2,3\r\n");
  }
}
