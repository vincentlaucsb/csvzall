cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED OUTPUT_CPP OR NOT DEFINED OUTPUT_HPP)
  message(FATAL_ERROR "OUTPUT_CPP and OUTPUT_HPP are required")
endif()
if(NOT DEFINED VIEWER_SOURCE_DIR OR NOT DEFINED AG_GRID_SOURCE_DIR OR NOT DEFINED POPRIGHT_SOURCE_DIR)
  message(FATAL_ERROR "VIEWER_SOURCE_DIR, AG_GRID_SOURCE_DIR, and POPRIGHT_SOURCE_DIR are required")
endif()

set(_assets
  "/assets/modules/autosave.mjs|${VIEWER_SOURCE_DIR}/modules/autosave.mjs|application/javascript|viewer_autosave"
  "/assets/modules/viewer-theme.css|${VIEWER_SOURCE_DIR}/modules/viewer-theme.css|text/css|viewer_theme_css"
  "/assets/modules/editor-toolbar.mjs|${VIEWER_SOURCE_DIR}/modules/editor-toolbar.mjs|application/javascript|editor_toolbar"
  "/assets/modules/viewer-toolbar.mjs|${VIEWER_SOURCE_DIR}/modules/viewer-toolbar.mjs|application/javascript|viewer_toolbar"
  "/json-editor.html|${VIEWER_SOURCE_DIR}/modules/json-editor.html|text/html|json_editor_0"
  "/assets/modules/json-editor.css|${VIEWER_SOURCE_DIR}/modules/json-editor.css|text/css|json_editor_1"
  "/assets/modules/json-editor.mjs|${VIEWER_SOURCE_DIR}/modules/json-editor.mjs|application/javascript|json_editor_2"
  "/assets/modules/json-document.mjs|${VIEWER_SOURCE_DIR}/modules/json-document.mjs|application/javascript|json_editor_3"
  "/assets/modules/codemirror-json.mjs|${VIEWER_SOURCE_DIR}/modules/codemirror-json.mjs|application/javascript|json_editor_4"
  "/assets/modules/features/history.mjs|${VIEWER_SOURCE_DIR}/modules/features/history.mjs|application/javascript|viewer_history"
  "/assets/modules/features/style.mjs|${VIEWER_SOURCE_DIR}/modules/features/style.mjs|application/javascript|viewer_feature_style_mjs"
  "/assets/modules/features/charts.css|${VIEWER_SOURCE_DIR}/modules/features/charts.css|text/css|viewer_feature_charts_css"
  "/assets/modules/features/sql.css|${VIEWER_SOURCE_DIR}/modules/features/sql.css|text/css|viewer_feature_sql_css"
  "/assets/modules/features/charts.mjs|${VIEWER_SOURCE_DIR}/modules/features/charts.mjs|application/javascript|viewer_features_charts"
  "/assets/modules/features/sql.mjs|${VIEWER_SOURCE_DIR}/modules/features/sql.mjs|application/javascript|viewer_features_sql"
  "/assets/modules/adapters/native.mjs|${VIEWER_SOURCE_DIR}/modules/adapters/native.mjs|application/javascript|viewer_adapters_native"
  "/assets/modules/local-file.mjs|${VIEWER_SOURCE_DIR}/modules/local-file.mjs|application/javascript|viewer_local_file"
  "/assets/modules/save-state.mjs|${VIEWER_SOURCE_DIR}/modules/save-state.mjs|application/javascript|viewer_save_state"
  "/assets/modules/host-grid.mjs|${VIEWER_SOURCE_DIR}/modules/host-grid.mjs|application/javascript|viewer_host_grid"
  "/assets/modules/shell-markup.mjs|${VIEWER_SOURCE_DIR}/modules/shell-markup.mjs|application/javascript|viewer_shell_markup"
  "/assets/modules/shell.mjs|${VIEWER_SOURCE_DIR}/modules/shell.mjs|application/javascript|viewer_shell"
  "/assets/modules/csv-options.mjs|${VIEWER_SOURCE_DIR}/modules/csv-options.mjs|application/javascript|viewer_csv_options"
  "/assets/modules/compact-layout.mjs|${VIEWER_SOURCE_DIR}/modules/compact-layout.mjs|application/javascript|viewer_compact_layout"
  "/|${VIEWER_SOURCE_DIR}/index.html|text/html|index_html"
  "/assets/viewer.css|${VIEWER_SOURCE_DIR}/viewer.css|text/css|viewer_css"
  "/assets/viewer.js|${VIEWER_SOURCE_DIR}/viewer.js|application/javascript|viewer_js"
  "/assets/modules/dirty-state.mjs|${VIEWER_SOURCE_DIR}/modules/dirty-state.mjs|application/javascript|viewer_module_dirty_state_mjs"
  "/assets/modules/host-theme.mjs|${VIEWER_SOURCE_DIR}/modules/host-theme.mjs|application/javascript|viewer_module_host_theme_mjs"
  "/assets/modules/dialog.mjs|${VIEWER_SOURCE_DIR}/modules/dialog.mjs|application/javascript|viewer_module_dialog_mjs"
  "/assets/modules/fallback-menu.mjs|${VIEWER_SOURCE_DIR}/modules/fallback-menu.mjs|application/javascript|viewer_module_fallback_menu_mjs"
  "/assets/modules/grid.mjs|${VIEWER_SOURCE_DIR}/modules/grid.mjs|application/javascript|viewer_module_grid_mjs"
  "/assets/modules/icons.mjs|${VIEWER_SOURCE_DIR}/modules/icons.mjs|application/javascript|viewer_module_icons_mjs"
  "/assets/modules/markdown.mjs|${VIEWER_SOURCE_DIR}/modules/markdown.mjs|application/javascript|viewer_module_markdown_mjs"
  "/assets/modules/table-form.mjs|${VIEWER_SOURCE_DIR}/modules/table-form.mjs|application/javascript|viewer_module_table_form_mjs"
  "/assets/modules/chart-form.mjs|${VIEWER_SOURCE_DIR}/modules/chart-form.mjs|application/javascript|viewer_module_chart_form_mjs"
  "/assets/modules/save.mjs|${VIEWER_SOURCE_DIR}/modules/save.mjs|application/javascript|viewer_module_save_mjs"
  "/assets/modules/sql.mjs|${VIEWER_SOURCE_DIR}/modules/sql.mjs|application/javascript|viewer_module_sql_mjs"
  "/assets/modules/note-export.mjs|${VIEWER_SOURCE_DIR}/modules/note-export.mjs|application/javascript|viewer_module_note_export_mjs"
  "/assets/modules/state.mjs|${VIEWER_SOURCE_DIR}/modules/state.mjs|application/javascript|viewer_module_state_mjs"
  "/assets/ag-grid-community.min.js|${AG_GRID_SOURCE_DIR}/ag-grid-community.min.noStyle.js|application/javascript|ag_grid_js"
  "/assets/ag-grid.css|${AG_GRID_SOURCE_DIR}/ag-grid.css|text/css|ag_grid_css"
  "/assets/ag-theme-alpine.css|${AG_GRID_SOURCE_DIR}/ag-theme-alpine.css|text/css|ag_theme_css"
  "/assets/popright/styles.css|${POPRIGHT_SOURCE_DIR}/styles.css|text/css|popright_styles_css"
  "/assets/popright/dropdown.css|${POPRIGHT_SOURCE_DIR}/dropdown.css|text/css|popright_dropdown_css"
  "/assets/popright/constants.js|${POPRIGHT_SOURCE_DIR}/constants.js|application/javascript|popright_constants_js"
  "/assets/popright/ContextMenu.js|${POPRIGHT_SOURCE_DIR}/ContextMenu.js|application/javascript|popright_context_menu_js"
  "/assets/popright/DropdownMenu.js|${POPRIGHT_SOURCE_DIR}/DropdownMenu.js|application/javascript|popright_dropdown_menu_js"
  "/assets/popright/index.js|${POPRIGHT_SOURCE_DIR}/index.js|application/javascript|popright_index_js"
  "/assets/popright/MenuController.js|${POPRIGHT_SOURCE_DIR}/MenuController.js|application/javascript|popright_menu_controller_js"
  "/assets/popright/positioning.js|${POPRIGHT_SOURCE_DIR}/positioning.js|application/javascript|popright_positioning_js"
  "/assets/popright/render.js|${POPRIGHT_SOURCE_DIR}/render.js|application/javascript|popright_render_js"
  "/assets/popright/render/items.js|${POPRIGHT_SOURCE_DIR}/render/items.js|application/javascript|popright_render_items_js"
  "/assets/popright/render/root.js|${POPRIGHT_SOURCE_DIR}/render/root.js|application/javascript|popright_render_root_js"
  "/assets/popright/render/types.js|${POPRIGHT_SOURCE_DIR}/render/types.js|application/javascript|popright_render_types_js"
  "/assets/popright/theme-utils.js|${POPRIGHT_SOURCE_DIR}/theme-utils.js|application/javascript|popright_theme_utils_js"
  "/assets/popright/theme.js|${POPRIGHT_SOURCE_DIR}/theme.js|application/javascript|popright_theme_js"
  "/assets/popright/ThemeStore.js|${POPRIGHT_SOURCE_DIR}/ThemeStore.js|application/javascript|popright_theme_store_js"
  "/assets/popright/types.js|${POPRIGHT_SOURCE_DIR}/types.js|application/javascript|popright_types_js"
  "/assets/popright/utils.js|${POPRIGHT_SOURCE_DIR}/utils.js|application/javascript|popright_utils_js")

# Run on every build: archives/package managers may preserve older input mtimes.
# Hash the generator too, so changes to routes, chunking, or output format invalidate
# the cache. Only successful generation publishes the new fingerprint.
file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" _generator_hash)
set(_fingerprint "${_generator_hash}")
if(ESBUILD)
  execute_process(COMMAND "${ESBUILD}" viewer.js --bundle --format=esm --minify
    "--alias:popright=${POPRIGHT_SOURCE_DIR}/index.js"
    WORKING_DIRECTORY "${VIEWER_SOURCE_DIR}" OUTPUT_VARIABLE _viewer_bundle
    ENCODING UTF-8 COMMAND_ERROR_IS_FATAL ANY)
  string(SHA256 _bundle_hash "${_viewer_bundle}")
  string(APPEND _fingerprint "|bundle:${_bundle_hash}")
endif()
foreach(_asset IN LISTS _assets)
  string(REPLACE "|" ";" _parts "${_asset}")
  list(GET _parts 1 _path)
  if(NOT EXISTS "${_path}")
    message(FATAL_ERROR "viewer asset not found: ${_path}")
  endif()
  file(SHA256 "${_path}" _hash)
  string(APPEND _fingerprint "\n${_asset}|${_hash}")
endforeach()
string(SHA256 _fingerprint "${_fingerprint}")
set(_stamp "${OUTPUT_CPP}.sha256")
if(EXISTS "${OUTPUT_CPP}" AND EXISTS "${OUTPUT_HPP}" AND EXISTS "${_stamp}")
  file(READ "${_stamp}" _previous_fingerprint)
  if(_previous_fingerprint STREQUAL _fingerprint)
    return()
  endif()
endif()

set(_hpp "#pragma once\n\n#include <cstddef>\n#include <string>\n#include <string_view>\n\nnamespace csvzall::pipeline::commands {\n\nstruct EmbeddedViewerAsset {\n  std::string_view path;\n  std::string_view content_type;\n  const std::string_view* chunks;\n  std::size_t chunk_count;\n};\n\nconst EmbeddedViewerAsset* FindEmbeddedViewerAsset(std::string_view path);\nstd::string EmbeddedViewerAssetText(const EmbeddedViewerAsset& asset);\n\n}  // namespace csvzall::pipeline::commands\n")

set(_cpp "#include \"viewer_assets.hpp\"\n\nnamespace csvzall::pipeline::commands {\n\nnamespace {\n")
set(_asset_entries "")
set(_asset_index 0)
set(_chunk_size 12000)

foreach(_asset IN LISTS _assets)
  string(REPLACE "|" ";" _parts "${_asset}")
  list(GET _parts 0 _route)
  list(GET _parts 1 _path)
  list(GET _parts 2 _content_type)
  list(GET _parts 3 _symbol)

  if(NOT EXISTS "${_path}")
    message(FATAL_ERROR "viewer asset not found: ${_path}")
  endif()

  if(_symbol STREQUAL "viewer_js" AND ESBUILD)
    set(_content "${_viewer_bundle}")
  else()
    file(READ "${_path}" _content)
  endif()
  string(LENGTH "${_content}" _content_len)
  set(_offset 0)
  set(_chunk_index 0)
  set(_chunk_entries "")
  while(_offset LESS _content_len)
    set(_take ${_chunk_size})
    math(EXPR _remaining "${_content_len} - ${_offset}")
    if(_remaining LESS _take)
      set(_take ${_remaining})
    endif()
    string(SUBSTRING "${_content}" ${_offset} ${_take} _chunk)
    set(_delimiter "CZ${_asset_index}_${_chunk_index}")
    string(FIND "${_chunk}" ")${_delimiter}\"" _delimiter_collision)
    if(NOT _delimiter_collision EQUAL -1)
      message(FATAL_ERROR "raw string delimiter collision in viewer asset: ${_path}")
    endif()
    string(APPEND _cpp "constexpr char k_${_symbol}_chunk_${_chunk_index}[] = R\"${_delimiter}(${_chunk})${_delimiter}\";\n")
    string(APPEND _chunk_entries "  std::string_view{k_${_symbol}_chunk_${_chunk_index}, sizeof(k_${_symbol}_chunk_${_chunk_index}) - 1},\n")
    math(EXPR _offset "${_offset} + ${_take}")
    math(EXPR _chunk_index "${_chunk_index} + 1")
  endwhile()
  string(APPEND _cpp "constexpr std::string_view k_${_symbol}_chunks[] = {\n${_chunk_entries}")
  string(APPEND _cpp "};\n\n")
  string(APPEND _asset_entries "  {\"${_route}\", \"${_content_type}\", k_${_symbol}_chunks, sizeof(k_${_symbol}_chunks) / sizeof(k_${_symbol}_chunks[0])},\n")
  math(EXPR _asset_index "${_asset_index} + 1")
endforeach()

string(APPEND _cpp "constexpr EmbeddedViewerAsset kAssets[] = {\n${_asset_entries}};\n\n}  // namespace\n\nconst EmbeddedViewerAsset* FindEmbeddedViewerAsset(std::string_view path) {\n  for (const auto& asset : kAssets) {\n    if (asset.path == path) {\n      return &asset;\n    }\n  }\n  return nullptr;\n}\n\nstd::string EmbeddedViewerAssetText(const EmbeddedViewerAsset& asset) {\n  std::size_t size = 0;\n  for (std::size_t i = 0; i < asset.chunk_count; ++i) {\n    size += asset.chunks[i].size();\n  }\n  std::string text;\n  text.reserve(size);\n  for (std::size_t i = 0; i < asset.chunk_count; ++i) {\n    text.append(asset.chunks[i]);\n  }\n  return text;\n}\n\n}  // namespace csvzall::pipeline::commands\n")

# Preserve output mtimes when generated bytes are unchanged (especially the header).
file(WRITE "${OUTPUT_HPP}.tmp" "${_hpp}")
file(WRITE "${OUTPUT_CPP}.tmp" "${_cpp}")
configure_file("${OUTPUT_HPP}.tmp" "${OUTPUT_HPP}" COPYONLY)
configure_file("${OUTPUT_CPP}.tmp" "${OUTPUT_CPP}" COPYONLY)
file(REMOVE "${OUTPUT_HPP}.tmp" "${OUTPUT_CPP}.tmp")
file(WRITE "${_stamp}" "${_fingerprint}")
