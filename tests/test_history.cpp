#include <catch2/catch_test_macros.hpp>
#include <fstream>

#include "viewer_core/indexed_csv.hpp"
#include "viewer_core/local_history.hpp"
using namespace csvzall::viewer;
using namespace csvzall::viewer::local;
namespace {
void select_store(const std::string& path) {
#ifdef _WIN32
  _putenv_s("CSVZALL_HISTORY_DIR", path.c_str());
#else
  setenv("CSVZALL_HISTORY_DIR", path.c_str(), 1);
#endif
}
struct Reset {
  std::string old = enabled() ? std::getenv("CSVZALL_HISTORY_DIR") : "";
  ~Reset() { select_store(old); }
};
}  // namespace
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
      "lift,weight\r\n\"squat, low\",185";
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
    auto s = connect();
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
    auto s = connect();
    REQUIRE(capture(s, read(file)).document);
  }
  select_store(desktop);
  auto tmp = dir / "stage";
  std::ofstream(tmp, std::ios::binary) << b;
  {
    auto stage = prepare(file, tmp);
    fs::rename(tmp, file);
    finish(*stage, Origin::local);
  }
  std::ofstream(tmp, std::ios::binary) << c;
  fs::last_write_time(tmp, time - std::chrono::hours(2));
  fs::rename(tmp, file);
  for (auto& path : {mobile, desktop}) {
    select_store(path);
    auto s = connect();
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
    auto s = connect();
    auto doc = *capture(s, read(file)).document;
    key = doc.id();
    auto list = wait(doc.list());
    external = list.back().id;
    std::ofstream(tmp, std::ios::binary) << wait(doc.restore(list[1].id));
    auto stage = prepare(file, tmp);
    fs::rename(tmp, file);
    finish(*stage, Origin::restore);
    REQUIRE(read(file).bytes == b);
  }
  fs::remove(file);
  {
    Document doc(connect(), key, zstd());
    REQUIRE(wait(doc.list()).back().info.origin == Origin::restore);
    REQUIRE(wait(doc.restore(external)) == c);
    REQUIRE_FALSE(fs::exists(file));
  }
  fs::remove_all(dir);
}
