#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <sqlite3.h>

#include "pipeline/commands/view/history_preview.hpp"
#include "viewer_core/indexed_csv.hpp"
#include "viewer_core/local_history.hpp"
using namespace csvzall::viewer;
using namespace csvzall::viewer::local;
namespace {
void select_store(const std::string& path) {
#ifdef _WIN32
  _putenv_s("CSVZALL_HISTORY_DIR", path.c_str());
#else
  if (path.empty()) unsetenv("CSVZALL_HISTORY_DIR");
  else setenv("CSVZALL_HISTORY_DIR", path.c_str(), 1);
#endif
}
struct Reset {
  std::string old = std::getenv("CSVZALL_HISTORY_DIR") ? std::getenv("CSVZALL_HISTORY_DIR") : "";
  ~Reset() { select_store(old); }
};
}  // namespace
TEST_CASE("File History uses the bundled SQLite runtime", "[history]") {
  REQUIRE(sqlite3_libversion_number() == SQLITE_VERSION_NUMBER);
  CAPTURE(sqlite3_libversion());
  REQUIRE(sqlite3_threadsafe() != 0);
}

TEST_CASE("Real CSV save records exact bytes and fails closed", "[history]") {
  Reset reset;
  auto dir = fs::temp_directory_path() /
             ("csv-history-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  auto file = dir / "weights.csv";
  select_store((dir / "desktop").string());
  const Bytes a =
      "\xef\xbb\xbf"
      "lift,weight\r\n\"squat,\r\nlow\",185";
  std::ofstream(file, std::ios::binary) << a;
  {
    auto data = CsvIndexedFile::Open(file.string(), csv::CSVFormat());
    data.edit_cell(0, data.column_ids()[1], "1850");
    select_store(file.string());
    REQUIRE_THROWS(data.save({}));
    REQUIRE(read(file).bytes == a);
    select_store((dir / "desktop").string());
    data.save({});
  }
  auto b = read(file).bytes;
  REQUIRE(b.find("1850") != Bytes::npos);
  {
    auto s = connect(file);
    auto doc = *wait(open_file(s, file, {zstd()})).document;
    auto items = wait(doc.list());
    REQUIRE(items.size() == 2);
    REQUIRE(wait(doc.restore(items[0].id)) == a);
    REQUIRE(wait(doc.restore(items[1].id)) == b);
    REQUIRE(items[1].info.origin == Origin::local);
  }
  {
    auto data = CsvIndexedFile::Open(file.string(), csv::CSVFormat());
    data.edit_cell(0, data.column_ids()[1], "185");
    std::ofstream(file, std::ios::binary) << "external,change\n";
    REQUIRE_THROWS(data.save({}));
    REQUIRE(read(file).bytes == "external,change\n");
  }
  fs::remove_all(dir);
}
TEST_CASE("Independent stores observe disk without interpreting timestamps",
          "[history]") {
  Reset reset;
  auto dir = fs::temp_directory_path() /
             ("sync-history-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  auto file = dir / "weights.csv";
  auto desktop = (dir / "desktop").string(), mobile = (dir / "mobile").string();
  Bytes a = "weight\r\n185", b = "weight\r\n1850", c("bad\0\xff", 5);
  std::ofstream(file, std::ios::binary) << a;
  auto time = fs::last_write_time(file);
  for (auto& path : {desktop, mobile}) {
    select_store(path);
    auto s = connect(file);
    REQUIRE(capture(s, read(file)).document);
  }
  select_store(desktop);
  auto tmp = dir / "stage";
  REQUIRE(wait(bind_file(file).save(b)).saved);
  std::ofstream(tmp, std::ios::binary) << c;
  fs::last_write_time(tmp, time - std::chrono::hours(2));
  fs::rename(tmp, file);
  for (auto& path : {mobile, desktop}) {
    select_store(path);
    auto s = connect(file);
    capture(s, read(file));
    auto doc = *capture(s, read(file)).document;
    auto items = wait(doc.list());
    REQUIRE(items.size() == (path == mobile ? 2 : 3));
    REQUIRE(items.back().info.origin == Origin::external);
    REQUIRE(wait(doc.restore(items.back().id)) == c);
    REQUIRE(wait(doc.restore(items.front().id)) == a);
  }
  Id external;
  DocumentId key;
  {
    auto s = connect(file);
    auto doc = *capture(s, read(file)).document;
    key = doc.id();
    auto list = wait(doc.list());
    external = list.back().id;
    REQUIRE(wait(bind_file(file).restore(list[1].id, true)).saved);
    REQUIRE(read(file).bytes == b);
  }
  fs::remove(file);
  {
    Document doc(connect(file), key, zstd());
    REQUIRE(wait(doc.list()).back().info.origin == Origin::restore);
    REQUIRE(wait(doc.restore(external)) == c);
    REQUIRE_FALSE(fs::exists(file));
  }
  fs::remove_all(dir);
}

TEST_CASE("File History separates copies and refuses an ambiguous move", "[history]") {
  Reset reset;
  auto dir = fs::temp_directory_path() /
             ("history-links-" + std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  select_store((dir / "store").string());
  auto source = dir / "source.csv", moved = dir / "renamed.csv";
  auto copy = dir / "copy.csv", other = dir / "other.csv";
  const Bytes bytes = "weight\r\n185";
  std::ofstream(source, std::ios::binary) << bytes;
  auto key = bind_file(source).id();
  REQUIRE(wait(bind_file(source).list()).empty());
  wait(bind_file(source).capture());
  fs::rename(source, moved);
  REQUIRE(bind_file(moved).id() == key);
  fs::copy_file(moved, copy);
  REQUIRE(bind_file(copy).id() != key);
  wait(bind_file(copy).capture());
  fs::rename(moved, other);
  fs::remove(copy);
  REQUIRE_THROWS(bind_file(other));
  REQUIRE(read(other).bytes == bytes);
  REQUIRE(wait(histories(connect(other))).size() == 2);
  fs::remove_all(dir);
}

TEST_CASE("File History no-op clears dirty state and stale bytes refuse edits", "[history]") {
  Reset reset;
  auto dir = fs::temp_directory_path() /
             ("history-retry-" + std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  auto file = dir / "current.csv";
  std::ofstream(file, std::ios::binary) << "weight\r\n185";
  select_store((dir / "store").string());
  {
    auto data = CsvIndexedFile::Open(file.string(), csv::CSVFormat());
    data.edit_cell(0, data.column_ids()[0], "1850");
    data.save({});
    auto before = wait(bind_file(file).list()).size();
    data.edit_cell(0, data.column_ids()[0], "1860");
    data.edit_cell(0, data.column_ids()[0], "1850");
    data.save({});
    REQUIRE_FALSE(data.modified());
    REQUIRE(wait(bind_file(file).list()).size() == before);
    data.edit_cell(0, data.column_ids()[0], "100");
    auto time = fs::last_write_time(file);
    auto disk = read(file).bytes;
    disk.replace(disk.find("1850"), 4, "2000");
    std::ofstream(file, std::ios::binary) << disk;
    fs::last_write_time(file, time);
    REQUIRE_THROWS(data.save({}));
    REQUIRE(data.modified());
    REQUIRE(read(file).bytes == disk);
  }
  fs::remove_all(dir);
}

TEST_CASE("Per-parent history shares a catalog only within that directory", "[history]") {
  Reset reset;
  select_store("auto");
  auto root = fs::temp_directory_path() / ("csv-catalog-" + std::to_string(
      std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(root / "second");
  for (auto p : {root / "a.csv", root / "b.csv", root / "second" / "a.csv"}) {
    std::ofstream(p, std::ios::binary) << "weight\r\n185";
    auto data = CsvIndexedFile::Open(p.string(), csv::CSVFormat());
    data.edit_cell(0, data.column_ids()[0], "1850");
    data.save({});
    REQUIRE(fs::exists(p.parent_path() / ".history" / "history.db"));
    auto reopened = bind_file(p);
    auto rows = wait(reopened.list());
    REQUIRE(rows.size() == 2);
    REQUIRE(wait(reopened.restore(rows.front().id)) == "weight\r\n185");
    REQUIRE(wait(reopened.restore(rows.front().id, true)).saved);
    REQUIRE(read(p).bytes == "weight\r\n185");
  }
  REQUIRE(wait(histories(connect(root / "a.csv"))).size() == 2);
  REQUIRE(wait(histories(connect(root / "second" / "a.csv"))).size() == 1);
  fs::remove_all(root);
}

TEST_CASE("History pages use parsed offsets and isolate duplicate revision IDs", "[history]") {
  namespace preview = csvzall::pipeline::commands::view_internal;
  preview::Preview pages;
  httplib::Request request;
  request.is_connection_closed = []{ return false; };
  auto source = [](std::string name, Bytes text) {
    Document doc(memory_store(), name);
    auto revision = wait(doc.commit(std::move(text)));
    return preview::HistorySource{{"store", "deleted.csv", name, revision.id, "", 0},
                                  [doc]{ return doc; }, false};
  };
  auto first = source("a", "a;b\r\n\"hello\r\n\"\"world\"\"\";x\r\nend;y");
  auto other = source("b", "c,d\n'first,part',x\nlast,value");
  REQUIRE(first.key.revision == other.key.revision);
  auto a = pages.page(first, 0, request);
  REQUIRE(a["rows"][0][0] == "hello\r\n\"world\"");
  REQUIRE(a["rows"][1][0] == "end");
  REQUIRE(a["count"] == 2);
  auto b = pages.page(other, 0, request);
  REQUIRE(b["rows"][0][0] == "first,part");
  REQUIRE(b["rows"][0][1] == "x");
  auto empty = source("empty", "");
  REQUIRE(pages.page(empty, 0, request)["count"] == 0);
  auto wide = source("wide", "id,text\n1,a\n2,b\n3," + Bytes(700000,'z'));
  auto page = pages.page(wide, 0, request);
  REQUIRE(page["rows"][2][1].get<std::string>().size() == 700000);
  first.key.session = other.key.session = "viewer";
  first.key.serial = 1;
  other.key.serial = 2;
  REQUIRE(pages.page(other, 0, request)["rows"] == b["rows"]);
  REQUIRE_THROWS(pages.page(first, 0, request));
  pages.release("viewer", 1);
  REQUIRE(pages.cursor);
  pages.release("viewer", 2);
  REQUIRE_FALSE(pages.cursor);
  REQUIRE_THROWS(pages.page(other, 0, request));
}
