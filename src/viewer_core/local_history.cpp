#include "local_history.hpp"

#include <cstdlib>
#include <history/sqlite.hpp>
#include <thread>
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
  auto& doc = *result.document;
  auto list = wait(doc.list());
  if (!list.empty() && list.back().content != fingerprint(o.bytes))
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  if (read(path) != o)
    throw std::runtime_error("source file changed externally; retry");
  if (!list.empty() && list.back().info.origin != Origin::pending &&
      list.back().content == fingerprint(o.bytes) &&
      wait(doc.restore(list.back().id)) == o.bytes) {
    wait(known_save(s, doc.id(), o, list.back().id));
    return result;
  }
  auto origin = list.empty() ? Origin::initial : Origin::external;
  auto observed = wait(doc.commit(o.bytes, {origin, o.mtime}));
  wait(known_save(s, doc.id(), o, observed.id));
  return result;
}
std::optional<Stage> prepare(const fs::path& target, const fs::path& temp) {
  if (!enabled()) return {};
  auto s = connect();
  auto before = read(target);
  auto match = capture(s, before);
  if (!match.document)
    throw std::runtime_error("Review File History before saving");
  auto desired = read(temp).bytes;
  auto r = wait(match.document->commit(desired, {Origin::pending}));
  return Stage{s, *match.document, std::move(before), std::move(desired), r.id};
}
void finish(const Stage& stage, Origin origin) {
  auto saved = read(fs::u8path(stage.before.path));
  if (saved.bytes != stage.desired)
    throw std::runtime_error(
        "Disk changed after replacement. File History save remains pending.");
  if (!async::awaitable_get(known_save(stage.store, stage.doc.id(),
                                       std::move(saved), stage.pending,
                                       origin)))
    throw std::runtime_error(
        "File replaced. File History could not confirm publication. Review "
        "pending versions.");
}
}  // namespace csvzall::viewer::local
