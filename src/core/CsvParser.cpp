#include "CsvParser.h"

#include <algorithm>

namespace pos::core {
namespace {

// Removes a UTF-8 BOM if present (Excel writes one).
void strip_bom(std::string& line) {
    if (line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF)
        line.erase(0, 3);
}

// Splits one logical record, which may span physical lines when a field is
// quoted and contains line breaks. Returns false on an unterminated quote.
// `record_line` is the record's own starting line, used in error messages.
bool read_record(const std::string& text, std::size_t& pos, std::size_t& line_no,
                 std::size_t record_line, std::vector<std::string>& fields,
                 std::string& error) {
    fields.clear();
    std::string field;
    bool in_quotes = false;

    for (;;) {
        if (pos >= text.size()) {
            if (in_quotes) {
                error = "unterminated quote starting on line " + std::to_string(record_line);
                return false;
            }
            fields.push_back(field);
            return true;
        }
        const char c = text[pos];

        if (in_quotes) {
            if (c == '"') {
                if (pos + 1 < text.size() && text[pos + 1] == '"') {
                    field.push_back('"');   // "" -> "
                    pos += 2;
                } else {
                    in_quotes = false;
                    ++pos;
                }
            } else {
                if (c == '\n') ++line_no;
                field.push_back(c);
                ++pos;
            }
            continue;
        }

        if (c == '"' && field.empty()) {
            in_quotes = true;
            ++pos;
        } else if (c == ',') {
            fields.push_back(field);
            field.clear();
            ++pos;
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && pos + 1 < text.size() && text[pos + 1] == '\n') ++pos;
            ++pos;
            ++line_no;
            fields.push_back(field);
            return true;
        } else {
            field.push_back(c);
            ++pos;
        }
    }
}

} // namespace

CsvDocument parse_csv(const std::string& text) {
    CsvDocument doc;
    std::size_t pos = 0;
    std::size_t line_no = 1;
    bool first = true;

    while (pos < text.size()) {
        std::vector<std::string> fields;
        const std::size_t record_line = line_no;
        const std::size_t start = pos;
        if (!read_record(text, pos, line_no, record_line, fields, doc.error)) return doc;

        // Only a physically blank line (no characters before its terminator)
        // is skipped; a "," or quoted "" record is real data and kept so the
        // validator can report its missing fields.
        if (!first && fields.size() == 1 && fields[0].empty()) {
            const std::size_t end = std::min(pos, text.size());
            bool blank = true;
            for (std::size_t i = start; i < end; ++i)
                if (text[i] != '\r' && text[i] != '\n') { blank = false; break; }
            if (blank) continue;
        }

        if (first) {
            strip_bom(fields[0]);
            doc.header = fields;
            first = false;
        } else {
            doc.rows.push_back({fields, record_line});
        }
    }
    return doc;
}

} // namespace pos::core
