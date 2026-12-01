#include "../viewer_core/indexed_csv.hpp"

#include <csv.hpp>
#include <emscripten/bind.h>
#include <emscripten/em_js.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Read each field's address and length while its source page is alive. Only
// the resulting JS strings leave this call, including embedded NULs and BOMs.
EM_JS_DEPS(csvzall_page, "$Emval");
EM_JS(void, AppendJsRow, (emscripten::EM_VAL rows, emscripten::EM_VAL decoder,
                          unsigned row, const std::uint32_t* spans, unsigned width), {
  const output = new Array(width);
  const utf8 = Emval.toValue(decoder);
  let index = spans >>> 2;
  for (let column = 0; column < width; ++column) {
    const start = HEAPU32[index++];
    const length = HEAPU32[index++];
    output[column] = length ? utf8.decode(HEAPU8.subarray(start, start + length)) : "";
  }
  Emval.toValue(rows)[row] = output;
});

namespace {

using CsvViewData = csvzall::viewer::CsvViewData;
using emscripten::val;

csv::CSVFormat DefaultViewerFormat() {
  csv::CSVFormat format;
  format.delimiter({',', '|', '\t', ';', '^'}).quote('"').header_row(0);
  return format;
}

std::uint64_t ToRowIndex(const double value) {
  const auto upper_bound = std::ldexp(1.0, std::numeric_limits<std::size_t>::digits);
  if (!std::isfinite(value) || value < 0 || value >= upper_bound || std::trunc(value) != value) {
    throw std::runtime_error("row index out of bounds");
  }
  return static_cast<std::uint64_t>(value);
}

CsvViewData* OpenCsvViewData(const std::string& path) {
  return new CsvViewData(CsvViewData::Open(path, DefaultViewerFormat()));
}

double RowCount(const CsvViewData& data) {
  return static_cast<double>(data.row_count());
}

double FileSize(const CsvViewData& data) {
  return static_cast<double>(data.file_size());
}

std::string ModeName(const CsvViewData& data) {
  return std::string(data.mode_name());
}

std::string InputPath(const CsvViewData& data) {
  return data.input_path();
}

std::string FileName(const CsvViewData& data) {
  return data.file_name();
}

std::string Delimiter(const CsvViewData& data) { return data.delimiter(); }
std::string Quote(const CsvViewData& data) { return data.quote(); }
bool HasHeaders(const CsvViewData& data) { return data.has_headers(); }
std::string HeadersDisabledReason(const CsvViewData& data) { return data.headers_disabled_reason(); }
bool HasBom(const CsvViewData& data) { return data.has_bom(); }
void SetCsvOptions(CsvViewData& data, const std::string& delimiter,
                   const std::string& quote, bool has_headers) {
  data.set_csv_options(delimiter, quote, has_headers);
}
void ReadCsvOptions(CsvViewData& data, const std::string& delimiter,
                    const std::string& quote, bool has_headers) {
  data.read_csv_options(delimiter, quote, has_headers);
}

val Headers(const CsvViewData& data) {
  return val::array(data.headers());
}

emscripten::val ColumnIds(const CsvViewData& data) {
  return emscripten::val::array(data.column_ids());
}

emscripten::val GeneratedColumns(const CsvViewData& data) {
  auto values = emscripten::val::array();
  const auto& generated = data.generated_columns();
  for (unsigned i = 0; i < generated.size(); ++i) values.set(i, generated[i]);
  return values;
}

class JsPage {
 public:
  JsPage() : rows_(val::array()), decoder_(MakeDecoder()) {}

  void AddRow(std::span<const std::string_view> cells) {
    static_assert(sizeof(std::uintptr_t) == sizeof(std::uint32_t));
    spans_.resize(2 * cells.size());
    for (std::size_t i = 0; i < cells.size(); ++i) {
      spans_[2 * i] = reinterpret_cast<std::uintptr_t>(cells[i].data());
      spans_[2 * i + 1] = cells[i].size();
    }
    AppendJsRow(rows_.as_handle(), decoder_.as_handle(), next_row_++, spans_.data(), cells.size());
  }

  const val& rows() const { return rows_; }

 private:
  static val MakeDecoder() {
    auto options = val::object();
    options.set("ignoreBOM", true);
    return val::global("TextDecoder").new_(std::string("utf-8"), options);
  }

  val rows_;
  val decoder_;
  std::vector<std::uint32_t> spans_;
  unsigned next_row_ = 0;
};

val ReadRows(const CsvViewData& data, double offset, double limit) {
  JsPage page;
  data.visit_rows(ToRowIndex(offset), ToRowIndex(limit),
                  [&](auto, auto cells) { page.AddRow(cells); });
  return page.rows();
}

void AppendRowChange(const CsvViewData& data, std::uint64_t row_id, val& changes, unsigned& slot) {
  const auto row = data.row_changes(row_id);
  if (!row.inserted && row.columns.empty()) return;
  auto change = val::object();
  change.set("rowId", static_cast<double>(row_id));
  change.set("inserted", row.inserted);
  change.set("columns", val::array(row.columns));
  change.set("columnIds", val::array(row.column_ids));
  changes.set(slot++, change);
}

val ReadRowChanges(const CsvViewData& data, double offset, double count) {
  const auto start = ToRowIndex(offset);
  const auto end = start + ToRowIndex(count);
  auto changes = val::array();
  unsigned slot = 0;
  for (auto row_id = start; row_id < end; ++row_id) AppendRowChange(data, row_id, changes, slot);
  return changes;
}

val ReadSortedRows(CsvViewData& data, double offset, double limit,
                   const std::string& column, bool descending) {
  JsPage page;
  auto row_ids = val::array();
  auto changes = val::array();
  unsigned row = 0;
  unsigned change = 0;
  data.visit_sorted_rows(ToRowIndex(offset), ToRowIndex(limit), column, descending,
      [&](auto row_id, auto cells) {
        page.AddRow(cells);
        row_ids.set(row++, static_cast<double>(row_id));
        AppendRowChange(data, row_id, changes, change);
      });
  auto result = val::object();
  result.set("rowIds", row_ids);
  result.set("rows", page.rows());
  result.set("changes", changes);
  return result;
}

bool EditCell(CsvViewData& data,
              const double row,
              const std::string& column,
              const std::string& value) {
  return data.edit_cell(ToRowIndex(row), column, value);
}

void DeleteRow(CsvViewData& data, const double row) {
  data.delete_row(ToRowIndex(row));
}

void InsertRow(CsvViewData& data, const double row, const std::vector<std::string>& values) {
  data.insert_row(ToRowIndex(row), values);
}

void SwapRows(CsvViewData& data, const double first, const double second) {
  data.swap_rows(ToRowIndex(first), ToRowIndex(second));
}

void InsertColumn(CsvViewData& data,
                  const double column,
                  const std::string& name,
                  const std::string& value) {
  data.insert_column(ToRowIndex(column), name, value);
}

void Save(CsvViewData& data) {
  data.save();
}

void SaveWithColumns(CsvViewData& data, const std::vector<std::string>& columns) {
  data.save(columns);
}

}  // namespace

EMSCRIPTEN_BINDINGS(csvzall_viewer_wasm) {
  emscripten::register_vector<std::string>("StringList");

  emscripten::class_<CsvViewData>("CsvViewData")
      .class_function("open", &OpenCsvViewData, emscripten::return_value_policy::take_ownership())
      .function("modeName", &ModeName)
      .function("inputPath", &InputPath)
      .function("fileName", &FileName)
      .function("headers", &Headers)
      .function("delimiter", &Delimiter)
      .function("quote", &Quote)
      .function("hasHeaders", &HasHeaders)
      .function("headersDisabledReason", &HeadersDisabledReason)
      .function("hasBom", &HasBom)
      .function("setCsvOptions", &SetCsvOptions)
      .function("readCsvOptions", &ReadCsvOptions)
      .function("rowCount", &RowCount)
      .function("indexComplete", &CsvViewData::index_complete)
      .function("advanceIndex", &CsvViewData::advance_index)
      .function("columnIds", &ColumnIds)
      .function("generatedColumns", &GeneratedColumns)
      .function("fileSize", &FileSize)
      .function("readRows", &ReadRows)
      .function("readRowChanges", &ReadRowChanges)
      .function("readSortedRows", &ReadSortedRows)
      .function("editCell", &EditCell)
      .function("deleteRow", &DeleteRow)
      .function("insertRow", &InsertRow)
      .function("appendRow", &CsvViewData::append_row)
      .function("swapRows", &SwapRows)
      .function("insertColumn", &InsertColumn)
      .function("renameColumn", &CsvViewData::rename_column)
      .function("deleteColumn", &CsvViewData::delete_column)
      .function("reset", &CsvViewData::reset)
      .function("writeSaveFile", &CsvViewData::write_save_file)
      .function("commitSaveFile", &CsvViewData::commit_save_file)
      .function("discardSaveFile", &CsvViewData::discard_save_file)
      .function("save", &Save)
      .function("saveWithColumns", &SaveWithColumns);
}
