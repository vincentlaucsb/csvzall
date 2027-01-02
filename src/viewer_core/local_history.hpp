#pragma once
#include <async/awaitable_get.h>

#include <history/filesystem.hpp>
#include <history/zstd.hpp>
namespace csvzall::viewer::local {
namespace fs = std::filesystem;
using namespace history;
template <class T>
T checked(Result<T> r) {
  if (!r)
    throw std::runtime_error("File History failed (code " +
                             std::to_string(int(r.error())) +
                             "). Review the file before retrying.");
  return std::move(r).value();
}
template <class T>
T wait(Task<T> t) {
  return checked(async::awaitable_get(std::move(t)));
}
struct SavedWithWarning : std::runtime_error { using std::runtime_error::runtime_error; };
bool enabled();
fs::path directory(const fs::path& source);
Store connect(const fs::path& source, bool create = true);
Observation read(const fs::path&);
bool verify_move(const fs::path& from, const fs::path& to);
Resolution capture(Store, const Observation&,
                   Follow follow = Follow::automatic);
File bind_file(const fs::path&);
}  // namespace csvzall::viewer::local
