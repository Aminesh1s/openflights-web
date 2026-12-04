// json.hpp - A minimal streaming JSON writer (no external dependencies).
#pragma once

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

class JsonWriter {
public:
    JsonWriter& beginObject() { separate(); out_ += '{'; stack_.push_back(false); return *this; }
    JsonWriter& endObject()   { out_ += '}'; stack_.pop_back(); return *this; }
    JsonWriter& beginArray()  { separate(); out_ += '['; stack_.push_back(false); return *this; }
    JsonWriter& endArray()    { out_ += ']'; stack_.pop_back(); return *this; }

    JsonWriter& key(const std::string& k) {
        separate();
        appendString(k);
        out_ += ':';
        afterKey_ = true;
        return *this;
    }

    JsonWriter& value(const std::string& s) { separate(); appendString(s); return *this; }
    JsonWriter& value(const char* s)        { return value(std::string(s)); }
    JsonWriter& value(bool b)               { separate(); out_ += b ? "true" : "false"; return *this; }
    JsonWriter& value(int v)                { separate(); out_ += std::to_string(v); return *this; }
    JsonWriter& value(long long v)          { separate(); out_ += std::to_string(v); return *this; }
    JsonWriter& value(std::size_t v)        { separate(); out_ += std::to_string(v); return *this; }
    JsonWriter& value(double v) {
        separate();
        if (!std::isfinite(v)) { out_ += "null"; return *this; }
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.10g", v);
        out_ += buf;
        return *this;
    }
    JsonWriter& null() { separate(); out_ += "null"; return *this; }

    // Convenience: key + value in one call.
    template <typename T>
    JsonWriter& field(const std::string& k, const T& v) { key(k); return value(v); }

    const std::string& str() const { return out_; }

private:
    void separate() {
        if (afterKey_) { afterKey_ = false; return; }
        if (!stack_.empty()) {
            if (stack_.back()) out_ += ',';
            stack_.back() = true;
        }
    }

    void appendString(const std::string& s) {
        out_ += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"':  out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\n': out_ += "\\n"; break;
                case '\r': out_ += "\\r"; break;
                case '\t': out_ += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof buf, "\\u%04x", c);
                        out_ += buf;
                    } else {
                        out_ += static_cast<char>(c);
                    }
            }
        }
        out_ += '"';
    }

    std::string out_;
    std::vector<bool> stack_;  // per open container: "has at least one item"
    bool afterKey_ = false;
};
