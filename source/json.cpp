#include "json.hpp"

#include <cstdio>
#include <cstdlib>

static const Json kNull;

class JsonParser {
public:
    explicit JsonParser(const std::string &text) : s_(text) {}

    bool run(Json &out, std::string &error) {
        skip_ws();
        if (!value(out)) {
            error = error_ + " at offset " + std::to_string(pos_);
            return false;
        }
        skip_ws();
        if (pos_ != s_.size()) {
            error = "trailing characters at offset " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    const std::string &s_;
    size_t pos_ = 0;
    std::string error_;

    bool fail(const char *msg) {
        error_ = msg;
        return false;
    }

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                pos_++;
            } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
                // Allow // comments so that hand-edited levels.json files can be annotated.
                while (pos_ < s_.size() && s_[pos_] != '\n') pos_++;
            } else {
                break;
            }
        }
    }

    bool literal(const char *word) {
        size_t n = 0;
        while (word[n]) n++;
        if (s_.compare(pos_, n, word) != 0) return fail("unexpected token");
        pos_ += n;
        return true;
    }

    static void append_utf8(std::string &out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned &cp) {
        if (pos_ + 4 > s_.size()) return fail("bad \\u escape");
        cp = 0;
        for (int i = 0; i < 4; i++) {
            char c = s_[pos_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= c - '0';
            else if (c >= 'a' && c <= 'f') cp |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') cp |= c - 'A' + 10;
            else return fail("bad \\u escape");
        }
        return true;
    }

    bool string(std::string &out) {
        pos_++;  // opening quote
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) break;
            char e = s_[pos_++];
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
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() &&
                        s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        unsigned lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }

    bool value(Json &out) {
        if (pos_ >= s_.size()) return fail("unexpected end");
        char c = s_[pos_];
        if (c == '{') {
            out.type_ = Json::Object;
            pos_++;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                pos_++;
                return true;
            }
            while (true) {
                skip_ws();
                if (pos_ >= s_.size() || s_[pos_] != '"') return fail("expected key");
                std::string key;
                if (!string(key)) return false;
                skip_ws();
                if (pos_ >= s_.size() || s_[pos_] != ':') return fail("expected ':'");
                pos_++;
                skip_ws();
                Json child;
                if (!value(child)) return false;
                out.object_[key] = std::move(child);
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] == ',') {
                    pos_++;
                    skip_ws();
                    if (pos_ < s_.size() && s_[pos_] == '}') {  // tolerate trailing comma
                        pos_++;
                        return true;
                    }
                    continue;
                }
                if (pos_ < s_.size() && s_[pos_] == '}') {
                    pos_++;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            out.type_ = Json::Array;
            pos_++;
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                pos_++;
                return true;
            }
            while (true) {
                skip_ws();
                Json child;
                if (!value(child)) return false;
                out.array_.push_back(std::move(child));
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] == ',') {
                    pos_++;
                    skip_ws();
                    if (pos_ < s_.size() && s_[pos_] == ']') {
                        pos_++;
                        return true;
                    }
                    continue;
                }
                if (pos_ < s_.size() && s_[pos_] == ']') {
                    pos_++;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            out.type_ = Json::String;
            return string(out.string_);
        }
        if (c == 't') {
            out.type_ = Json::Bool;
            out.bool_ = true;
            return literal("true");
        }
        if (c == 'f') {
            out.type_ = Json::Bool;
            out.bool_ = false;
            return literal("false");
        }
        if (c == 'n') {
            out.type_ = Json::Null;
            return literal("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char *start = s_.c_str() + pos_;
            char *end = nullptr;
            out.type_ = Json::Number;
            out.number_ = strtod(start, &end);
            if (end == start) return fail("bad number");
            pos_ += static_cast<size_t>(end - start);
            return true;
        }
        return fail("unexpected character");
    }
};

Json Json::parse(const std::string &text, std::string *error) {
    Json out;
    std::string err;
    JsonParser parser(text);
    if (!parser.run(out, err)) {
        if (error) *error = err;
        return Json();
    }
    return out;
}

const Json &Json::operator[](const std::string &key) const {
    if (type_ != Object) return kNull;
    auto it = object_.find(key);
    return it == object_.end() ? kNull : it->second;
}

const Json &Json::operator[](size_t index) const {
    if (type_ != Array || index >= array_.size()) return kNull;
    return array_[index];
}

size_t Json::size() const {
    if (type_ == Array) return array_.size();
    if (type_ == Object) return object_.size();
    return 0;
}

bool Json::has(const std::string &key) const {
    return type_ == Object && object_.count(key) > 0;
}

std::string Json::str(const std::string &fallback) const {
    return type_ == String ? string_ : fallback;
}

double Json::num(double fallback) const {
    return type_ == Number ? number_ : fallback;
}

bool Json::boolean(bool fallback) const {
    return type_ == Bool ? bool_ : fallback;
}

Json Json::make_object() {
    Json j;
    j.type_ = Object;
    return j;
}

Json Json::make_array() {
    Json j;
    j.type_ = Array;
    return j;
}

Json Json::from(double v) {
    Json j;
    j.type_ = Number;
    j.number_ = v;
    return j;
}

Json Json::from(bool v) {
    Json j;
    j.type_ = Bool;
    j.bool_ = v;
    return j;
}

Json Json::from(const std::string &v) {
    Json j;
    j.type_ = String;
    j.string_ = v;
    return j;
}

void Json::set(const std::string &key, const Json &value) {
    if (type_ != Object) {
        *this = make_object();
    }
    object_[key] = value;
}

void Json::push(const Json &value) {
    if (type_ != Array) {
        *this = make_array();
    }
    array_.push_back(value);
}

static void dump_string(std::string &out, const std::string &s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

static void dump_value(std::string &out, const Json &j) {
    switch (j.type()) {
        case Json::Null: out += "null"; break;
        case Json::Bool: out += j.boolean() ? "true" : "false"; break;
        case Json::Number: {
            char buf[32];
            snprintf(buf, sizeof(buf), "%.10g", j.num());
            out += buf;
            break;
        }
        case Json::String: dump_string(out, j.str()); break;
        case Json::Array: {
            out += '[';
            bool first = true;
            for (const Json &item : j.items()) {
                if (!first) out += ',';
                first = false;
                dump_value(out, item);
            }
            out += ']';
            break;
        }
        case Json::Object: {
            out += '{';
            bool first = true;
            for (const auto &kv : j.members()) {
                if (!first) out += ',';
                first = false;
                dump_string(out, kv.first);
                out += ':';
                dump_value(out, kv.second);
            }
            out += '}';
            break;
        }
    }
}

std::string Json::dump() const {
    std::string out;
    dump_value(out, *this);
    return out;
}
