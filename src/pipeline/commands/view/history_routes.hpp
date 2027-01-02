#pragma once
#include "history_preview.hpp"

namespace csvzall::pipeline::commands::view_internal {
inline void HistoryRequest(CsvViewData& data, Preview& preview, bool editable, std::mutex& editor,
                           const httplib::Request& request, httplib::Response& response) {
  using namespace history;
  using local::wait;
  auto body = HistoryJson::parse(request.body);
  auto op = body.at("action").get<std::string>();
  auto key = body.value("doc", std::string{});
  auto id = std::stoull(body.value("revision", "0"));
  std::unique_lock lock(editor);
  fs::path path = fs::u8path(data.input_path());
  auto session = body.value("session", std::string{});
  const auto serial = body.value("serial", 0ull);
  if (op == "release") {
    lock.unlock();
    preview.release(session, serial);
    response.set_content("{}", "application/json");
    return;
  }
  const bool reading = op == "page" || op == "compare" || op == "export";
  const bool active = !key.empty() && preview.binding.value("active", std::string{}) == key;
  if (reading) lock.unlock();

  HistoryJson result = HistoryJson::object();
  if (reading) {
    HistorySource source{{local::directory(path), path, key, id, session, serial},
                         [&] { return Document(local::connect(path, false), key, zstd()); },
                         active};
    if (op == "export") return ExportHistory(source, request, response);
    if (op == "compare") {
      result = CompareHistory(source, request);
    } else {
#ifdef HISTORY_METRICS
      auto before = metrics::get();
#endif
      result = preview.page(source, body.value("offset", 0ull), request);
#ifdef HISTORY_METRICS
      auto after = metrics::get();
      result["metrics"] = {{"source", after.source_bytes - before.source_bytes},
                           {"blob", after.blob_bytes - before.blob_bytes},
                           {"decoded", after.decoded_bytes - before.decoded_bytes},
                           {"base", after.base_bytes - before.base_bytes},
                           {"entries", after.entries - before.entries},
                           {"verified", after.verifications - before.verifications}};
#endif
    }
  } else if (op == "restore") {
    if (!editable || data.modified() || data.source_changed() || !body.value("confirmed", false))
      throw std::runtime_error("Save or reload before restoring.");
    auto file = local::bind_file(path);
    if (file.id() != key || data.source_changed())
      throw std::runtime_error("Restore is limited to the unchanged active document.");
    auto outcome = wait(file.restore(id, true));
    data.reset();
    if (outcome.attention) result["warning"] = "File restored. History needs attention.";
  } else if (op == "list" || op == "undo" || op == "relink" || op == "separate" ||
             op == "observe") {
    auto store = local::connect(path);
    if (op == "list") {
      result = preview.binding;
    } else {
      auto obs = observe_file(path);
      if (op != "observe") {
        if (!editable) throw std::runtime_error("Read only");
        auto expected = body.value("path", std::string{});
        if (op == "undo")
          wait(undo(store, key, expected));
        else if (op == "relink")
          wait(relink(store, key, expected, local::checked(obs)));
      }
      if (obs && op != "undo") {
        auto r =
            local::capture(store, *obs, op == "separate" ? Follow::separate : Follow::automatic);
        result["active"] = r.document ? r.document->id() : "";
        result["previous"] = r.previous;
        result["candidates"] = r.candidates;
        result["evidence"] = r.evidence;
      }
      preview.binding = result;
    }
    if (op != "observe") {
      auto docs = HistoryJson::array();
      for (auto& h : wait(histories(store))) {
        if (!h.path.empty() && fs::u8path(h.path) == fs::absolute(path).lexically_normal() &&
            result.value("active", std::string{}) == h.id && !h.previous.empty())
          result["previous"] = h.previous.back();
        auto revisions = HistoryJson::array();
        for (auto& rev : h.revisions)
          revisions.push_back({{"id", std::to_string(rev.id)},
                               {"time", rev.captured_ms},
                               {"origin", int(rev.info.origin)},
                               {"size", rev.content.size}});
        docs.push_back({{"id", h.id}, {"path", h.path}, {"revisions", revisions}});
      }
      result["docs"] = std::move(docs);
    }
  } else
    throw std::runtime_error("Unknown history action");
  response.set_content(result.dump(-1, ' ', false, HistoryJson::error_handler_t::replace),
                       "application/json");
}
}  // namespace csvzall::pipeline::commands::view_internal
