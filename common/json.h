#pragma once
// A tiny, dependency-free JSON implementation used for presets and SFX metadata.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json {

class Value {
public:
    enum class Type { Null, Boolean, Number, String, Array, Object };

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : type_(Type::Boolean), bool_(b) {}
    Value(int v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(unsigned v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(unsigned long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Value(double v) : type_(Type::Number), num_(v) {}
    Value(const char* s) : type_(Type::String), str_(s ? s : "") {}
    Value(const std::string& s) : type_(Type::String), str_(s) {}
    Value(std::string&& s) : type_(Type::String), str_(std::move(s)) {}

    static Value object() { Value v; v.type_ = Type::Object; return v; }
    static Value array() { Value v; v.type_ = Type::Array; return v; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Boolean; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool(bool fallback = false) const;
    double asDouble(double fallback = 0.0) const;
    long long asInt64(long long fallback = 0) const;
    int asInt(int fallback = 0) const { return static_cast<int>(asInt64(fallback)); }
    const std::string& asString() const;

    // Object lookup/insertion. operator[] creates an object when the value is null.
    const Value* find(std::string_view key) const;
    Value* find(std::string_view key);
    Value& operator[](const std::string& key);
    void set(const std::string& key, Value value);

    void push(Value value);
    const std::vector<Value>& items() const { return arr_; }
    const std::vector<std::pair<std::string, Value>>& members() const { return obj_; }

    std::string getString(std::string_view key, const std::string& fallback = {}) const;
    bool getBool(std::string_view key, bool fallback = false) const;
    int getInt(std::string_view key, int fallback = 0) const;
    long long getInt64(std::string_view key, long long fallback = 0) const;

    std::string dump(int indent = -1) const;

    static bool parse(std::string_view text, Value& out, std::string* error = nullptr);

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    std::string str_;
    std::vector<Value> arr_;
    std::vector<std::pair<std::string, Value>> obj_;

    void dumpTo(std::string& out, int indent, int depth) const;
};

std::string escape(std::string_view s);

} // namespace json
