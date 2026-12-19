// Minimal JSON reader/writer, enough for manifest.json, levels.json and save.json.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json parse(const std::string &text, std::string *error = nullptr);

    Type type() const { return type_; }
    bool is_null() const { return type_ == Null; }
    bool is_object() const { return type_ == Object; }
    bool is_array() const { return type_ == Array; }

    // Lookups never throw: a missing key returns a shared null value.
    const Json &operator[](const std::string &key) const;
    const Json &operator[](size_t index) const;
    size_t size() const;
    bool has(const std::string &key) const;

    std::string str(const std::string &fallback = "") const;
    double num(double fallback = 0.0) const;
    int integer(int fallback = 0) const { return static_cast<int>(num(fallback)); }
    bool boolean(bool fallback = false) const;

    const std::vector<Json> &items() const { return array_; }
    const std::map<std::string, Json> &members() const { return object_; }

    // Building values (used for save.json)
    static Json make_object();
    static Json make_array();
    static Json from(double v);
    static Json from(bool v);
    static Json from(const std::string &v);
    void set(const std::string &key, const Json &value);
    void push(const Json &value);

    std::string dump() const;

private:
    Type type_ = Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<Json> array_;
    std::map<std::string, Json> object_;

    friend class JsonParser;
};
