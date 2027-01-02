#pragma once

#include <array>
#include <atomic>
#include <map>
#include "support.hpp"
#include <cstdio>
#include <deque>
#include <mutex>

#include <csv.hpp>
#include <history/metrics.hpp>
#include <nlohmann/json.hpp>

#include "../../../viewer_core/indexed_csv.hpp"
#include "../../../viewer_core/local_history.hpp"
#include "../../../../vendor/httplib/httplib.h"

namespace csvzall::pipeline::commands::view_internal {
namespace local = ::csvzall::viewer::local;
namespace fs = std::filesystem;
using HistoryJson = nlohmann::json;

inline void CheckStream(const history::InputStream& input, bool finished = false) {
  if (auto error = input.error())
    throw std::runtime_error("History read failed (code " + std::to_string(int(*error)) + ")");
  if (finished && !input.validated()) throw std::runtime_error("Incomplete history read");
}

struct Selection {
  fs::path store, source;
  std::string document;
  history::Id revision;
  std::string session;
  std::uint64_t serial;
  bool operator==(const Selection&) const = default;
};

struct HistorySource {
  Selection key;
  std::function<history::Document()> document;
  bool active;

  history::InputStream open() const {
    if (active && fs::exists(key.source)) {
      auto file = local::bind_file(key.source);
      if (file.id() == key.document) return local::wait(file.stream(key.revision));
    }
    auto doc = document();
    return local::wait(doc.stream(key.revision));
  }
};

// All offsets count parsed records, excluding the header. No CSVRow or view
// survives a refill. The parser must be destroyed before the borrowed stream.
struct HistoryCursor {
  struct WideRecord {};
  history::InputStream input;
  std::unique_ptr<csv::CSVReader> csv;
  std::uint64_t next = 0;
  bool done = false;
  size_t window;
  std::vector<std::string> headers;

  void check(const csv::CSVError& error) const {
    CheckStream(input);
    if (error.code == csv::CSVErrorCode::RowTooLarge) throw WideRecord{};
    if (error) throw std::runtime_error(std::string(error.context));
  }
  HistoryCursor(const HistorySource& source, size_t budget) : input(source.open()), window(budget) {
    auto sample = input.peek_bytes();
    CheckStream(input);
    auto format = ::csvzall::viewer::InferSampleFormat(sample, sample.size() < 65536,
                                                       csv::CSVFormat::guess_csv());
    format.header_row(0)
        .variable_columns(csv::VariableColumnPolicy::KEEP)
        .threading(false)
        .chunk_size(window);
    csv::CSVError error;
    csv = csv::CSVReader::try_open(input, error, format);
    check(error);
    if (!csv) throw std::runtime_error("Could not start CSV preview");
    headers = csv->get_col_names();
  }

  template <class Cancelled>
  HistoryJson page(std::uint64_t offset, const Cancelled& cancelled) {
    auto rows = HistoryJson::array();
    csv::CSVRow row;
    while (!done && next < offset + 200) {
      if (next % 512 == 0 && cancelled()) throw std::runtime_error("Preview cancelled");
      csv::CSVError error;
      const bool read = csv->try_read_row(row, error);
      check(error);
      if (!read) {
        CheckStream(input, true);
        done = true;
        break;
      }
      while (headers.size() < row.size())
        headers.push_back("Column " + std::to_string(headers.size() + 1));
      if (next++ >= offset) rows.push_back(static_cast<std::vector<std::string>>(row));
    }
    return {{"headers", headers},
            {"rows", std::move(rows)},
            {"count", done ? HistoryJson(next) : HistoryJson(nullptr)}};
  }
};

struct Preview {
  HistoryJson binding = HistoryJson::object();  // protected by the editor mutex
  std::mutex selection_mutex, reader_mutex;
  std::optional<Selection> target;
  struct Latest {
    std::uint64_t serial{};
    bool closed{};
  };
  // Keep delayed HTTP requests from reviving an obsolete selection, even
  // when the release reaches the server before the original page request.
  std::map<std::string, Latest> views;
  bool accept(const std::string& session, std::uint64_t serial, bool release) {
    if (session.empty()) return true;
    if (views.size() >= 16 && !views.contains(session)) views.erase(views.begin());
    auto& view = views[session];
    if (serial < view.serial || (serial == view.serial && view.closed)) return false;
    view = {serial, release};
    return true;
  }
  std::atomic<std::uint64_t> generation{0};
  std::uint64_t reading = 0;
  std::unique_ptr<HistoryCursor> cursor;
  std::deque<std::pair<std::uint64_t, HistoryJson>> cache;

  void release(const std::string& session, std::uint64_t serial) {
    {
      std::lock_guard lock(selection_mutex);
      if (!accept(session, serial, true) || !target || target->session != session) return;
      target.reset();
      ++generation;
    }
    std::lock_guard lock(reader_mutex);
    if (reading != generation) {
      cursor.reset();
      cache.clear();
    }
  }

  HistoryJson page(const HistorySource& source, std::uint64_t offset,
                   const httplib::Request& request) {
    if (offset > 512ull * 1024 * 1024) throw std::runtime_error("Invalid preview offset");
    std::uint64_t ticket;
    {
      std::lock_guard lock(selection_mutex);
      if (request.is_connection_closed() || !accept(source.key.session, source.key.serial, false))
        throw std::runtime_error("Preview cancelled");
      if (target != source.key) {
        target = source.key;
        ++generation;
      }
      ticket = generation;
    }
    auto cancelled = [&] { return generation != ticket || request.is_connection_closed(); };
    // Another selection can interrupt replay without taking the reader lock.
    std::lock_guard lock(reader_mutex);
    if (cancelled()) throw std::runtime_error("Preview cancelled");
    if (ticket != reading) {
      cursor.reset();
      cache.clear();
      reading = ticket;
    }
    for (const auto& [start, page] : cache)
      if (start == offset) return page;
    auto budget = cursor ? cursor->window : 512u * 1024u;
    if (cursor && offset < cursor->next) cursor.reset();
    for (;;) {
      try {
        if (!cursor) cursor = std::make_unique<HistoryCursor>(source, budget);
        auto page = cursor->page(offset, cancelled);
        if (cancelled()) throw std::runtime_error("Preview cancelled");
        if (cache.size() == 3) cache.pop_front();
        cache.emplace_back(offset, page);
        return page;
      } catch (HistoryCursor::WideRecord&) {
        cursor.reset();
        if (budget >= 16u * 1024u * 1024u)
          throw std::runtime_error(
              "CSV record exceeds the 16 MiB preview window. Export a copy instead.");
        budget *= 2;
        if (cancelled()) throw std::runtime_error("Preview cancelled");
      } catch (...) {
        cursor.reset();
        throw;
      }
    }
  }
};

inline HistoryJson CompareHistory(const HistorySource& source, const httplib::Request& request) {
  auto disk = local::wait(local::bind_file(source.key.source).stream());
  auto saved = source.open();
  std::array<char, 65536> a, b;
  size_t disk_size = 0, saved_size = 0, offset = 0;
  bool equal = true;
  do {
    if (request.is_connection_closed()) throw std::runtime_error("Comparison cancelled");
    disk.read(a.data(), a.size());
    saved.read(b.data(), b.size());
    CheckStream(disk);
    CheckStream(saved);
    disk_size += disk.gcount();
    saved_size += saved.gcount();
    if (equal) {
      auto mismatch = std::mismatch(a.begin(), a.begin() + disk.gcount(), b.begin(),
                                    b.begin() + saved.gcount());
      offset += mismatch.first - a.begin();
      equal = disk_size == saved_size && disk_size == offset;
    }
  } while (disk.gcount() || saved.gcount());
  CheckStream(disk, true);
  CheckStream(saved, true);
  return {{"offset", offset}, {"equal", equal}, {"disk", disk_size}, {"saved", saved_size}};
}

inline void ExportHistory(const HistorySource& source, const httplib::Request& request,
                          httplib::Response& response) {
  auto input = source.open();
  // Only expose a complete, verified file. The anonymous file is closed on
  // exceptions, a disconnected client, or destruction of the HTTP provider.
#ifdef _WIN32
  const auto path = source.key.store / (GenerateSessionToken() + ".tmp");
  std::FILE* raw = nullptr;
  _wfopen_s(&raw, path.c_str(), L"w+bxD");
#else
  auto raw = std::tmpfile();
#endif
  if (!raw) throw std::runtime_error("Cannot create temporary export");
  std::shared_ptr<std::FILE> temp(raw, std::fclose);
  size_t size = 0;
  std::array<char, 65536> buffer;
  do {
    if (request.is_connection_closed()) throw std::runtime_error("Export cancelled");
    input.read(buffer.data(), buffer.size());
    CheckStream(input);
    auto n = static_cast<size_t>(input.gcount());
    if (std::fwrite(buffer.data(), 1, n, raw) != n) throw std::runtime_error("Cannot write export");
    size += n;
  } while (input.gcount());
  CheckStream(input, true);
  if (std::fflush(raw)) throw std::runtime_error("Cannot finish export");
  response.set_content_provider(
      size, "application/octet-stream",
      [temp](size_t offset, size_t length, httplib::DataSink& sink) {
        std::array<char, 65536> buf;
        size_t n = std::min(buf.size(), length);
        return !std::fseek(temp.get(), static_cast<long>(offset), SEEK_SET) &&
               std::fread(buf.data(), 1, n, temp.get()) == n && sink.write(buf.data(), n);
      });
}
}  // namespace csvzall::pipeline::commands::view_internal
