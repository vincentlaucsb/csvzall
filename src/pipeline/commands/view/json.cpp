#include "json.hpp"
#ifdef CSVZALL_HISTORY
#include "../../../viewer_core/local_history.hpp"
#endif

#include "sql.hpp"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace csvzall::pipeline::commands::view_internal {
namespace {

using Json = nlohmann::ordered_json;

Json ParseJsonObject(std::string_view body) {
  auto parsed = Json::parse(body.begin(), body.end());
  if (!parsed.is_object()) {
    throw std::runtime_error("expected JSON object");
  }
  return parsed;
}

const Json& RequiredField(const Json& object, std::string_view field) {
  const auto iter = object.find(std::string(field));
  if (iter == object.end()) {
    throw std::runtime_error("missing JSON field: " + std::string(field));
  }
  return *iter;
}

bool IsMissingFieldError(const std::exception& ex, std::string_view field) {
  return ex.what() == "missing JSON field: " + std::string(field);
}

std::vector<std::string> StringsFromJsonArray(const Json& value) {
  if (!value.is_array()) {
    throw std::runtime_error("expected JSON array");
  }

  std::vector<std::string> values;
  values.reserve(value.size());
  for (const auto& item : value) {
    if (!item.is_string()) {
      throw std::runtime_error("expected JSON string");
    }
    values.push_back(item.get<std::string>());
  }
  return values;
}

}  // namespace

std::string BuildSchemaJson(const CsvViewData& data, bool editable) {
  Json json;
  json["file"] = data.file_name();
#ifdef CSVZALL_HISTORY
  if (::csvzall::viewer::local::enabled()) json["historyEnabled"] = true;
#endif
  json["columns"] = data.headers();
  json["columnIds"] = data.column_ids();
  json["generatedColumns"] = data.generated_columns();
  json["indexComplete"] = data.index_complete();
  json["readOnly"] = !editable;
  json["editable"] = editable;
  json["mode"] = std::string(data.mode_name());
  json["totalRows"] = data.row_count();
  const auto aliases = ViewerSqlColumns(data);
  if (aliases != data.headers()) json["sqlColumns"] = aliases;
  json["sqlTableName"] = kViewerSqlTableName;
  json["csvOptions"] = {{"delimiter", data.delimiter()}, {"quote", data.quote()},
                         {"hasHeaders", data.has_headers()}, {"bom", data.has_bom()}};
  if (!data.headers_disabled_reason().empty()) json["csvOptions"]["headersDisabledReason"] = data.headers_disabled_reason();
  return json.dump();
}

std::string BuildRowsJson(CsvViewData& data, std::uint64_t offset, std::uint64_t limit,
                          const std::string& sort_column, std::string_view sort_direction) {
  Json row_values = Json::array();
  Json row_ids = Json::array();
  Json changes = Json::array();
  const auto append = [&](std::uint64_t row_id, std::span<const std::string_view> cells) {
    row_values.emplace_back(cells);
    if (!sort_direction.empty()) row_ids.push_back(row_id);
    const auto row = data.row_changes(row_id);
    if (row.inserted || !row.columns.empty()) {
      changes.push_back({{"rowId", row_id}, {"inserted", row.inserted}, {"columns", row.columns}, {"columnIds", row.column_ids}});
    }
  };
  if (sort_direction.empty()) {
    data.visit_rows(offset, limit, append);
  } else {
    data.visit_sorted_rows(offset, limit, sort_column, sort_direction == "desc", append);
  }

  Json json;
  json["columns"] = data.headers();
  json["columnIds"] = data.column_ids();
  json["generatedColumns"] = data.generated_columns();
  json["indexComplete"] = data.index_complete();
  const auto aliases = ViewerSqlColumns(data);
  if (aliases != data.headers()) json["sqlColumns"] = aliases;
  json["offset"] = offset;
  json["limit"] = limit;
  json["totalRows"] = data.row_count();
  json["rows"] = std::move(row_values);
  if (!sort_direction.empty()) json["rowIds"] = std::move(row_ids);
  if (!changes.empty()) json["changes"] = std::move(changes);
  return json.dump();
}

std::string BuildHealthJson() {
  Json json;
  json["status"] = "ok";
  json["readOnly"] = true;
  return json.dump();
}

std::string BuildStartupJson(const std::string& url) {
  Json json;
  json["url"] = url;
  return json.dump();
}

std::uint64_t JsonUintField(std::string_view body, std::string_view field) {
  const auto object = ParseJsonObject(body);
  const auto& value = RequiredField(object, field);
  if (value.is_number_unsigned()) {
    return value.get<std::uint64_t>();
  }
  if (value.is_number_integer()) {
    const auto signed_value = value.get<std::int64_t>();
    if (signed_value >= 0) {
      return static_cast<std::uint64_t>(signed_value);
    }
  }
  throw std::runtime_error("expected JSON integer");
}

std::optional<std::uint64_t> JsonOptionalUintField(std::string_view body, std::string_view field) {
  try {
    return JsonUintField(body, field);
  } catch (const std::exception& ex) {
    if (IsMissingFieldError(ex, field)) return std::nullopt;
    throw;
  }
}

std::string JsonStringField(std::string_view body, std::string_view field) {
  const auto object = ParseJsonObject(body);
  const auto& value = RequiredField(object, field);
  if (!value.is_string()) {
    throw std::runtime_error("expected JSON string");
  }
  return value.get<std::string>();
}

std::vector<std::string> JsonStringArrayField(std::string_view body, std::string_view field) {
  const auto object = ParseJsonObject(body);
  return StringsFromJsonArray(RequiredField(object, field));
}

bool JsonBoolField(std::string_view body, std::string_view field) {
  const auto object = ParseJsonObject(body);
  const auto& value = RequiredField(object, field);
  if (!value.is_boolean()) {
    throw std::runtime_error("expected JSON boolean");
  }
  return value.get<bool>();
}

std::string JsonStringFieldOr(std::string_view body,
                              std::string_view field,
                              std::string fallback) {
  try {
    return JsonStringField(body, field);
  } catch (const std::exception& ex) {
    if (IsMissingFieldError(ex, field)) {
      return fallback;
    }
    throw;
  }
}

bool JsonBoolFieldOr(std::string_view body, std::string_view field, bool fallback) {
  try {
    return JsonBoolField(body, field);
  } catch (const std::exception& ex) {
    if (IsMissingFieldError(ex, field)) {
      return fallback;
    }
    throw;
  }
}

std::vector<std::string> JsonStringArrayFieldOr(std::string_view body,
                                                std::string_view field,
                                                std::vector<std::string> fallback) {
  try {
    return JsonStringArrayField(body, field);
  } catch (const std::exception& ex) {
    if (IsMissingFieldError(ex, field)) {
      return fallback;
    }
    throw;
  }
}

std::string SaveResultJson(std::size_t charts_generated,
                           std::string_view chart_error) {
  Json json;
  json["ok"] = true;
  json["chartsGenerated"] = charts_generated;
  if (!chart_error.empty()) {
    json["chartError"] = chart_error;
  }
  return json.dump();
}

}  // namespace csvzall::pipeline::commands::view_internal
