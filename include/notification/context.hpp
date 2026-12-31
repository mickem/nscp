// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// The context of a notification: what the machine looked like when the check
// failed, as small tables (the processes using the most CPU, the services in
// trouble, ...). A client that has such tables hands them to
// notification::build_document(), which puts them in the document as
// `context` for the templates to print.
//
// The tables come from the agent's diagnostics, whose size the sender of a
// mail does not decide, so they are cut to what a mail can carry before they
// reach the document - cap_context() - and what was cut is said: a table
// that lost rows knows how many (`more`), and a context that lost tables,
// columns or rows to the size cap says so (`truncated`).
//
// Free of everything but the standard library: the cutting is a pure function
// from one table model to another, and is tested as one.

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace notification {

struct context_table {
  // The section's name ("processes.top_cpu") and what a person reads above
  // the table.
  std::string name;
  std::string title;
  std::vector<std::string> columns;
  // Every row as wide as `columns`.
  std::vector<std::vector<std::string> > rows;
  // Rows the caps left out; 0 for none.
  std::size_t more = 0;
};

struct context {
  // When the tables were taken, as the document's `time` is spelled; empty
  // when not known.
  std::string captured;
  std::vector<context_table> tables;
  // Whether tables or columns were dropped, or the size cap was reached.
  bool truncated = false;

  bool empty() const { return tables.empty(); }
};

// What one mail carries at most. Constants rather than settings: they bound
// what a mail costs to build and to send, whatever the diagnostics hold.
struct context_limits {
  std::size_t tables = 10;
  std::size_t rows = 20;
  std::size_t columns = 12;
  // Per cell, the "..." of a cut one included.
  std::size_t cell_bytes = 200;
  // For the whole context, counted as context_detail::cell_cost() and its
  // neighbours count it: an estimate of what the built-in mail prints.
  std::size_t total_bytes = 64 * 1024;
};

namespace context_detail {

// The longest prefix of `text` of at most `bytes` bytes that does not end
// inside a UTF-8 character.
inline std::string utf8_prefix(const std::string &text, const std::size_t bytes) {
  if (text.size() <= bytes) return text;
  std::size_t end = bytes;
  // 10xxxxxx is a continuation byte: the character it belongs to started
  // earlier and does not fit.
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return text.substr(0, end);
}

// One cell as a mail prints it: on one line - a line break or a tab inside a
// cell would break the table it is in - and of at most `bytes` bytes, the
// "..." that says it was cut included.
inline std::string cell_text(const std::string &text, const std::size_t bytes) {
  static const std::string ellipsis = "...";
  std::string out = text.size() > bytes ? utf8_prefix(text, bytes > ellipsis.size() ? bytes - ellipsis.size() : 0) + ellipsis : text;
  for (char &c : out) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F) c = ' ';
  }
  return out;
}

// The bytes a value takes once the HTML template has escaped it.
inline std::size_t escaped_size(const std::string &text) {
  std::size_t n = 0;
  for (const char c : text) {
    switch (c) {
      case '&':
        n += 5;
        break;
      case '<':
      case '>':
        n += 4;
        break;
      case '"':
        n += 6;
        break;
      case '\'':
        n += 5;
        break;
      default:
        n += 1;
    }
  }
  return n;
}

// What a cell costs: its text as HTML, or the width the text table pads a
// short one to, whichever is more, and the markup around it.
static const std::size_t cell_overhead = 48;
static const std::size_t text_column_width = 32;
static const std::size_t row_overhead = 16;
static const std::size_t table_overhead = 512;

inline std::size_t cell_cost(const std::string &text) {
  const std::size_t size = escaped_size(text);
  return (size < text_column_width ? text_column_width : size) + cell_overhead;
}

inline std::size_t row_cost(const std::vector<std::string> &row) {
  std::size_t n = row_overhead;
  for (const std::string &cell : row) n += cell_cost(cell);
  return n;
}

// How many characters a cell is wide, for padding: UTF-8 characters, not
// bytes.
inline std::size_t width(const std::string &text) {
  std::size_t n = 0;
  for (const char c : text) {
    if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
  }
  return n;
}

}  // namespace context_detail

// `in` cut to `limits`. Tables beyond the first `tables` are dropped, columns
// beyond the first `columns` with their cells, rows beyond the first `rows`,
// and every cell, name and title is one line of at most `cell_bytes`. Rows
// are then taken, table by table, for as long as `total_bytes` lasts; the
// table that runs out keeps the rows it has, and the ones after it are
// dropped.
inline context cap_context(const context &in, const context_limits &limits = context_limits()) {
  using context_detail::cell_text;
  context out;
  out.captured = cell_text(in.captured, limits.cell_bytes);
  out.truncated = in.truncated;
  std::size_t used = 0;
  for (const context_table &source : in.tables) {
    if (out.tables.size() >= limits.tables) {
      out.truncated = true;
      break;
    }
    context_table table;
    table.name = cell_text(source.name, limits.cell_bytes);
    table.title = cell_text(source.title, limits.cell_bytes);
    table.more = source.more;
    const std::size_t columns = source.columns.size() < limits.columns ? source.columns.size() : limits.columns;
    if (columns < source.columns.size()) out.truncated = true;
    for (std::size_t i = 0; i < columns; ++i) table.columns.push_back(cell_text(source.columns[i], limits.cell_bytes));

    used += context_detail::table_overhead + context_detail::escaped_size(table.name) + context_detail::escaped_size(table.title) +
            context_detail::row_cost(table.columns);
    if (used > limits.total_bytes) {
      out.truncated = true;
      break;
    }
    bool full = false;
    // A table without columns has nothing to print a row with.
    for (std::size_t r = 0; columns > 0 && r < source.rows.size(); ++r) {
      if (r >= limits.rows) {
        table.more += source.rows.size() - r;
        break;
      }
      std::vector<std::string> row;
      for (std::size_t i = 0; i < columns; ++i) row.push_back(i < source.rows[r].size() ? cell_text(source.rows[r][i], limits.cell_bytes) : std::string());
      const std::size_t cost = context_detail::row_cost(row);
      if (used + cost > limits.total_bytes) {
        table.more += source.rows.size() - r;
        full = true;
        break;
      }
      used += cost;
      table.rows.push_back(std::move(row));
    }
    out.tables.push_back(std::move(table));
    if (full) {
      out.truncated = true;
      break;
    }
  }
  return out;
}

// A table as plain text: the column names, then a line per row, each indented
// by `indent`. A column is padded to its widest cell, but to no more than
// context_detail::text_column_width - a longer cell pushes the rest of its
// own line out rather than the whole column - and nothing follows the last
// cell. A table without rows says so.
inline std::string context_table_text(const context_table &table, const std::string &indent = "  ") {
  if (table.rows.empty()) return indent + "(no rows)";
  std::vector<std::size_t> widths(table.columns.size(), 0);
  const auto measure = [&widths](const std::vector<std::string> &row) {
    for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i) {
      const std::size_t w = context_detail::width(row[i]);
      if (w > widths[i]) widths[i] = w;
    }
  };
  measure(table.columns);
  for (const std::vector<std::string> &row : table.rows) measure(row);
  for (std::size_t &w : widths) {
    if (w > context_detail::text_column_width) w = context_detail::text_column_width;
  }
  std::string out;
  const auto print = [&](const std::vector<std::string> &row) {
    std::string line = indent;
    for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i) {
      line += row[i];
      if (i + 1 >= row.size() || i + 1 >= widths.size()) break;
      const std::size_t w = context_detail::width(row[i]);
      line += std::string((w < widths[i] ? widths[i] - w : 0) + 2, ' ');
    }
    // An empty last cell leaves the blanks before it at the end of the line.
    const std::string::size_type last = line.find_last_not_of(' ');
    line.erase(last == std::string::npos ? 0 : last + 1);
    if (!out.empty()) out += "\n";
    out += line;
  };
  print(table.columns);
  for (const std::vector<std::string> &row : table.rows) print(row);
  return out;
}

}  // namespace notification
