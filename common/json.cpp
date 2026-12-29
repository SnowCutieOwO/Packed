#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace json {

namespace {
const std::string kEmpty;
const Value kNullValue;
}

bool Value::asBool(bool fallback) const {
    return type_ == Type::Boolean ? bool_ : fallback;
}

double Value::asDouble(double fallback) const {
    return type_ == Type::Number ? num_ : fallback;
}

long long Value::asInt64(long long fallback) const {
    if (type_ != Type::Number) return fallback;
    if (num_ < static_cast<double>(std::numeric_limits<long long>::min()) ||
        num_ > static_cast<double>(std::numeric_limits<long long>::max())) return fallback;
    return static_cast<long long>(num_);
}

const std::string& Value::asString() const {
    return type_ == Type::String ? str_ : kEmpty;
}

const Value* Value::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& kv : obj_) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

Value* Value::find(std::string_view key) {
    if (type_ != Type::Object) return nullptr;
    for (auto& kv : obj_) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

Value& Value::operator[](const std::string& key) {
    if (type_ == Type::Null) {
        type_ = Type::Object;
        obj_.clear();
        arr_.clear();
        str_.clear();
    }
    if (type_ != Type::Object) {
        // Return a disposable slot rather than corrupting a non-object value.
        static thread_local Value sink;
        sink = Value();
        return sink;
    }
    for (auto& kv : obj_) {
        if (kv.first == key) return kv.second;
    }
    obj_.emplace_back(key, Value());
    return obj_.back().second;
}

void Value::set(const std::string& key, Value value) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        obj_.clear();
        arr_.clear();
        str_.clear();
        bool_ = false;
        num_ = 0;
    }
    for (auto& kv : obj_) {
        if (kv.first == key) {
            kv.second = std::move(value);
            return;
        }
    }
    obj_.emplace_back(key, std::move(value));
}

void Value::push(Value value) {
    if (type_ == Type::Null) type_ = Type::Array;
    if (type_ == Type::Array) arr_.push_back(std::move(value));
}

std::string Value::getString(std::string_view key, const std::string& fallback) const {
    const Value* v = find(key);
    return v && v->isString() ? v->str_ : fallback;
}

bool Value::getBool(std::string_view key, bool fallback) const {
    const Value* v = find(key);
    return v && v->isBool() ? v->bool_ : fallback;
}

int Value::getInt(std::string_view key, int fallback) const {
    const Value* v = find(key);
    return v && v->isNumber() ? static_cast<int>(v->num_) : fallback;
}

long long Value::getInt64(std::string_view key, long long fallback) const {
    const Value* v = find(key);
    return v && v->isNumber() ? v->asInt64(fallback) : fallback;
}

std::string escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    static const char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

void Value::dumpTo(std::string& out, int indent, int depth) const {
    const bool pretty = indent >= 0;
    auto newline = [&](int d) {
        if (!pretty) return;
        out.push_back('\n');
        out.append(static_cast<size_t>(indent) * static_cast<size_t>(d), ' ');
    };
    switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Boolean: out += bool_ ? "true" : "false"; break;
        case Type::Number: {
            if (std::isfinite(num_)) {
                if (std::floor(num_) == num_ && std::fabs(num_) <= 9007199254740992.0) {
                    out += std::to_string(static_cast<long long>(num_));
                } else {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%.17g", num_);
                    out += buf;
                }
            } else {
                out += "null";
            }
            break;
        }
        case Type::String:
            out.push_back('"');
            out += escape(str_);
            out.push_back('"');
            break;
        case Type::Array: {
            out.push_back('[');
            if (!arr_.empty()) {
                for (size_t i = 0; i < arr_.size(); ++i) {
                    if (i) out.push_back(',');
                    newline(depth + 1);
                    arr_[i].dumpTo(out, indent, depth + 1);
                }
                newline(depth);
            }
            out.push_back(']');
            break;
        }
        case Type::Object: {
            out.push_back('{');
            if (!obj_.empty()) {
                for (size_t i = 0; i < obj_.size(); ++i) {
                    if (i) out.push_back(',');
                    newline(depth + 1);
                    out.push_back('"');
                    out += escape(obj_[i].first);
                    out += pretty ? "\": " : "\":";
                    obj_[i].second.dumpTo(out, indent, depth + 1);
                }
                newline(depth);
            }
            out.push_back('}');
            break;
        }
    }
}

std::string Value::dump(int indent) const {
    std::string out;
    dumpTo(out, indent, 0);
    return out;
}

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------
namespace {

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    bool parse(Value& out, std::string* error) {
        skipWs();
        if (!parseValue(out, 0)) {
            if (error) *error = error_;
            return false;
        }
        skipWs();
        if (pos_ != text_.size()) {
            fail("unexpected trailing characters");
            if (error) *error = error_;
            return false;
        }
        return true;
    }

private:
    std::string_view text_;
    size_t pos_ = 0;
    std::string error_;

    bool fail(const std::string& message) {
        if (error_.empty()) error_ = message + " at byte " + std::to_string(pos_);
        return false;
    }

    void skipWs() {
        while (pos_ < text_.size()) {
            char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }

    bool parseValue(Value& out, int depth) {
        if (depth > 80) return fail("JSON nesting too deep");
        skipWs();
        if (pos_ >= text_.size()) return fail("unexpected end of input");
        char c = text_[pos_];
        if (c == '{') return parseObject(out, depth);
        if (c == '[') return parseArray(out, depth);
        if (c == '"') {
            std::string s;
            if (!parseString(s)) return false;
            out = Value(std::move(s));
            return true;
        }
        if (c == 't') return literal("true", Value(true), out);
        if (c == 'f') return literal("false", Value(false), out);
        if (c == 'n') return literal("null", Value(), out);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
        return fail("unexpected character in JSON value");
    }

    bool literal(std::string_view word, Value value, Value& out) {
        if (text_.substr(pos_, word.size()) != word) return fail("invalid literal");
        pos_ += word.size();
        out = std::move(value);
        return true;
    }

    bool parseObject(Value& out, int depth) {
        ++pos_;
        Value obj = Value::object();
        skipWs();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            out = std::move(obj);
            return true;
        }
        for (;;) {
            skipWs();
            if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected object key");
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= text_.size() || text_[pos_] != ':') return fail("expected ':' after key");
            ++pos_;
            Value v;
            if (!parseValue(v, depth + 1)) return false;
            obj.set(key, std::move(v));
            skipWs();
            if (pos_ >= text_.size()) return fail("unterminated object");
            if (text_[pos_] == ',') { ++pos_; continue; }
            if (text_[pos_] == '}') { ++pos_; break; }
            return fail("expected ',' or '}' in object");
        }
        out = std::move(obj);
        return true;
    }

    bool parseArray(Value& out, int depth) {
        ++pos_;
        Value arr = Value::array();
        skipWs();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            out = std::move(arr);
            return true;
        }
        for (;;) {
            Value v;
            if (!parseValue(v, depth + 1)) return false;
            arr.push(std::move(v));
            skipWs();
            if (pos_ >= text_.size()) return fail("unterminated array");
            if (text_[pos_] == ',') { ++pos_; continue; }
            if (text_[pos_] == ']') { ++pos_; break; }
            return fail("expected ',' or ']' in array");
        }
        out = std::move(arr);
        return true;
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool hex4(unsigned& value) {
        if (pos_ + 4 > text_.size()) return fail("truncated unicode escape");
        value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = text_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<unsigned>(c - 'A' + 10);
            else return fail("invalid unicode escape");
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected string");
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("unescaped control character in string");
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos_ >= text_.size()) return fail("truncated escape");
            char e = text_[pos_++];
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
                    unsigned cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u')
                            return fail("unpaired high surrogate");
                        pos_ += 2;
                        unsigned low = 0;
                        if (!hex4(low)) return false;
                        if (low < 0xDC00 || low > 0xDFFF) return fail("invalid low surrogate");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("unpaired low surrogate");
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("invalid escape sequence");
            }
        }
        return fail("unterminated string");
    }

    bool parseNumber(Value& out) {
        size_t start = pos_;
        if (text_[pos_] == '-') ++pos_;
        if (pos_ >= text_.size()) return fail("invalid number");
        if (text_[pos_] == '0') {
            ++pos_;
        } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        } else {
            return fail("invalid number");
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') return fail("invalid fraction");
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') return fail("invalid exponent");
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        std::string token(text_.substr(start, pos_ - start));
        char* end = nullptr;
        double number = std::strtod(token.c_str(), &end);
        if (!end || *end != '\0' || !std::isfinite(number)) return fail("invalid number value");
        out = Value(number);
        return true;
    }
};

} // namespace

bool Value::parse(std::string_view text, Value& out, std::string* error) {
    Parser parser(text);
    Value result;
    if (!parser.parse(result, error)) return false;
    out = std::move(result);
    return true;
}

} // namespace json
