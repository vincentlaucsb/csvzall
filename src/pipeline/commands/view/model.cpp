#include "../view.hpp"

#include "support.hpp"

#include "../../common/gzip_stream.hpp"

#include <stdexcept>
#include <utility>

namespace csvzall::pipeline::commands {

namespace {

void ValidatePlainLocalViewInput(const std::string& input_path, const RunOptions& options) {
  if (input_path.empty() || input_path == "-") {
    throw std::runtime_error("stdin is not supported; pass a plain local CSV file path");
  }
  if (!options.zip_entry.empty() || common::IsZipPath(input_path) || common::IsGzipPath(input_path)) {
    throw std::runtime_error("view currently supports plain local CSV files only");
  }
}

}  // namespace

CsvIndexedFile CsvIndexedFile::Open(const std::string& input_path,
                                    const RunOptions& options,
                                    const LoggerCallbacks& logger,
                                    RunStats& stats) {
  ValidatePlainLocalViewInput(input_path, options);
  auto indexed = ::csvzall::viewer::CsvIndexedFile::Open(
      input_path, view_internal::MakeViewFormat(options), logger.verbose);
  indexed.finish_index();
  stats.rows_processed = indexed.row_count();
  stats.bytes_processed = indexed.file_size();
  return CsvIndexedFile(std::move(indexed));
}

CsvIndexedFile::CsvIndexedFile(::csvzall::viewer::CsvIndexedFile indexed)
    : data_(std::move(indexed)) {}

const std::string& CsvIndexedFile::input_path() const {
  return data_.input_path();
}

const std::string& CsvIndexedFile::file_name() const {
  return data_.file_name();
}

const std::vector<std::string>& CsvIndexedFile::headers() const {
  return data_.headers();
}

std::uint64_t CsvIndexedFile::row_count() const {
  return data_.row_count();
}

std::uint64_t CsvIndexedFile::file_size() const {
  return data_.file_size();
}

std::vector<std::vector<std::string>> CsvIndexedFile::read_rows(
    const std::uint64_t offset,
    const std::uint64_t limit) const {
  return data_.read_rows(offset, limit);
}

void CsvIndexedFile::edit_cell(const std::uint64_t row,
                               const std::string& column,
                               const std::string& value) {
  data_.edit_cell(row, column, value);
}

void CsvIndexedFile::delete_row(const std::uint64_t row) {
  data_.delete_row(row);
}

void CsvIndexedFile::insert_row(const std::uint64_t row, const std::vector<std::string>& values) {
  data_.insert_row(row, values);
}

void CsvIndexedFile::swap_rows(const std::uint64_t first, const std::uint64_t second) {
  data_.swap_rows(first, second);
}

void CsvIndexedFile::insert_column(const std::uint64_t column,
                                   const std::string& name,
                                   const std::string& value) {
  data_.insert_column(column, name, value);
}

void CsvIndexedFile::rename_column(const std::string& column, const std::string& name) {
  data_.rename_column(column, name);
}

void CsvIndexedFile::delete_column(const std::string& column) {
  data_.delete_column(column);
}

bool CsvIndexedFile::recover_renamed_source() {
  return data_.recover_renamed_source();
}

void CsvIndexedFile::reset() {
  data_.reset();
}

void CsvIndexedFile::save(const std::vector<std::string>& columns) {
  data_.save(columns);
}

CsvViewData CsvViewData::Open(const std::string& input_path,
                              const RunOptions& options,
                              const LoggerCallbacks& logger,
                              RunStats& stats) {
  ValidatePlainLocalViewInput(input_path, options);
  auto data = ::csvzall::viewer::CsvViewData::Open(
      input_path, view_internal::MakeViewFormat(options), logger.verbose);
  stats.rows_processed = data.row_count();
  stats.bytes_processed = data.file_size();
  return CsvViewData(std::move(data));
}

CsvViewData::CsvViewData(::csvzall::viewer::CsvViewData data)
    : data_(std::move(data)) {}

CsvViewDataMode CsvViewData::mode() const {
  return data_.mode();
}

std::string_view CsvViewData::mode_name() const {
  return data_.mode_name();
}

const std::string& CsvViewData::input_path() const {
  return data_.input_path();
}

const std::string& CsvViewData::file_name() const {
  return data_.file_name();
}

const std::vector<std::string>& CsvViewData::headers() const {
  return data_.headers();
}

std::uint64_t CsvViewData::row_count() const {
  return data_.row_count();
}

bool CsvViewData::index_complete() const { return data_.index_complete(); }
void CsvViewData::advance_index() { data_.advance_index(); }
void CsvViewData::finish_index() { data_.finish_index(); }
const std::vector<std::string>& CsvViewData::column_ids() const { return data_.column_ids(); }
const std::vector<bool>& CsvViewData::generated_columns() const { return data_.generated_columns(); }
bool CsvViewData::has_column(const std::string& column) const { return data_.has_column(column); }

std::uint64_t CsvViewData::file_size() const {
  return data_.file_size();
}

std::string CsvViewData::delimiter() const { return data_.delimiter(); }
std::string CsvViewData::quote() const { return data_.quote(); }
bool CsvViewData::has_headers() const { return data_.has_headers(); }
const std::string& CsvViewData::headers_disabled_reason() const { return data_.headers_disabled_reason(); }
bool CsvViewData::has_bom() const { return data_.has_bom(); }
void CsvViewData::set_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers) {
  data_.set_csv_options(delimiter, quote, has_headers);
}
void CsvViewData::read_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers) {
  data_.read_csv_options(delimiter, quote, has_headers);
}

std::vector<std::vector<std::string>> CsvViewData::read_rows(
    const std::uint64_t offset,
    const std::uint64_t limit) const {
  return data_.read_rows(offset, limit);
}

::csvzall::viewer::CsvSortedPage CsvViewData::read_sorted_rows(
    std::uint64_t offset, std::uint64_t limit, const std::string& column, bool descending) {
  return data_.read_sorted_rows(offset, limit, column, descending);
}

void CsvViewData::visit_rows(std::uint64_t offset, std::uint64_t limit,
                             const ::csvzall::viewer::CsvRowVisitor& visit) const {
  data_.visit_rows(offset, limit, visit);
}

void CsvViewData::visit_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                    const std::string& column, bool descending,
                                    const ::csvzall::viewer::CsvRowVisitor& visit) {
  data_.visit_sorted_rows(offset, limit, column, descending, visit);
}

::csvzall::viewer::CsvRowChanges CsvViewData::row_changes(std::uint64_t row) const {
  return data_.row_changes(row);
}

bool CsvViewData::edit_cell(const std::uint64_t row,
                            const std::string& column,
                            const std::string& value) {
  return data_.edit_cell(row, column, value);
}

void CsvViewData::delete_row(const std::uint64_t row) {
  data_.delete_row(row);
}

void CsvViewData::insert_row(const std::uint64_t row, const std::vector<std::string>& values) {
  data_.insert_row(row, values);
}

void CsvViewData::append_row(const std::vector<std::string>& values) {
  data_.append_row(values);
}

void CsvViewData::swap_rows(const std::uint64_t first, const std::uint64_t second) {
  data_.swap_rows(first, second);
}

void CsvViewData::insert_column(const std::uint64_t column,
                                const std::string& name,
                                const std::string& value) {
  data_.insert_column(column, name, value);
}

void CsvViewData::rename_column(const std::string& column, const std::string& name) {
  data_.rename_column(column, name);
}

void CsvViewData::delete_column(const std::string& column) {
  data_.delete_column(column);
}

void CsvViewData::keep_original_path() {
  data_.keep_original_path();
}

bool CsvViewData::source_changed() const {
  return data_.source_changed();
}

bool CsvViewData::reload_if_changed() {
  return data_.reload_if_changed();
}

bool CsvViewData::recover_renamed_source() {
  return data_.recover_renamed_source();
}

void CsvViewData::reset() {
  data_.reset();
}

void CsvViewData::save(const std::vector<std::string>& columns) {
  data_.save(columns);
}

}  // namespace csvzall::pipeline::commands
