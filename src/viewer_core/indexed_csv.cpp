#include "indexed_csv.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <numeric>
#include <random>
#include <ranges>
#include <sstream>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <sys/stat.h>
#endif

namespace csvzall::viewer {

namespace {

constexpr std::uint64_t kRowsPerPage = 500;

std::uint64_t GetFileSize(const std::string& input_path) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(input_path, ec);
  if (ec) {
    throw std::runtime_error("unable to stat input file: " + input_path);
  }
  return static_cast<std::uint64_t>(size);
}

std::filesystem::file_time_type GetFileMtime(const std::string& input_path) {
  std::error_code ec;
  const auto mtime = std::filesystem::last_write_time(input_path, ec);
  if (ec) {
    throw std::runtime_error("unable to stat input file mtime: " + input_path);
  }
  return mtime;
}

// A Sync client can preserve the previous modification time when replacing CSV bytes.
std::array<std::uint64_t, 4> GetSourceIdentity(const std::string& path) {
#ifdef _WIN32
  const HANDLE handle = CreateFileW(std::filesystem::path(path).c_str(), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("unable to identify CSV source: " + path);
  BY_HANDLE_FILE_INFORMATION identity{};
  FILE_BASIC_INFO times{};
  const bool read = GetFileInformationByHandle(handle, &identity) &&
      GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof(times));
  CloseHandle(handle);
  if (!read) throw std::runtime_error("unable to identify CSV source: " + path);
  return {identity.dwVolumeSerialNumber, identity.nFileIndexHigh, identity.nFileIndexLow,
          static_cast<std::uint64_t>(times.ChangeTime.QuadPart)};
#elif defined(__EMSCRIPTEN__)
  (void)path;
  return {};
#else
  struct stat identity{};
  if (stat(path.c_str(), &identity) != 0) throw std::runtime_error("unable to identify CSV source: " + path);
#ifdef __APPLE__
  const auto changed = identity.st_ctimespec;
#else
  const auto changed = identity.st_ctim;
#endif
  return {static_cast<std::uint64_t>(identity.st_dev), static_cast<std::uint64_t>(identity.st_ino),
          static_cast<std::uint64_t>(changed.tv_sec), static_cast<std::uint64_t>(changed.tv_nsec)};
#endif
}

bool FileExists(const std::string& input_path) {
  std::error_code ec;
  return std::filesystem::exists(input_path, ec);
}

bool RecoverRenamedSource(std::string& input_path,
                          std::string& file_name,
                          const std::uint64_t source_size,
                          const std::filesystem::file_time_type source_mtime) {
  if (FileExists(input_path)) {
    return false;
  }

  const auto original = std::filesystem::path(input_path);
  auto parent = original.parent_path();
  if (parent.empty()) {
    parent = ".";
  }

  std::error_code ec;
  if (!std::filesystem::exists(parent, ec)) {
    throw std::runtime_error("source file no longer exists: " + input_path);
  }

  std::vector<std::filesystem::path> matches;
  std::filesystem::directory_iterator entries(parent, ec);
  if (ec) {
    throw std::runtime_error("unable to scan source directory after rename: " + parent.string());
  }

  for (const auto& entry : entries) {
    std::error_code entry_ec;
    if (!entry.is_regular_file(entry_ec) || entry_ec) {
      continue;
    }
    const auto size = entry.file_size(entry_ec);
    if (entry_ec || static_cast<std::uint64_t>(size) != source_size) {
      continue;
    }
    const auto mtime = entry.last_write_time(entry_ec);
    if (entry_ec || mtime != source_mtime) {
      continue;
    }
    matches.push_back(entry.path());
  }

  if (matches.empty()) {
    throw std::runtime_error("source file no longer exists: " + input_path);
  }
  if (matches.size() > 1) {
    throw std::runtime_error(
        "source file was renamed, but the new path is ambiguous; reopen the viewer");
  }

  input_path = matches.front().string();
  file_name = matches.front().filename().string();
  return true;
}

void RequireNonEmptyCsvFile(const std::uint64_t file_size) {
  if (file_size == 0) {
    throw std::runtime_error(
        "CSV file is empty. Add a header row first, for example: column");
  }
}

std::vector<std::string> ColumnNames(const std::vector<CsvColumnDescriptor>& columns) {
  std::vector<std::string> names;
  names.reserve(columns.size());
  for (const auto& column : columns) {
    names.push_back(column.name);
  }
  return names;
}

std::vector<std::string> SyntheticHeaders(const std::size_t count) {
  std::vector<std::string> names;
  for (std::size_t i = 0; i < count; ++i) {
    std::string name;
    for (auto n = i + 1; n != 0; n = (n - 1) / 26) {
      name.insert(name.begin(), static_cast<char>('A' + (n - 1) % 26));
    }
    names.push_back(std::move(name));
  }
  return names;
}

// csv-parser's DelimWriter fixes delimiter and quote at compile time. Viewer
// conversion needs runtime characters, while still escaping fields losslessly.
void WriteRow(std::ostream& output, const auto& values,
              const csv::CSVFormat& format, const std::string& newline,
              bool at_file_start) {
  const auto delimiter = format.get_delim();
  const auto quote = format.get_quote_char();
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i != 0) output.put(delimiter);
    const std::string_view value = values[i];
    const bool needs_quote = value.find(delimiter) != std::string_view::npos ||
        value.find_first_of("\r\n") != std::string_view::npos ||
        (format.is_quoting_enabled() && value.find(quote) != std::string_view::npos) ||
        (values.size() == 1 && value.empty()) ||
        (at_file_start && i == 0 && value.starts_with("\xEF\xBB\xBF"));
    if (needs_quote && !format.is_quoting_enabled()) {
      throw std::runtime_error("This value requires quoting; choose a quoting character in Options.");
    }
    if (needs_quote) output.put(quote);
    for (const auto c : value) {
      if (needs_quote && c == quote) output.put(quote);
      output.put(c);
    }
    if (needs_quote) output.put(quote);
  }
  output << newline;
}

csv::CSVFormat WithDialect(csv::CSVFormat format, const std::string& delimiter, const std::string& quote) {
  const auto valid_char = [](const std::string& value) {
    return value.size() == 1 && (value[0] == '\t' || (value[0] >= ' ' && value[0] <= '~'));
  };
  if (!valid_char(delimiter) || (!quote.empty() && !valid_char(quote))) {
    throw std::runtime_error("Delimiter and quote must be single ASCII characters (or no quote).");
  }
  if (!quote.empty() && delimiter == quote) {
    throw std::runtime_error("Delimiter and quoting character must differ.");
  }
  // CSVFormat validates its stored quote even when quoting is disabled. A
  // temporary unused delimiter allows swapping delimiter and quote safely.
  format.delimiter('\x1f').quote(quote.empty() ? '\0' : quote[0]);
  format.delimiter(delimiter[0]).quote(!quote.empty());
  return format;
}

// Ragged samples can make the generic consistency heuristic pick an absent
// delimiter and collapse a delimited file into one column. Only reconsider a
// one-field result when the first record and another record provide evidence.
csv::CSVFormat InferViewerDelimiter(const std::string& path, csv::CSVFormat format) {
  const auto candidates = format.get_possible_delims();
  if (candidates.size() <= 1) return format;
  std::ifstream input(path, std::ios::binary);
  std::string sample(256 * 1024, '\0');
  input.read(sample.data(), static_cast<std::streamsize>(sample.size()));
  sample.resize(static_cast<std::size_t>(input.gcount()));
  try {
    std::stringstream guessed_stream(sample);
    auto probe_format = format;
    probe_format.no_header();
    csv::CSVReader guessed(guessed_stream, probe_format);
    bool has_records = false;
    for (const auto& row : guessed) {
      has_records = true;
      if (row.size() > 1) return format;
    }
    if (!has_records) return format;
    std::size_t best_width = 1;
    char best_delimiter = guessed.get_format().get_delim();
    for (const auto candidate : candidates) {
      auto candidate_format = probe_format;
      candidate_format.delimiter(candidate);
      std::stringstream stream(sample);
      csv::CSVReader reader(stream, candidate_format);
      auto row = reader.begin();
      if (row == reader.end() || row->size() <= best_width) continue;
      const auto first_width = row->size();
      for (int count = 0; ++row != reader.end() && count < 16; ++count) {
        if (row->size() > 1) { best_width = first_width; best_delimiter = candidate; break; }
      }
    }
    if (best_width > 1) format.delimiter(best_delimiter);
  } catch (const std::exception&) {
    // Leave ambiguous/truncated samples to the existing parser inference.
  }
  return format;
}

csv::CSVFormat InferViewerQuote(const std::string& path, csv::CSVFormat format) {
  if (!format.is_quoting_enabled() || format.get_quote_char() != '"') return format;
  // csv-parser accepts configurable quote characters. Resolve the common single
  // quote dialect from complete quoted fields in a bounded sample, retaining
  // double quotes when there is no evidence or the sample is ambiguous.
  std::ifstream input(path, std::ios::binary);
  std::string sample(256 * 1024, '\0');
  input.read(sample.data(), static_cast<std::streamsize>(sample.size()));
  sample.resize(static_cast<std::size_t>(input.gcount()));
  char delimiter;
  try {
    std::stringstream stream(sample);
    csv::CSVReader probe(stream, format);
    delimiter = probe.get_format().get_delim();
  } catch (const std::exception&) {
    return format;
  }
  const auto boundary = [delimiter](char c) {
    return c == '\r' || c == '\n' || c == delimiter;
  };
  const auto evidence = [&](char quote, bool require_structure) {
    std::size_t count = 0;
    bool start = true;
    for (std::size_t i = sample.starts_with("\xEF\xBB\xBF") ? 3 : 0; i < sample.size(); ++i) {
      const auto c = sample[i];
      if (start && c == quote) {
        bool structural = false;
        for (++i; i < sample.size(); ++i) {
          if (sample[i] != quote) { structural = structural || boundary(sample[i]); continue; }
          if (i + 1 < sample.size() && sample[i + 1] == quote) { ++i; continue; }
          if ((i + 1 < sample.size() ? boundary(sample[i + 1]) : input.eof()) && (!require_structure || structural)) ++count;
          break;
        }
      }
      start = boundary(c);
    }
    return count;
  };
  if (evidence('"', false) == 0 && evidence('\'', true) > 0 && delimiter != '\'') format.quote('\'');
  return format;
}

std::string GenerateSaveToken() {
  std::random_device rd;
  std::uniform_int_distribution<unsigned int> dist(0, 255);
  static constexpr char hex[] = "0123456789abcdef";

  std::string token;
  token.reserve(32);
  for (int i = 0; i < 16; ++i) {
    const auto byte = dist(rd);
    token.push_back(hex[(byte >> 4) & 0x0f]);
    token.push_back(hex[byte & 0x0f]);
  }
  return token;
}

}  // namespace

CsvIndexedFile CsvIndexedFile::Open(
    const std::string& input_path,
    csv::CSVFormat format,
    std::function<void(const std::string&)> verbose) {
  if (input_path.empty() || input_path == "-") {
    throw std::runtime_error("stdin is not supported; pass a plain local CSV file path");
  }
  CsvIndexedFile indexed;
  indexed.input_path_ = input_path;
  indexed.file_name_ = std::filesystem::path(input_path).filename().string();

  RequireNonEmptyCsvFile(GetFileSize(input_path));
  indexed.format_ = InferViewerQuote(input_path, InferViewerDelimiter(input_path, std::move(format)));
  indexed.reload();

  if (verbose) {
    verbose("view: indexed " + std::to_string(indexed.row_count()) +
            " initial row offset(s) from " + input_path);
  }
  return indexed;
}

const std::string& CsvIndexedFile::input_path() const {
  return input_path_;
}

const std::string& CsvIndexedFile::file_name() const {
  return file_name_;
}

const std::vector<std::string>& CsvIndexedFile::headers() const {
  return headers_;
}

std::uint64_t CsvIndexedFile::row_count() const {
  return editor_->row_count();
}

bool CsvIndexedFile::index_complete() const {
  return editor_->complete();
}

void CsvIndexedFile::advance_index() {
  advance_index(4096);
}

void CsvIndexedFile::advance_index(std::size_t batch) {
  if (index_complete()) return;
  editor_->advance(batch);
  add_discovered_columns();
}

void CsvIndexedFile::finish_index() {
  while (!index_complete()) advance_index();
}

const std::vector<std::string>& CsvIndexedFile::column_ids() const { return column_ids_; }
const std::vector<bool>& CsvIndexedFile::generated_columns() const { return generated_columns_; }

std::uint64_t CsvIndexedFile::file_size() const {
  return file_size_;
}

std::string CsvIndexedFile::delimiter() const { return std::string(1, output_format_.get_delim()); }
std::string CsvIndexedFile::quote() const {
  return output_format_.is_quoting_enabled() ? std::string(1, output_format_.get_quote_char()) : "";
}
bool CsvIndexedFile::has_headers() const { return has_headers_; }
const std::string& CsvIndexedFile::headers_disabled_reason() const {
  static const std::string reason;
  return reason;
}
bool CsvIndexedFile::has_bom() const { return has_bom_; }

void CsvIndexedFile::relabel_columns(const std::vector<std::string>& names) {
  for (std::size_t i = 0; i < columns_.size(); ++i) columns_[i].name = names[i];
  refresh_headers();
}

std::string CsvIndexedFile::next_column_id() {
  return column_id_prefix_ + std::to_string(next_column_id_++);
}

void CsvIndexedFile::add_discovered_columns() {
  const auto width = editor_->column_count();
  if (width <= discovered_width_) return;
  const auto labels = SyntheticHeaders(width);
  for (auto i = discovered_width_; i < width; ++i) {
    const bool generated = !has_headers_ || i >= source_header_.size();
    const auto label = !has_headers_ ? labels[i] :
        generated ? "Column " + std::to_string(i + 1) : source_header_[i];
    columns_.push_back({next_column_id(), label, i, "", false, generated});
  }
  discovered_width_ = width;
  next_physical_index_ = width;
  refresh_headers();
}

void CsvIndexedFile::set_csv_options(const std::string& delimiter,
                                     const std::string& quote, const bool has_headers) {
  auto next_format = WithDialect(output_format_, delimiter, quote);
  if (delimiter == this->delimiter() && quote == this->quote() && has_headers == has_headers_) return;

  if (has_headers != has_headers_) {
    finish_index();
    if (!has_headers) {
      std::vector<std::string> values(next_physical_index_);
      std::size_t width = 0;
      for (const auto& column : columns_) {
        if (column.generated) continue;
        values[column.physical_index] = column.name;
        width = std::max(width, column.physical_index + 1);
      }
      values.resize(width);
      editor_->insert_row(0, values);
      relabel_columns(SyntheticHeaders(columns_.size()));
      for (auto& column : columns_) column.generated = true;
    } else {
      if (row_count() == 0) throw std::runtime_error("There is no first row to use as headers.");
      const auto first_row = editor_->read_row(0);
      std::vector<std::string_view> names;
      project_row(first_row, columns_, false, 0, names);
      editor_->erase_row(0);
      for (std::size_t i = 0; i < columns_.size(); ++i) {
        if (i < names.size()) columns_[i].name = names[i];
        else columns_[i].name = "Column " + std::to_string(i + 1);
        columns_[i].generated = i >= names.size();
      }
    }
    has_headers_ = has_headers;
    refresh_headers();
  }
  output_format_ = std::move(next_format);
  mark_modified();
}

void CsvIndexedFile::read_csv_options(const std::string& delimiter,
                                     const std::string& quote, bool has_headers) {
  if (modified_) throw std::runtime_error("Save or reset changes before changing the input dialect.");
  auto next_format = WithDialect(format_, delimiter, quote);
  next_format.header_row(has_headers ? 0 : -1);
  recover_renamed_source();
  CsvIndexedFile next;
  next.input_path_ = input_path_;
  next.file_name_ = file_name_;
  next.allow_rename_recovery_ = allow_rename_recovery_;
  next.format_ = std::move(next_format);
  next.columns_ = columns_;  // Retain the known width of an empty headerless file.
  next.reload();  // Explicit input characters must bypass automatic inference.
  *this = std::move(next);
}

void CsvIndexedFile::project_row(
    const csv::CSVRow& row, const std::vector<CsvColumnDescriptor>& columns, bool keep_missing,
    std::uint64_t row_id, std::vector<std::string_view>& values) const {
  const bool has_defaults = std::ranges::any_of(columns, &CsvColumnDescriptor::added);
  const bool track_fields = has_defaults || !keep_missing;
  const bool inserted = track_fields && editor_->is_inserted(row_id);
  const auto changes = track_fields && !inserted
      ? editor_->changed_columns(row_id) : std::vector<std::size_t>{};
  const auto original_width = !keep_missing && !changes.empty()
      ? editor_->read_original_row(row_id).size() : row.size();
  values.clear();
  values.reserve(columns.size());
  std::size_t width = 0;
  for (const auto& column : columns) {
    const auto physical = column.physical_index;
    const bool changed = std::ranges::binary_search(changes, physical);
    if (physical < row.size() && (physical < original_width || changed) &&
        (!column.added || inserted || changed)) {
      values.push_back(row[physical].get_sv());
      width = values.size();
    } else {
      values.push_back(column.default_value);
      if (column.added) width = values.size();
    }
  }
  if (!keep_missing) values.resize(width);
}

void CsvIndexedFile::visit_page(const std::vector<csv::CSVRow>& rows, std::uint64_t offset,
                                std::span<const std::uint64_t> row_ids,
                                const CsvRowVisitor& visit) const {
  bool direct = true;
  for (std::size_t i = 0; direct && i < columns_.size(); ++i) {
    direct = columns_[i].physical_index == i && !columns_[i].added;
  }
  std::vector<std::string_view> values;
  values.reserve(columns_.size());
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const auto& row = rows[i];
    const auto row_id = row_ids.empty() ? offset + i : row_ids[i];
    if (direct) {
      values.clear();
      for (const auto field : row.to_sv_range() | std::views::take(columns_.size())) {
        values.push_back(field);
      }
      values.resize(columns_.size());
    } else {
      project_row(row, columns_, true, row_id, values);
    }
    visit(row_id, values);
  }
}

std::uint64_t CsvIndexedFile::visit_rows(std::uint64_t offset, std::uint64_t limit,
                                         const CsvRowVisitor& visit) const {
  if (offset >= row_count() || limit == 0) return 0;
  const auto total = std::min(limit, row_count() - offset);
  std::uint64_t visited = 0;
  while (visited < total) {
    const auto count = std::min(kRowsPerPage, total - visited);
    const auto rows = editor_->read_rows(offset + visited, count);
    visit_page(rows, offset + visited, {}, visit);
    visited += rows.size();
    if (rows.size() < count) break;
  }
  return visited;
}

std::vector<std::vector<std::string>> CsvIndexedFile::read_rows(
    std::uint64_t offset, std::uint64_t limit) const {
  std::vector<std::vector<std::string>> result;
  if (offset < row_count()) result.reserve(std::min(limit, row_count() - offset));
  visit_rows(offset, limit, [&](std::uint64_t, std::span<const std::string_view> cells) {
    result.emplace_back(cells.begin(), cells.end());
  });
  return result;
}

CsvIndexedFile::SortIndex CsvIndexedFile::build_sort_index(const std::string& column,
                                                          bool descending) const {
  const auto& descriptor = columns_[column_index(column)];
  const auto physical = descriptor.physical_index;
  SortIndex index{column, descending, {}};
  index.row_ids.reserve(row_count());
  std::vector<std::uint64_t> inserted;
  std::vector<std::string> keys(row_count());
  for (std::uint64_t offset = 0; offset < row_count(); offset += kRowsPerPage) {
    const auto count = std::min(kRowsPerPage, row_count() - offset);
    const auto rows = editor_->read_original_rows(offset, count);
    if (rows.size() != count) {
      throw std::runtime_error("CSV changed while sorting");
    }
    for (std::size_t slot = 0; slot < rows.size(); ++slot) {
      const auto row_id = offset + slot;
      if (editor_->is_inserted(row_id)) {
        inserted.push_back(row_id);
      } else {
        index.row_ids.push_back(row_id);
        if (descriptor.added) {
          keys[row_id] = descriptor.default_value;
        } else if (physical < rows[slot].size()) {
          keys[row_id] = rows[slot][physical].get_sv();
        }
      }
    }
  }

  // A column with any non-numeric value sorts as text. Mixing numeric and
  // lexical comparisons within the same column would break transitivity. Draft
  // rows are excluded so their values cannot change the comparison before save.
  std::vector<long double> numbers(keys.size());
  const bool numeric = std::ranges::all_of(index.row_ids, [&](auto row_id) {
    const auto& key = keys[row_id];
    char* end = nullptr;
    const auto value = std::strtold(key.c_str(), &end);
    numbers[row_id] = value;
    return key.empty() || (end == key.c_str() + key.size() && std::isfinite(value));
  });

  std::stable_sort(index.row_ids.begin(), index.row_ids.end(), [&](auto first, auto second) {
    if (descending) std::swap(first, second);
    if (keys[first].empty() != keys[second].empty()) return keys[first].empty();
    return numeric ? numbers[first] < numbers[second] : keys[first] < keys[second];
  });
  index.row_ids.insert(index.row_ids.end(), inserted.begin(), inserted.end());
  return index;
}

std::uint64_t CsvIndexedFile::visit_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                                const std::string& column, bool descending,
                                                const CsvRowVisitor& visit) {
  finish_index();
  if (offset >= row_count() || limit == 0) return 0;
  if (!sort_index_ || sort_index_->column != column || sort_index_->descending != descending) {
    sort_index_ = build_sort_index(column, descending);
  }
  const auto count = std::min(limit, row_count() - offset);
  const auto sorted_ids = std::span(sort_index_->row_ids).subspan(offset, count);
  for (std::uint64_t batch = 0; batch < count; batch += kRowsPerPage) {
    const auto row_ids = sorted_ids.subspan(batch, std::min(kRowsPerPage, count - batch));
    std::vector<csv::CSVRow> page(row_ids.size());

    // Read adjacent source positions together, then visit held rows in view order.
    std::vector<std::size_t> slots(row_ids.size());
    std::iota(slots.begin(), slots.end(), std::size_t{0});
    std::ranges::sort(slots, {}, [&](auto slot) { return row_ids[slot]; });
    for (std::size_t start = 0; start < slots.size();) {
      const auto row_id = row_ids[slots[start]];
      auto end = start + 1;
      while (end < slots.size() && row_ids[slots[end]] == row_id + end - start) ++end;
      auto rows = editor_->read_rows(row_id, end - start);
      if (rows.size() != end - start) throw std::runtime_error("CSV changed while reading sorted rows");
      for (auto slot = start; slot < end; ++slot) {
        page[slots[slot]] = std::move(rows[slot - start]);
      }
      start = end;
    }
    visit_page(page, offset + batch, row_ids, visit);
  }
  return count;
}

CsvSortedPage CsvIndexedFile::read_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                             const std::string& column, bool descending) {
  CsvSortedPage page;
  visit_sorted_rows(offset, limit, column, descending,
                    [&](std::uint64_t row_id, std::span<const std::string_view> cells) {
    page.row_ids.push_back(row_id);
    page.rows.emplace_back(cells.begin(), cells.end());
  });
  return page;
}

void CsvIndexedFile::mark_modified() {
  sort_index_.reset();
  discard_save_file();
  modified_ = true;
}

std::size_t CsvIndexedFile::column_index(const std::string& column) const {
  if (const auto id = std::ranges::find(column_ids_, column); id != column_ids_.end()) {
    return static_cast<std::size_t>(id - column_ids_.begin());
  }
  const auto name = std::ranges::find(headers_, column);
  if (name == headers_.end()) throw std::runtime_error("unknown column: " + column);
  return static_cast<std::size_t>(name - headers_.begin());
}

bool CsvIndexedFile::has_column(const std::string& column) const {
  return std::ranges::find(column_ids_, column) != column_ids_.end() ||
      std::ranges::find(headers_, column) != headers_.end();
}

void CsvIndexedFile::refresh_headers() {
  headers_ = ColumnNames(columns_);
  column_ids_.clear();
  generated_columns_.clear();
  logical_position_by_physical_.assign(next_physical_index_, columns_.size());
  for (std::size_t i = 0; i < columns_.size(); ++i) {
    const auto& column = columns_[i];
    column_ids_.push_back(column.id);
    generated_columns_.push_back(column.generated);
    logical_position_by_physical_[column.physical_index] = i;
  }
}

std::vector<CsvColumnDescriptor> CsvIndexedFile::ordered_columns(
    const std::vector<std::string>& names) const {
  if (names.empty()) return columns_;
  if (names.size() != columns_.size()) {
    throw std::runtime_error("column order must include every column exactly once");
  }
  std::vector<bool> used(columns_.size());
  std::vector<CsvColumnDescriptor> ordered;
  ordered.reserve(columns_.size());
  for (const auto& name : names) {
    auto index = column_index(name);
    if (used[index]) {
      // Old clients submit labels rather than IDs, including duplicate blanks.
      const auto next = std::ranges::find_if(columns_, [&](const auto& column) {
        return column.name == name && !used[&column - columns_.data()];
      });
      if (next == columns_.end()) throw std::runtime_error("duplicate column in column order: " + name);
      index = static_cast<std::size_t>(next - columns_.begin());
    }
    used[index] = true;
    ordered.push_back(columns_[index]);
  }
  return ordered;
}

CsvRowChanges CsvIndexedFile::row_changes(std::uint64_t row) const {
  if (row >= row_count()) throw std::out_of_range("row index out of bounds");
  CsvRowChanges changes{editor_->is_inserted(row), {}, {}};
  for (const auto physical : editor_->changed_columns(row)) {
    if (physical >= logical_position_by_physical_.size()) continue;
    const auto position = logical_position_by_physical_[physical];
    if (position == columns_.size()) continue;
    const auto& column = columns_[position];
    if (column.added && !changes.inserted &&
        editor_->read_cell(row, physical) == column.default_value) continue;
    changes.columns.push_back(column.name);
    changes.column_ids.push_back(column.id);
  }
  return changes;
}

bool CsvIndexedFile::edit_cell(const std::uint64_t row,
                               const std::string& column,
                               const std::string& value) {
  const auto& descriptor = columns_[column_index(column)];
  if (row >= row_count()) throw std::out_of_range("row index out of bounds");
  const auto physical = descriptor.physical_index;
  const bool inserted = editor_->is_inserted(row);
  const bool added_default = descriptor.added && !inserted &&
      !std::ranges::binary_search(editor_->changed_columns(row), physical);
  const bool unchanged = added_default || physical >= editor_->field_count(row)
      ? value == descriptor.default_value : value == editor_->read_cell(row, physical);
  if (!unchanged) {
    editor_->set_cell(row, physical, value);
    discard_save_file();
    modified_ = true;
  }
  if (descriptor.added && !inserted) return value != descriptor.default_value;
  return std::ranges::binary_search(editor_->changed_columns(row), physical);
}

void CsvIndexedFile::delete_row(std::uint64_t row) {
  if (row >= row_count()) throw std::out_of_range("row index out of bounds");
  editor_->erase_row(row);
  mark_modified();
}

std::vector<std::string> CsvIndexedFile::physical_row(const std::vector<std::string>& values) const {
  if (values.size() != columns_.size()) {
    throw std::runtime_error("inserted row must match header shape");
  }
  std::vector<std::string> physical(next_physical_index_);
  for (std::size_t i = 0; i < columns_.size(); ++i) {
    physical[columns_[i].physical_index] = values[i];
  }
  return physical;
}

void CsvIndexedFile::insert_row(std::uint64_t row, const std::vector<std::string>& values) {
  if (row > row_count()) throw std::out_of_range("row index out of bounds");
  editor_->insert_row(row, physical_row(values));
  mark_modified();
}

void CsvIndexedFile::append_row(const std::vector<std::string>& values) {
  const auto physical = physical_row(values);
  finish_index();
  editor_->insert_row(row_count(), physical);
  mark_modified();
}

void CsvIndexedFile::swap_rows(std::uint64_t first, std::uint64_t second) {
  if (first >= row_count() || second >= row_count()) throw std::out_of_range("row index out of bounds");
  if (first == second) return;
  editor_->swap_rows(first, second);
  mark_modified();
}

void CsvIndexedFile::insert_column(std::uint64_t column, const std::string& name,
                                   const std::string& value) {
  if (has_headers_ && name.empty()) throw std::runtime_error("column name is required");
  if (has_headers_ && std::ranges::any_of(columns_, [&](const auto& column) {
    return !column.generated && column.name == name;
  })) {
    throw std::runtime_error("column already exists: " + name);
  }
  finish_index();
  if (column > columns_.size()) throw std::out_of_range("column index out of bounds");
  columns_.insert(columns_.begin() + static_cast<std::ptrdiff_t>(column),
                  {next_column_id(), name, next_physical_index_++, value, true, !has_headers_});
  if (!has_headers_) relabel_columns(SyntheticHeaders(columns_.size()));
  refresh_headers();
  mark_modified();
}

void CsvIndexedFile::rename_column(const std::string& column, const std::string& name) {
  if (!has_headers_) throw std::runtime_error("Synthetic column labels cannot be renamed.");
  if (name.empty()) throw std::runtime_error("column name is required");
  auto& descriptor = columns_[column_index(column)];
  if (!descriptor.generated && descriptor.name == name) return;
  if (std::ranges::any_of(columns_, [&](const auto& existing) {
    return &existing != &descriptor && !existing.generated && existing.name == name;
  })) {
    throw std::runtime_error("column already exists: " + name);
  }
  descriptor.name = name;
  descriptor.generated = false;
  refresh_headers();
  mark_modified();
}

void CsvIndexedFile::delete_column(const std::string& column) {
  finish_index();
  if (columns_.size() <= 1) throw std::runtime_error("cannot delete the last column");
  const auto index = column_index(column);
  columns_.erase(columns_.begin() + static_cast<std::ptrdiff_t>(index));
  if (!has_headers_) relabel_columns(SyntheticHeaders(columns_.size()));
  refresh_headers();
  mark_modified();
}

void CsvIndexedFile::keep_original_path() {
  allow_rename_recovery_ = false;
}

bool CsvIndexedFile::recover_renamed_source() {
  if (!allow_rename_recovery_) return false;
  auto path = input_path_;
  auto name = file_name_;
  if (!RecoverRenamedSource(path, name, file_size_, source_mtime_)) return false;
  editor_->rebind_source(path);
  input_path_ = std::move(path);
  file_name_ = std::move(name);
  return true;
}

void CsvIndexedFile::reload() {
  const auto known_columns = columns_;
  file_size_ = GetFileSize(input_path_);
  source_mtime_ = GetFileMtime(input_path_);
  source_identity_ = GetSourceIdentity(input_path_);
  editor_.emplace(input_path_, format_);
  has_headers_ = source_has_headers_ = format_.get_header() >= 0;
  has_bom_ = editor_->has_bom();
  const auto quote = editor_->quote();
  format_ = WithDialect(format_, std::string(1, editor_->delimiter()),
                        quote != '\0' ? std::string(1, quote) : "");
  format_.header_row(has_headers_ ? 0 : -1);
  output_format_ = format_;
  source_header_ = has_headers_ ? editor_->column_names() : std::vector<std::string>{};

  sort_index_.reset();
  prepared_path_.reset();
  prepared_editor_.reset();
  discovered_width_ = 0;
  next_physical_index_ = 0;
  next_column_id_ = 0;
  column_id_prefix_ = "@csvzall:";
  while (std::ranges::any_of(source_header_, [&](const auto& name) {
    return name.starts_with(column_id_prefix_);
  })) {
    column_id_prefix_ += ':';
  }
  columns_.clear();
  advance_index(kRowsPerPage);
  newline_ = editor_->newline();
  add_discovered_columns();

  // Deleting the last row of a headerless file retains its editable columns.
  if (columns_.empty() && !has_headers_ && !known_columns.empty()) {
    const auto labels = SyntheticHeaders(known_columns.size());
    for (std::size_t i = 0; i < labels.size(); ++i) {
      columns_.push_back({next_column_id(), labels[i], i, "", false, true});
    }
    discovered_width_ = next_physical_index_ = labels.size();
  }
  if (columns_.empty()) throw std::runtime_error("input appears to have no header row");
  refresh_headers();
  modified_ = false;
}

bool CsvIndexedFile::source_changed() const {
  return !FileExists(input_path_) ||
         GetFileSize(input_path_) != file_size_ ||
         GetFileMtime(input_path_) != source_mtime_ ||
         (!allow_rename_recovery_ && GetSourceIdentity(input_path_) != source_identity_);
}

bool CsvIndexedFile::reload_if_changed() {
  if (!source_changed()) return false;
  CsvIndexedFile updated;
  updated.input_path_ = input_path_;
  updated.file_name_ = file_name_;
  updated.allow_rename_recovery_ = allow_rename_recovery_;
  updated.format_ = format_;
  if (!has_headers_) updated.columns_ = columns_;
  updated.reload();
  if (updated.source_changed()) {
    throw std::runtime_error("source file changed during reload; try again");
  }
  *this = std::move(updated);
  return true;
}

void CsvIndexedFile::reset() {
  recover_renamed_source();
  CsvIndexedFile next;
  next.input_path_ = input_path_;
  next.file_name_ = file_name_;
  next.allow_rename_recovery_ = allow_rename_recovery_;
  next.format_ = format_;
  if (!source_has_headers_) next.columns_ = columns_;
  next.reload();
  *this = std::move(next);
}

void CsvIndexedFile::save(const std::vector<std::string>& columns) {
  recover_renamed_source();
  if (source_changed()) {
    throw std::runtime_error("source file changed externally; reload before saving");
  }

  const auto target = std::filesystem::path(input_path_);
  const auto temp = target.parent_path() /
      (target.filename().string() + ".csvzall-save-" + GenerateSaveToken() + ".tmp");
  try {
    write_save_file(temp, columns);
    if (source_changed()) {
      throw std::runtime_error("source file changed externally; reload before saving");
    }
    commit_save_file(temp);
  } catch (...) {
    discard_save_file();
    std::error_code ec;
    std::filesystem::remove(temp, ec);
    throw;
  }
}

void CsvIndexedFile::write_save_file(const std::filesystem::path& path,
                                    const std::vector<std::string>& columns) {
  auto requested = columns;
  finish_index();
  // An order captured before widening omits the newly discovered suffix.
  if (!requested.empty() && requested.size() < columns_.size() &&
      std::ranges::all_of(requested, [&](const auto& id) {
        const auto prefix = std::span(column_ids_).first(requested.size());
        return std::ranges::find(prefix, id) != prefix.end();
      }) &&
      std::ranges::all_of(std::span(columns_).subspan(requested.size()), [](const auto& column) {
        return column.generated && !column.added;
      })) {
    requested.insert(requested.end(), column_ids_.begin() + static_cast<std::ptrdiff_t>(requested.size()),
                     column_ids_.end());
  }
  auto save_columns = ordered_columns(requested);
  std::vector<std::string> header;
  if (has_headers_) {
    std::size_t width = 0;
    for (const auto& column : save_columns) {
      header.push_back(column.generated ? "" : column.name);
      if (!column.generated) width = header.size();
    }
    header.resize(width);
  }
  const auto destination = path.string();
  const bool same_dialect = format_.get_delim() == output_format_.get_delim() &&
      format_.get_quote_char() == output_format_.get_quote_char() &&
      format_.is_quoting_enabled() == output_format_.is_quoting_enabled();
  bool same_layout = save_columns.size() == discovered_width_ && editor_->column_count() <= discovered_width_;
  for (std::size_t i = 0; same_layout && i < save_columns.size(); ++i) {
    same_layout = !save_columns[i].added && save_columns[i].physical_index == i;
  }
  prepared_path_.reset();
  prepared_editor_.reset();
  if (same_layout && same_dialect && has_headers_ == source_has_headers_ && header == source_header_) {
    prepared_editor_ = editor_->write_and_open(destination);
  } else {
    std::ofstream output(path, std::ios::binary);
    if (!output) throw std::runtime_error("unable to open temporary save file: " + destination);
    if (has_bom_) output << "\xEF\xBB\xBF";
    if (has_headers_) WriteRow(output, header, output_format_, newline_, !has_bom_);
    std::vector<std::string_view> values;
    for (std::uint64_t offset = 0; offset < row_count(); offset += kRowsPerPage) {
      const auto rows = editor_->read_rows(offset, std::min(kRowsPerPage, row_count() - offset));
      for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto row_id = offset + i;
        project_row(rows[i], save_columns, false, row_id, values);
        WriteRow(output, values, output_format_, newline_, !has_bom_ && !has_headers_ && row_id == 0);
      }
    }
    output.close();
    if (!output) throw std::runtime_error("failed to write temporary save file: " + destination);
    auto saved_format = output_format_;
    saved_format.header_row(has_headers_ ? 0 : -1);
    prepared_editor_ = std::make_unique<csv::IndexedCSV>(destination, saved_format);
    while (!prepared_editor_->complete()) prepared_editor_->advance(4096);
  }
  prepared_columns_ = std::move(save_columns);
  prepared_path_ = path;
}

void CsvIndexedFile::commit_save_file(const std::filesystem::path& path) {
  if (prepared_path_ != path || !prepared_editor_) {
    throw std::runtime_error("the prepared CSV no longer matches the current edits");
  }
  prepared_editor_->rebind_source(input_path_);
#ifdef _WIN32
  if (!MoveFileExW(path.c_str(), std::filesystem::path(input_path_).c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    throw std::system_error(
        static_cast<int>(GetLastError()), std::system_category(), "failed to replace CSV file");
  }
#else
  std::filesystem::rename(path, input_path_);
#endif
  editor_ = std::move(*prepared_editor_);
  prepared_editor_.reset();
  prepared_path_.reset();
  file_size_ = GetFileSize(input_path_);
  source_mtime_ = GetFileMtime(input_path_);
  source_identity_ = GetSourceIdentity(input_path_);
  format_ = output_format_;
  format_.header_row(has_headers_ ? 0 : -1);
  source_has_headers_ = has_headers_;
  source_header_ = has_headers_ ? editor_->column_names() : std::vector<std::string>{};
  columns_ = std::move(prepared_columns_);
  discovered_width_ = next_physical_index_ = columns_.size();
  for (std::size_t i = 0; i < columns_.size(); ++i) {
    auto& column = columns_[i];
    column.physical_index = i;
    column.added = false;
    column.default_value.clear();
    column.generated = !has_headers_ || i >= source_header_.size();
    if (has_headers_) {
      column.name = column.generated ? "Column " + std::to_string(i + 1) : source_header_[i];
    }
  }
  if (!has_headers_) relabel_columns(SyntheticHeaders(columns_.size()));
  refresh_headers();
  sort_index_.reset();
  modified_ = false;
}

void CsvIndexedFile::discard_save_file() {
  prepared_path_.reset();
  prepared_editor_.reset();
  prepared_columns_.clear();
}

CsvViewData CsvViewData::Open(
    const std::string& input_path,
    csv::CSVFormat format,
    std::function<void(const std::string&)> verbose) {
  return CsvViewData(CsvIndexedFile::Open(input_path, std::move(format), std::move(verbose)));
}

CsvViewData::CsvViewData(CsvIndexedFile indexed)
    : data_(std::move(indexed)) {}

CsvViewDataMode CsvViewData::mode() const {
  return CsvViewDataMode::Paged;
}

std::string_view CsvViewData::mode_name() const {
  return "paged";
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

std::uint64_t CsvViewData::visit_rows(std::uint64_t offset, std::uint64_t limit,
                                      const CsvRowVisitor& visit) const {
  return data_.visit_rows(offset, limit, visit);
}

std::uint64_t CsvViewData::visit_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                             const std::string& column, bool descending,
                                             const CsvRowVisitor& visit) {
  return data_.visit_sorted_rows(offset, limit, column, descending, visit);
}

std::vector<std::vector<std::string>> CsvViewData::read_rows(
    const std::uint64_t offset,
    const std::uint64_t limit) const {
  return data_.read_rows(offset, limit);
}

CsvSortedPage CsvViewData::read_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                         const std::string& column, bool descending) {
  return data_.read_sorted_rows(offset, limit, column, descending);
}

CsvRowChanges CsvViewData::row_changes(std::uint64_t row) const {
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

bool CsvViewData::recover_renamed_source() {
  return data_.recover_renamed_source();
}

bool CsvViewData::source_changed() const {
  return data_.source_changed();
}

bool CsvViewData::reload_if_changed() {
  return data_.reload_if_changed();
}

void CsvViewData::reset() {
  data_.reset();
}

void CsvViewData::save(const std::vector<std::string>& columns) {
  data_.save(columns);
}

void CsvViewData::write_save_file(const std::string& path) {
  data_.write_save_file(path);
}

void CsvViewData::commit_save_file(const std::string& path) {
  data_.commit_save_file(path);
}

void CsvViewData::discard_save_file() {
  data_.discard_save_file();
}

}  // namespace csvzall::viewer
