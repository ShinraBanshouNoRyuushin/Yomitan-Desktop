// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "utf8.hpp"

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace yomi::json {

struct Value;
using Object = std::map<std::string, Value, std::less<>>;
using Array = std::vector<Value>;

struct Value {
    using Variant = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
    Variant data{nullptr};

    Value() = default;
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(int n) : data(static_cast<double>(n)) {}
    Value(int64_t n) : data(static_cast<double>(n)) {}
    Value(uint64_t n) : data(static_cast<double>(n)) {}
    Value(double d) : data(d) {}
    Value(const char* s) : data(std::string(s)) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(std::string_view s) : data(std::string(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    [[nodiscard]] bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool is_bool() const { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_number() const { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool is_string() const { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool is_array() const { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool is_object() const { return std::holds_alternative<Object>(data); }

    [[nodiscard]] bool as_bool(bool def = false) const {
        return is_bool() ? std::get<bool>(data) : def;
    }
    [[nodiscard]] double as_number(double def = 0.0) const {
        return is_number() ? std::get<double>(data) : def;
    }
    [[nodiscard]] int64_t as_int(int64_t def = 0) const {
        return is_number() ? static_cast<int64_t>(std::get<double>(data)) : def;
    }
    [[nodiscard]] const std::string& as_string() const {
        static const std::string empty;
        return is_string() ? std::get<std::string>(data) : empty;
    }
    [[nodiscard]] std::string as_string_or(std::string_view def) const {
        return is_string() ? std::get<std::string>(data) : std::string(def);
    }
    [[nodiscard]] const Array& as_array() const {
        static const Array empty;
        return is_array() ? std::get<Array>(data) : empty;
    }
    [[nodiscard]] Array& as_array_mut() {
        if (!is_array()) data = Array{};
        return std::get<Array>(data);
    }
    [[nodiscard]] const Object& as_object() const {
        static const Object empty;
        return is_object() ? std::get<Object>(data) : empty;
    }
    [[nodiscard]] Object& as_object_mut() {
        if (!is_object()) data = Object{};
        return std::get<Object>(data);
    }

    [[nodiscard]] bool contains(std::string_view key) const {
        if (!is_object()) return false;
        return std::get<Object>(data).contains(key);
    }

    [[nodiscard]] const Value& operator[](std::string_view key) const {
        static const Value null_val;
        if (!is_object()) return null_val;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(key);
        return it == obj.end() ? null_val : it->second;
    }

    Value& operator[](const std::string& key) {
        return as_object_mut()[key];
    }

    [[nodiscard]] const Value& at(size_t idx) const {
        static const Value null_val;
        if (!is_array()) return null_val;
        const auto& arr = std::get<Array>(data);
        return idx < arr.size() ? arr[idx] : null_val;
    }

    [[nodiscard]] size_t size() const {
        if (is_array()) return std::get<Array>(data).size();
        if (is_object()) return std::get<Object>(data).size();
        if (is_string()) return std::get<std::string>(data).size();
        return 0;
    }
};

namespace detail {

inline void escape_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out.append(buf);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

inline void dump_impl(std::string& out, const Value& v, int indent, int depth) {
    if (v.is_null()) {
        out.append("null");
    } else if (v.is_bool()) {
        out.append(v.as_bool() ? "true" : "false");
    } else if (v.is_number()) {
        double d = v.as_number();
        if (!std::isfinite(d)) {
            out.append("null");
        } else if (std::floor(d) == d && std::abs(d) < 9007199254740992.0) {
            out.append(std::to_string(static_cast<int64_t>(d)));
        } else {
            std::ostringstream oss;
            oss << std::setprecision(15) << d;
            out.append(oss.str());
        }
    } else if (v.is_string()) {
        escape_string(out, v.as_string());
    } else if (v.is_array()) {
        const auto& arr = v.as_array();
        if (arr.empty()) {
            out.append("[]");
            return;
        }
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (indent > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent), ' ');
            }
            dump_impl(out, arr[i], indent, depth + 1);
        }
        if (indent > 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent), ' ');
        }
        out.push_back(']');
    } else if (v.is_object()) {
        const auto& obj = v.as_object();
        if (obj.empty()) {
            out.append("{}");
            return;
        }
        out.push_back('{');
        bool first = true;
        for (const auto& [k, val] : obj) {
            if (!first) out.push_back(',');
            first = false;
            if (indent > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>((depth + 1) * indent), ' ');
            }
            escape_string(out, k);
            out.push_back(':');
            if (indent > 0) out.push_back(' ');
            dump_impl(out, val, indent, depth + 1);
        }
        if (indent > 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(depth * indent), ' ');
        }
        out.push_back('}');
    }
}

class Parser {
public:
    explicit Parser(std::string_view src) : s_(src) {}

    Value parse_root() {
        skip_ws();
        // Skip UTF-8 BOM if present
        if (pos_ + 3 <= s_.size() &&
            static_cast<unsigned char>(s_[pos_]) == 0xEF &&
            static_cast<unsigned char>(s_[pos_ + 1]) == 0xBB &&
            static_cast<unsigned char>(s_[pos_ + 2]) == 0xBF) {
            pos_ += 3;
            skip_ws();
        }
        Value v = parse_value(0);
        skip_ws();
        if (pos_ != s_.size()) {
            throw std::runtime_error("Trailing characters in JSON");
        }
        return v;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    char peek() const {
        if (pos_ >= s_.size()) throw std::runtime_error("Unexpected end of JSON");
        return s_[pos_];
    }

    Value parse_value(int depth) {
        if (depth > 128) throw std::runtime_error("JSON nesting too deep");
        skip_ws();
        char c = peek();
        if (c == '{') return parse_object(depth + 1);
        if (c == '[') return parse_array(depth + 1);
        if (c == '"') return Value(parse_string());
        if (c == 't') { expect("true"); return Value(true); }
        if (c == 'f') { expect("false"); return Value(false); }
        if (c == 'n') { expect("null"); return Value(nullptr); }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        throw std::runtime_error(std::string("Unexpected JSON token: ") + c);
    }

    void expect(std::string_view kw) {
        if (s_.substr(pos_, kw.size()) != kw) {
            throw std::runtime_error("Invalid JSON keyword");
        }
        pos_ += kw.size();
    }

    uint16_t parse_hex4() {
        if (pos_ + 4 > s_.size()) throw std::runtime_error("Incomplete \\u escape");
        uint16_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<uint16_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<uint16_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<uint16_t>(10 + c - 'A');
            else throw std::runtime_error("Invalid hex in \\u escape");
        }
        return val;
    }

    std::string parse_string() {
        if (peek() != '"') throw std::runtime_error("Expected '\"'");
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos_ >= s_.size()) throw std::runtime_error("Unterminated escape");
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint16_t u1 = parse_hex4();
                        if (u1 >= 0xD800 && u1 <= 0xDBFF) {
                            if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                uint16_t u2 = parse_hex4();
                                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                                    char32_t cp = 0x10000 + ((static_cast<char32_t>(u1 - 0xD800) << 10) |
                                                             static_cast<char32_t>(u2 - 0xDC00));
                                    utf8::append_codepoint(out, cp);
                                    break;
                                }
                            }
                        }
                        utf8::append_codepoint(out, static_cast<char32_t>(u1));
                        break;
                    }
                    default:
                        throw std::runtime_error("Invalid JSON escape");
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("Unterminated JSON string");
    }

    Value parse_number() {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        std::string num_str(s_.substr(start, pos_ - start));
        return Value(std::stod(num_str));
    }

    Value parse_array(int depth) {
        ++pos_; // '['
        Array arr;
        skip_ws();
        if (peek() == ']') {
            ++pos_;
            return Value(std::move(arr));
        }
        while (true) {
            arr.push_back(parse_value(depth));
            skip_ws();
            char c = peek();
            if (c == ']') { ++pos_; break; }
            if (c != ',') throw std::runtime_error("Expected ',' or ']' in array");
            ++pos_;
        }
        return Value(std::move(arr));
    }

    Value parse_object(int depth) {
        ++pos_; // '{'
        Object obj;
        skip_ws();
        if (peek() == '}') {
            ++pos_;
            return Value(std::move(obj));
        }
        while (true) {
            skip_ws();
            std::string key = parse_string();
            skip_ws();
            if (peek() != ':') throw std::runtime_error("Expected ':' in object");
            ++pos_;
            obj[std::move(key)] = parse_value(depth);
            skip_ws();
            char c = peek();
            if (c == '}') { ++pos_; break; }
            if (c != ',') throw std::runtime_error("Expected ',' or '}' in object");
            ++pos_;
        }
        return Value(std::move(obj));
    }
};

} // namespace detail

[[nodiscard]] inline Value parse(std::string_view src) {
    return detail::Parser(src).parse_root();
}

[[nodiscard]] inline std::string dump(const Value& v, int indent = -1) {
    std::string out;
    out.reserve(256);
    detail::dump_impl(out, v, indent, 0);
    return out;
}

} // namespace yomi::json
