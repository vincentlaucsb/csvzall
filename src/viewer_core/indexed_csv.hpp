#pragma once

#include <array>

#include <csv.hpp>
#include <csv_document.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace csvzall::viewer {

csv::CSVFormat InferSampleFormat(const std::string& sample, bool complete, csv::CSVFormat format);

struct CsvColumnDescriptor {
  std::string id;
  std::string name;
  bool added = false;
  bool generated = false;
};

struct CsvRowChanges {
  bool inserted;
  std::vector<std::string> columns;
  std::vector<std::string> column_ids;
};

// The cells and their field views are valid during the callback.
// Visitors may inspect the current viewer but must not mutate it.
using CsvRowVisitor = std::function<void(std::uint64_t row_id,
                                         std::span<const std::string_view> cells)>;

struct CsvSortedPage {
  // Logical row positions used by edit operations, independent of page order.
  std::vector<std::uint64_t> row_ids;
  std::vector<std::vector<std::string>> rows;
};

class CsvIndexedFile {
 public:
  static CsvIndexedFile Open(
      const std::string& input_path,
      csv::CSVFormat format,
      std::function<void(const std::string&)> verbose = {});

  [[nodiscard]] const std::string& input_path() const;
  [[nodiscard]] const std::string& file_name() const;
  [[nodiscard]] const std::vector<std::string>& headers() const;
  [[nodiscard]] std::uint64_t row_count() const;
  [[nodiscard]] bool index_complete() const;
  void advance_index();
  void finish_index();
  [[nodiscard]] const std::vector<std::string>& column_ids() const;
  [[nodiscard]] const std::vector<bool>& generated_columns() const;
  [[nodiscard]] bool has_column(const std::string& column) const;
  [[nodiscard]] std::uint64_t file_size() const;
  [[nodiscard]] std::string delimiter() const;
  [[nodiscard]] std::string quote() const;
  [[nodiscard]] bool has_headers() const;
  [[nodiscard]] const std::string& headers_disabled_reason() const;
  [[nodiscard]] bool has_bom() const;
  void set_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers);
  void read_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers);

  std::uint64_t visit_rows(std::uint64_t offset, std::uint64_t limit,
                           const CsvRowVisitor& visit) const;
  std::uint64_t visit_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                  const std::string& column, bool descending,
                                  const CsvRowVisitor& visit);
  [[nodiscard]] std::vector<std::vector<std::string>> read_rows(
      std::uint64_t offset,
      std::uint64_t limit) const;
  [[nodiscard]] CsvSortedPage read_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                              const std::string& column, bool descending);

  [[nodiscard]] CsvRowChanges row_changes(std::uint64_t row) const;
  bool edit_cell(std::uint64_t row, const std::string& column, const std::string& value);
  void delete_row(std::uint64_t row);
  void insert_row(std::uint64_t row, const std::vector<std::string>& values);
  void append_row(const std::vector<std::string>& values);
  void swap_rows(std::uint64_t first, std::uint64_t second);
  void insert_column(std::uint64_t column, const std::string& name, const std::string& value);
  void rename_column(const std::string& column, const std::string& name);
  void delete_column(const std::string& column);
  void keep_original_path();
  bool recover_renamed_source();
  [[nodiscard]] bool source_changed() const;
  [[nodiscard]] bool modified() const { return modified_; }
  bool reload_if_changed();
  void reset();
  void save(const std::vector<std::string>& columns = {});
  void write_save_file(const std::filesystem::path& path, const std::vector<std::string>& columns = {});
  void commit_save_file(const std::filesystem::path& path);
  void discard_save_file();

 private:
  struct SortIndex {
    std::string column;
    bool descending;
    std::vector<std::uint64_t> row_ids;
  };

  [[nodiscard]] SortIndex build_sort_index(const std::string& column, bool descending) const;
  void mark_modified();
  // Only edited rows need UI metadata. Document owns the actual cell values.
  struct Draft {
    bool inserted = false;
    std::unordered_map<std::string, std::string> originals;
    // A header converted into a data row can be narrower than the schema.
    std::vector<std::string> missing;
  };
  void shift_drafts(std::uint64_t row, bool inserting);
  void restore_empty_columns();
  void remember_first_boundary();
  [[nodiscard]] std::string source_newline() const;
  void visit_page(const std::vector<csv::CSVRow>& rows, std::uint64_t offset,
                  std::span<const std::uint64_t> row_ids, const CsvRowVisitor& visit) const;
  [[nodiscard]] std::size_t column_index(const std::string& column) const;
  void refresh_headers();
  [[nodiscard]] std::vector<CsvColumnDescriptor> ordered_columns(
      const std::vector<std::string>& names) const;
  void reload();
  void relabel_columns(const std::vector<std::string>& names);
  void add_discovered_columns();
  void advance_index(std::size_t batch);
  std::string next_column_id();

  std::string input_path_;
  std::string file_name_;
  std::vector<std::string> headers_;
  std::vector<CsvColumnDescriptor> columns_;
  std::map<std::uint64_t, Draft> drafts_;
  std::vector<std::string> column_ids_;
  std::vector<bool> generated_columns_;
  std::optional<csv::Document> editor_;
  std::size_t next_column_id_ = 0;
  std::string column_id_prefix_ = "@csvzall:";
  std::optional<std::filesystem::path> prepared_path_;
  std::vector<CsvColumnDescriptor> prepared_columns_;
  std::unique_ptr<csv::Document> prepared_editor_;
  std::vector<std::string> prepared_header_;
  bool source_has_headers_ = true;
  std::vector<std::string> source_header_;
  std::optional<SortIndex> sort_index_;
  std::uint64_t file_size_ = 0;
  std::filesystem::file_time_type source_mtime_{};
  std::array<std::uint64_t, 4> source_identity_{};
  csv::CSVFormat format_;
  csv::CSVFormat output_format_;
  bool has_headers_ = true;
  bool has_bom_ = false;
  bool modified_ = false;
  bool allow_rename_recovery_ = true;
  std::uint64_t first_boundary_ = 0;
};

enum class CsvViewDataMode {
  Paged,
};

class CsvViewData {
 public:
  static CsvViewData Open(
      const std::string& input_path,
      csv::CSVFormat format,
      std::function<void(const std::string&)> verbose = {});

  [[nodiscard]] CsvViewDataMode mode() const;
  [[nodiscard]] std::string_view mode_name() const;
  [[nodiscard]] const std::string& input_path() const;
  [[nodiscard]] const std::string& file_name() const;
  [[nodiscard]] const std::vector<std::string>& headers() const;
  [[nodiscard]] std::uint64_t row_count() const;
  [[nodiscard]] bool index_complete() const;
  void advance_index();
  void finish_index();
  [[nodiscard]] const std::vector<std::string>& column_ids() const;
  [[nodiscard]] const std::vector<bool>& generated_columns() const;
  [[nodiscard]] bool has_column(const std::string& column) const;
  [[nodiscard]] std::uint64_t file_size() const;
  [[nodiscard]] std::string delimiter() const;
  [[nodiscard]] std::string quote() const;
  [[nodiscard]] bool has_headers() const;
  [[nodiscard]] const std::string& headers_disabled_reason() const;
  [[nodiscard]] bool has_bom() const;
  void set_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers);
  void read_csv_options(const std::string& delimiter, const std::string& quote, bool has_headers);

  std::uint64_t visit_rows(std::uint64_t offset, std::uint64_t limit,
                           const CsvRowVisitor& visit) const;
  std::uint64_t visit_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                  const std::string& column, bool descending,
                                  const CsvRowVisitor& visit);
  [[nodiscard]] std::vector<std::vector<std::string>> read_rows(
      std::uint64_t offset,
      std::uint64_t limit) const;
  [[nodiscard]] CsvSortedPage read_sorted_rows(std::uint64_t offset, std::uint64_t limit,
                                              const std::string& column, bool descending);

  [[nodiscard]] CsvRowChanges row_changes(std::uint64_t row) const;
  bool edit_cell(std::uint64_t row, const std::string& column, const std::string& value);
  void delete_row(std::uint64_t row);
  void insert_row(std::uint64_t row, const std::vector<std::string>& values);
  void append_row(const std::vector<std::string>& values);
  void swap_rows(std::uint64_t first, std::uint64_t second);
  void insert_column(std::uint64_t column, const std::string& name, const std::string& value);
  void rename_column(const std::string& column, const std::string& name);
  void delete_column(const std::string& column);
  void keep_original_path();
  bool recover_renamed_source();
  [[nodiscard]] bool source_changed() const;
  [[nodiscard]] bool modified() const { return data_.modified(); }
  bool reload_if_changed();
  void reset();
  void save(const std::vector<std::string>& columns = {});
  void write_save_file(const std::string& path);
  void commit_save_file(const std::string& path);
  void discard_save_file();

 private:
  explicit CsvViewData(CsvIndexedFile indexed);

  CsvIndexedFile data_;
};

}  // namespace csvzall::viewer
