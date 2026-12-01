#include "view.hpp"

#include "view/json.hpp"
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstdint>
#include <exception>
#include <memory>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <ostream>
#include <string>

#ifdef _WIN32
#include <shellapi.h>
#include <windows.h>
#endif

namespace csvzall::pipeline::commands {

namespace {

bool OpenBrowserUrl(const std::string& url) {
#ifdef _WIN32
  const auto rc = reinterpret_cast<std::uintptr_t>(
      ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
  return rc > 32;
#elif defined(__APPLE__)
  const auto command = "open \"" + url + "\"";
  return std::system(command.c_str()) == 0;
#else
  const auto command = "xdg-open \"" + url + "\" >/dev/null 2>&1";
  return std::system(command.c_str()) == 0;
#endif
}

}  // namespace

std::string FormatViewStartupOutput(const std::string& url, const bool startup_json, const bool obsidian, const bool json_editor) {
  if (startup_json) {
    if (obsidian || json_editor) {
      nlohmann::ordered_json metadata;
      metadata["url"] = url;
      if (json_editor) metadata["viewer"] = "json";
      if (obsidian) metadata["obsidianMode"] = {{"version", 1}, {"chartAutomation", "host"}};
      return metadata.dump();
    }
    return view_internal::BuildStartupJson(url);
  }
  return url;
}

int RunView(const std::string& input_path,
            std::ostream& output,
            const RunOptions& options,
            const LoggerCallbacks& logger,
            RunStats& stats,
            int requested_port,
            bool open_browser,
            bool serve_once,
            bool startup_json) {
  auto extension = std::filesystem::u8path(input_path).extension().string();
  std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const bool json_editor = extension == ".json";
  std::unique_ptr<ViewServer> server;
  try {
    if (json_editor) server = std::make_unique<ViewServer>(input_path, logger);
    else {
      auto data = CsvViewData::Open(input_path, options, logger, stats);
      if (logger.info) logger.info("view: " + std::to_string(data.row_count()) + " initial row(s) loaded in " +
                                   std::string(data.mode_name()) + " mode from " + input_path);
      server = std::make_unique<ViewServer>(std::move(data), logger);
    }
  } catch (const std::exception& ex) {
    if (logger.error) {
      logger.error(std::string("view: ") + ex.what());
    }
    return 1;
  }

  const bool editable = json_editor || options.view_edit;
  if (const auto rc = server->Start(
          {requested_port, serve_once, editable, {}, options.view_asset_dir, options.view_obsidian});
      rc != 0) {
    return rc;
  }

  const auto url = server->viewer_url();
  output << FormatViewStartupOutput(url, startup_json, options.view_obsidian, json_editor) << '\n';
  output.flush();

  if (logger.info) {
    logger.info(editable
                    ? "view: local-only editable viewer on 127.0.0.1"
                    : "view: local-only read-only viewer on 127.0.0.1");
  }

  if (open_browser && !OpenBrowserUrl(url) && logger.info) {
    logger.info("view: could not open a browser automatically; open the printed URL manually");
  }

  return server->Wait();
}

}  // namespace csvzall::pipeline::commands
