// Minimal JSON reader/writer for Crate Alchemist files (index, profiles).
// Header-only, no dependencies. Good enough for the files the web app writes;
// not a general-purpose validator.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace crate {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), bool_(b) {}
    Json(double d) : type_(Type::Number), num_(d) {}
    Json(int i) : type_(Type::Number), num_(i) {}
    Json(const char* s) : type_(Type::String), str_(s) {}
    Json(std::string s) : type_(Type::String), str_(std::move(s)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    double num(double fallback = 0) const { return type_ == Type::Number ? num_ : fallback; }
    bool boolean(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    const std::string& str() const { static const std::string empty; return type_ == Type::String ? str_ : empty; }

    // arrays
    size_t size() const { return type_ == Type::Array ? arr_.size() : type_ == Type::Object ? keys_.size() : 0; }
    const Json& operator[](size_t i) const { static const Json nul; return (type_ == Type::Array && i < arr_.size()) ? arr_[i] : nul; }
    const Json& operator[](int i) const { return i < 0 ? (*this)[size_t(-1)] : (*this)[size_t(i)]; }
    void push(Json v) { if (type_ != Type::Array) { *this = array(); } arr_.push_back(std::move(v)); }

    // objects (insertion order kept)
    bool has(const std::string& k) const { return type_ == Type::Object && obj_.count(k) > 0; }
    const Json& operator[](const std::string& k) const {
        static const Json nul;
        if (type_ != Type::Object) return nul;
        auto it = obj_.find(k);
        return it == obj_.end() ? nul : it->second;
    }
    const Json& operator[](const char* k) const { return (*this)[std::string(k)]; }
    void set(const std::string& k, Json v) {
        if (type_ != Type::Object) *this = object();
        if (!obj_.count(k)) keys_.push_back(k);
        obj_[k] = std::move(v);
    }
    const std::vector<std::string>& keys() const { return keys_; }

    static Json parse(const std::string& text) {
        size_t p = 0;
        Json j = parseValue(text, p);
        skipWs(text, p);
        if (p != text.size()) throw std::runtime_error("trailing characters in JSON");
        return j;
    }

    std::string dump() const {
        std::string out;
        write(out);
        return out;
    }

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;
    std::map<std::string, Json> obj_;
    std::vector<std::string> keys_;

    static void skipWs(const std::string& s, size_t& p) {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\r' || s[p] == '\t')) ++p;
    }
    static void expect(const std::string& s, size_t& p, const char* lit) {
        for (const char* c = lit; *c; ++c, ++p)
            if (p >= s.size() || s[p] != *c) throw std::runtime_error("bad JSON literal");
    }
    static void putUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
    }
    static unsigned hex4(const std::string& s, size_t& p) {
        if (p + 4 > s.size()) throw std::runtime_error("bad JSON escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s[p++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else throw std::runtime_error("bad JSON escape");
        }
        return v;
    }
    static std::string parseString(const std::string& s, size_t& p) {
        std::string out;
        ++p; // opening quote
        while (p < s.size() && s[p] != '"') {
            char c = s[p++];
            if (c != '\\') { out += c; continue; }
            if (p >= s.size()) break;
            char e = s[p++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = hex4(s, p);
                    if (cp >= 0xD800 && cp < 0xDC00 && p + 6 <= s.size() && s[p] == '\\' && s[p + 1] == 'u') {
                        p += 2;
                        unsigned lo = hex4(s, p);
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    putUtf8(out, cp);
                    break;
                }
                default: throw std::runtime_error("bad JSON escape");
            }
        }
        if (p >= s.size()) throw std::runtime_error("unterminated JSON string");
        ++p;
        return out;
    }
    static Json parseValue(const std::string& s, size_t& p) {
        skipWs(s, p);
        if (p >= s.size()) throw std::runtime_error("unexpected end of JSON");
        char c = s[p];
        if (c == '{') {
            Json o = object();
            ++p; skipWs(s, p);
            if (p < s.size() && s[p] == '}') { ++p; return o; }
            for (;;) {
                skipWs(s, p);
                if (p >= s.size() || s[p] != '"') throw std::runtime_error("expected key in JSON");
                std::string k = parseString(s, p);
                skipWs(s, p);
                if (p >= s.size() || s[p] != ':') throw std::runtime_error("expected : in JSON");
                ++p;
                o.set(k, parseValue(s, p));
                skipWs(s, p);
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == '}') { ++p; return o; }
                throw std::runtime_error("expected , or } in JSON");
            }
        }
        if (c == '[') {
            Json a = array();
            ++p; skipWs(s, p);
            if (p < s.size() && s[p] == ']') { ++p; return a; }
            for (;;) {
                a.push(parseValue(s, p));
                skipWs(s, p);
                if (p < s.size() && s[p] == ',') { ++p; continue; }
                if (p < s.size() && s[p] == ']') { ++p; return a; }
                throw std::runtime_error("expected , or ] in JSON");
            }
        }
        if (c == '"') return Json(parseString(s, p));
        if (c == 't') { expect(s, p, "true"); return Json(true); }
        if (c == 'f') { expect(s, p, "false"); return Json(false); }
        if (c == 'n') { expect(s, p, "null"); return Json(); }
        size_t start = p;
        while (p < s.size() && (std::isdigit((unsigned char)s[p]) || s[p] == '-' || s[p] == '+' || s[p] == '.' || s[p] == 'e' || s[p] == 'E')) ++p;
        if (start == p) throw std::runtime_error("bad JSON value");
        return Json(std::stod(s.substr(start, p - start)));
    }
    static void writeString(std::string& out, const std::string& v) {
        out += '"';
        for (unsigned char c : v) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                    else out += char(c);
            }
        }
        out += '"';
    }
    void write(std::string& out) const {
        switch (type_) {
            case Type::Null: out += "null"; break;
            case Type::Bool: out += bool_ ? "true" : "false"; break;
            case Type::Number: {
                if (!std::isfinite(num_)) { out += "null"; break; }
                char b[32];
                if (num_ == std::floor(num_) && std::fabs(num_) < 1e15) std::snprintf(b, sizeof b, "%.0f", num_);
                else std::snprintf(b, sizeof b, "%.10g", num_);
                out += b;
                break;
            }
            case Type::String: writeString(out, str_); break;
            case Type::Array:
                out += '[';
                for (size_t i = 0; i < arr_.size(); ++i) { if (i) out += ','; arr_[i].write(out); }
                out += ']';
                break;
            case Type::Object:
                out += '{';
                for (size_t i = 0; i < keys_.size(); ++i) {
                    if (i) out += ',';
                    writeString(out, keys_[i]);
                    out += ':';
                    obj_.at(keys_[i]).write(out);
                }
                out += '}';
                break;
        }
    }
};

} // namespace crate
