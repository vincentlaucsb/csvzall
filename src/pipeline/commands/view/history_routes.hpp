#pragma once
#include <fstream>

#include "../../../viewer_core/local_history.hpp"
#include "../../common/file_replace.hpp"
namespace csvzall::pipeline::commands::view_internal {
namespace local = ::csvzall::viewer::local;
namespace fs = std::filesystem;
using HistoryJson = nlohmann::json;
struct Scratch {
  fs::path path;
  ~Scratch() {
    std::error_code ec;
    fs::remove(path, ec);
  }
  void write(const std::string& bytes) {
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.write(bytes.data(), bytes.size());
    file.close();
  }
};
struct Preview {
  HistoryJson binding = HistoryJson::object();
  Scratch temp;
  std::optional<::csvzall::viewer::CsvIndexedFile> csv;
  history::Id selected = 0;
  HistoryJson page(history::Document& doc, history::Id id,
                   std::uint64_t offset) {
    if (offset > 512ull * 1024 * 1024)
      throw std::runtime_error("Invalid preview offset");
    if (!selected || selected != id) {
      csv.reset();
      selected = 0;
      if (temp.path.empty())
        temp.path = local::directory() / (GenerateSessionToken() + ".csv");
      temp.write(local::wait(doc.restore(id)));
      csv.emplace(::csvzall::viewer::CsvIndexedFile::Open(temp.path.string(),
                                                          csv::CSVFormat()));
      selected = id;
    }
    while (!csv->index_complete() && csv->row_count() < offset + 200)
      csv->advance_index();
    return {{"headers", csv->headers()},
            {"rows", csv->read_rows(offset, 200)},
            {"count", csv->index_complete() ? HistoryJson(csv->row_count())
                                            : HistoryJson(nullptr)}};
  }
};
inline void HistoryRequest(CsvViewData& data, Preview& preview, bool editable,
                           const httplib::Request& request,
                           httplib::Response& response) {
  using namespace history;
  using local::wait;
  auto body = HistoryJson::parse(request.body);
  auto op = body.at("action").get<std::string>();
  auto key = body.value("doc", std::string{});
  auto id = std::stoull(body.value("revision", "0"));
  auto store = local::connect();
  Document doc(store, key, zstd());
  HistoryJson result = HistoryJson::object();
  fs::path path = data.input_path();
  if (op == "export") {
    response.set_content(wait(doc.restore(id)), "application/octet-stream");
    return;
  } else if (op == "page") {
    result = preview.page(doc, id, body.value("offset", 0ull));
  } else if (op == "compare") {
    auto disk = local::read(path).bytes;
    auto saved = wait(doc.restore(id));
    auto mismatch =
        std::mismatch(saved.begin(), saved.end(), disk.begin(), disk.end());
    result = {{"offset", mismatch.first - saved.begin()},
              {"equal", saved == disk},
              {"disk", disk.size()},
              {"saved", saved.size()}};
  } else if (op == "restore") {
    if (!editable || data.modified() || data.source_changed() ||
        !body.value("confirmed", false))
      throw std::runtime_error("Save or reload before restoring.");
    auto original = local::read(path);
    auto match = local::capture(store, original);
    if (!match.document || match.document->id() != key)
      throw std::runtime_error("Restore is limited to the active document.");
    Scratch tmp{path.parent_path() / (GenerateSessionToken() + ".tmp")};
    auto bytes = wait(doc.restore(id));
    tmp.write(bytes);
    auto stage = local::prepare(path, tmp.path);
    if (!stage || stage->doc.id() != key || stage->before != original ||
        data.source_changed() || local::read(tmp.path).bytes != bytes ||
        local::read(path) != original)
      throw std::runtime_error("Source changed during restore.");
    common::ReplaceFileWith(tmp.path, path, "restore");
    local::finish(*stage, Origin::restore);
    data.reset();
  } else if (op == "list" || op == "undo" || op == "relink" ||
             op == "separate" || op == "observe") {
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
        auto r = local::capture(
            store, *obs,
            op == "separate" ? Follow::separate : Follow::automatic);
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
        if (!h.path.empty() &&
            fs::u8path(h.path) == fs::absolute(path).lexically_normal() &&
            result.value("active", std::string{}) == h.id &&
            !h.previous.empty())
          result["previous"] = h.previous.back();
        auto revisions = HistoryJson::array();
        for (auto& rev : h.revisions)
          revisions.push_back({{"id", std::to_string(rev.id)},
                               {"time", rev.captured_ms},
                               {"origin", int(rev.info.origin)},
                               {"size", rev.content.size}});
        docs.push_back(
            {{"id", h.id}, {"path", h.path}, {"revisions", revisions}});
      }
      result["docs"] = std::move(docs);
    }
  } else
    throw std::runtime_error("Unknown history action");
  response.set_content(
      result.dump(-1, ' ', false, HistoryJson::error_handler_t::replace),
      "application/json");
}
}  // namespace csvzall::pipeline::commands::view_internal
