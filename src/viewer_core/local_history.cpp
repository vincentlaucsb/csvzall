#include "local_history.hpp"

#include <cstdlib>
#include <history/sqlite.hpp>

namespace csvzall::viewer::local {
bool enabled() {
  auto dir = std::getenv("CSVZALL_HISTORY_DIR");
  return dir && *dir;
}
fs::path directory() {
  if (!enabled()) throw std::runtime_error("File History disabled");
  fs::path dir(std::getenv("CSVZALL_HISTORY_DIR"));
  if (!dir.is_absolute())
    throw std::runtime_error("Choose an absolute local history directory");
  fs::create_directories(dir);
  return dir;
}
Store connect() {
  auto path = (directory() / "revisions.sqlite").u8string();
  return checked(sqlite_store(std::string(path.begin(), path.end())));
}
Observation read(const fs::path& p) { return checked(observe_file(p)); }
bool verify_move(const fs::path& from, const fs::path& to) {
  auto s = connect();
  for (auto& item : wait(histories(s))) {
    if (fs::u8path(item.path) != fs::absolute(from).lexically_normal())
      continue;
    auto r = wait(open_file(s, to, {zstd()}));
    return r.document && r.document->id() == item.id;
  }
  return false;
}
Resolution capture(Store s, const Observation& o, Follow mode) {
  auto path = fs::u8path(o.path);
  auto result = wait(open_file(s, path, {zstd(), mode, true}));
  if (!result.document) return result;
  if (read(path) != o)
    throw std::runtime_error("source file changed externally; retry");
  if (bind_file(path).id() != result.document->id())
    throw std::runtime_error("Review File History before saving");
  return result;
}
File bind_file(const fs::path& path) {
  auto db = (directory() / "revisions.sqlite").u8string();
  auto name = path.u8string();
  return wait(history::open(std::string(name.begin(), name.end()),
      {.storage = sqlite(std::string(db.begin(), db.end())),
       .codec = zstd(), .retention = keep_last(1000),
       .track_replacements = true}));
}
}  // namespace csvzall::viewer::local
