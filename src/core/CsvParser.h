#pragma once

// Small, dependency-free CSV reader for the bulk import page.
//
// Supported: RFC-4180 quoting ("a,b" -> a,b), escaped quotes ("" -> "),
// LF or CRLF records, an optional UTF-8 BOM on the first record. The first
// record is the header. Errors are reported per record so the importer can
// show exactly which line is malformed instead of failing the whole file.

#include <cstddef>
#include <string>
#include <vector>

namespace pos::core {

struct CsvRecord {
    std::vector<std::string> fields;
    std::size_t              line = 0;   // 1-based physical line of the record start
};

struct CsvDocument {
    std::vector<std::string> header;
    std::vector<CsvRecord>   rows;
    std::string              error;      // non-empty when the file is malformed
};

// Parses `text`. Returns a document; `document.error` is set (and parsing
// stops at the offending record) when a quote is never closed.
CsvDocument parse_csv(const std::string& text);

} // namespace pos::core
