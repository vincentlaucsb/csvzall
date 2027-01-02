#include "local_history.hpp"

#include <cstdlib>
#include <mutex>
#include <history/sqlite.hpp>

namespace csvzall::viewer::local {
bool enabled() {
  auto setting = std::getenv("CSVZALL_HISTORY_DIR");
  return setting && *setting && std::string_view(setting) != "off";
}
namespace {
std::string configured_db() {
  if (!enabled()) throw std::runtime_error("File History disabled");
  auto dir = std::getenv("CSVZALL_HISTORY_DIR");
  if (std::string_view(dir) == "auto") return {};
  fs::path root(dir);
  if (!root.is_absolute())
    throw std::runtime_error("Choose an absolute local history directory");
  auto path = (root / "revisions.sqlite").u8string();
  return {path.begin(), path.end()};
}
const Context& context() {
  static const auto automatic = Context::SqliteStorage({.track_replacements = true});
  auto database = configured_db();
  if (database.empty()) return automatic;
  // Preserve the earlier explicit workspace database and its retention policy.
  static std::mutex guard;
  static std::map<std::string, Context> configured;
  std::lock_guard lock(guard);
  auto found = configured.find(database);
  if (found != configured.end()) return found->second;
  return configured.emplace(database, Context::SqliteStorage({
      .database = database, .codec = zstd(), .retention = keep_last(1000),
      .track_replacements = true})).first->second;
}
}  // namespace
fs::path directory(const fs::path& source) {
  auto db = configured_db();
  return db.empty() ? fs::absolute(source).parent_path() / ".history"
                    : fs::u8path(db).parent_path();
}
Store connect(const fs::path& source, bool create) {
  auto folder = directory(source);
  if (create) fs::create_directories(folder);
  auto path = (folder / (configured_db().empty() ? "history.db" : "revisions.sqlite")).u8string();
  return checked(sqlite_store(std::string(path.begin(), path.end()), create));
}
Observation read(const fs::path& p) { return checked(observe_file(p)); }
bool verify_move(const fs::path& from, const fs::path& to) {
  if (directory(from) != directory(to)) return false;
  auto s = connect(from);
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
  auto observe = [](std::string name) -> Task<Observation> {
    co_return observe_file(fs::u8path(name));
  };
  auto result = wait(resolve(s, o, observe, {zstd(), mode, true}));
  if (!result.document) return result;
  auto file = bind_file(path);
  if (file.id() != result.document->id())
    throw std::runtime_error("Review File History before saving");
  wait(file.capture(o));
  return result;
}
File bind_file(const fs::path& path) {
  auto name = path.u8string();
  return wait(context().open(std::string(name.begin(), name.end())));
}
}  // namespace csvzall::viewer::local
