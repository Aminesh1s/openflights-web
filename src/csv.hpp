// csv.hpp - Small CSV helpers for reading the OpenFlights .dat files and for
// writing CSV reports.
#pragma once

#include <cstdlib>
#include <string>
#include <vector>

namespace csv {

// Splits one CSV line into fields. Handles quoted fields, commas inside
// quotes and doubled quotes ("") as an escaped quote.
inline std::vector<std::string> parseLine(const std::string& line) {
    std::vector<std::string> fields;
    std::string current;
    bool inQuotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    current += '"';
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                current += c;
            }
        } else if (c == '"') {
            inQuotes = true;
        } else if (c == ',') {
            fields.push_back(current);
            current.clear();
        } else if (c != '\r' && c != '\n') {
            current += c;
        }
    }
    fields.push_back(current);
    return fields;
}

// OpenFlights writes missing values as \N.
inline std::string nullable(const std::string& s) {
    return s == "\\N" ? std::string() : s;
}

inline int toInt(const std::string& s, int fallback = -1) {
    if (s.empty() || s == "\\N") return fallback;
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return (end == s.c_str()) ? fallback : static_cast<int>(v);
}

inline double toDouble(const std::string& s, double fallback = 0.0) {
    if (s.empty() || s == "\\N") return fallback;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return (end == s.c_str()) ? fallback : v;
}

// Quotes a value for CSV output when needed.
inline std::string escape(const std::string& s) {
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

// Builds a CSV document one row at a time.
class Writer {
public:
    Writer& row(const std::vector<std::string>& cells) {
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (i) out_ += ',';
            out_ += escape(cells[i]);
        }
        out_ += "\r\n";
        return *this;
    }
    const std::string& str() const { return out_; }

private:
    std::string out_;
};

}  // namespace csv
