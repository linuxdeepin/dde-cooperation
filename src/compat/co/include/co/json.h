// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CO_JSON_H
#define CO_JSON_H

#include "def.h"
#include "fastring.h"
#include "fastream.h"
#include "stl.h"

#ifndef PICOJSON_USE_INT64
#define PICOJSON_USE_INT64
#endif
#include <picojson/picojson.h>

#include <string>
#include <algorithm>
#include <initializer_list>
#include <utility>

namespace co {

class Json {
  public:
    struct _obj_t {};
    struct _arr_t {};

    Json() = default;
    Json(const Json&) = default;
    Json(Json&&) noexcept = default;
    Json& operator=(const Json&) = default;
    Json& operator=(Json&&) noexcept = default;
    ~Json() = default;

    Json(_obj_t) : _value(picojson::object()) {}
    Json(_arr_t) : _value(picojson::array()) {}

    Json(const char* s) { _value = picojson::value(std::string(s ? s : "")); }
    Json(const std::string& s) { _value = picojson::value(s); }
    Json(const fastring& s) { _value = picojson::value(std::string(s.c_str())); }
    Json(bool v) { _value = picojson::value(v); }
    Json(int32 v) { _value = picojson::value(static_cast<int64_t>(v)); }
    Json(uint32 v) { _value = picojson::value(static_cast<int64_t>(v)); }
    Json(int64 v) { _value = picojson::value(static_cast<int64_t>(v)); }
    Json(uint64 v) { _value = picojson::value(static_cast<int64_t>(v)); }
    Json(double v) { _value = picojson::value(v); }

    // pair constructor for initializer_list: {key, value}
    Json(const char* key, const Json& val) {
        picojson::array arr;
        arr.push_back(picojson::value(std::string(key ? key : "")));
        arr.push_back(val._value);
        _value = picojson::value(arr);
    }

    Json(std::initializer_list<Json> list) {
        const bool is_obj =
            std::all_of(list.begin(), list.end(), [](const Json& item) {
                if (!item._value.is<picojson::array>()) return false;
                const auto& arr = item._value.get<picojson::array>();
                return arr.size() == 2 && arr[0].is<std::string>();
            });
        if (is_obj) {
            picojson::object obj;
            for (auto& item : list) {
                const auto& arr = item._value.get<picojson::array>();
                obj[arr[0].get<std::string>()] = arr[1];
            }
            _value = picojson::value(obj);
        } else {
            picojson::array arr;
            for (auto& item : list) arr.push_back(item._value);
            _value = picojson::value(arr);
        }
    }

    bool parse_from(const fastring& s) {
        std::string err;
        picojson::parse(_value, s.c_str(), s.c_str() + s.size(), &err);
        return err.empty();
    }

    bool parse_from(const char* s) {
        if (!s) return false;
        std::string err;
        picojson::parse(_value, s, s + std::strlen(s), &err);
        return err.empty();
    }

    fastring str() const {
        std::string s = _value.serialize(false);
        return fastring(s);
    }

    fastring dbg() const { return str(); }
    fastring pretty() const { return str(); }
    fastream& dbg(fastream& s) const { s << str(); return s; }
    fastring& dbg(fastring& s) const { s += str(); return s; }

    Json get(const char* key) const {
        if (!_value.is<picojson::object>()) return Json();
        const auto& obj = _value.get<picojson::object>();
        auto it = obj.find(key);
        if (it == obj.end()) return Json();
        Json result;
        result._value = it->second;
        return result;
    }

    Json get(const char* key, const char* key2) const {
        return get(key).get(key2);
    }

    template <typename... Args>
    Json get(const char* key, const char* key2, Args... rest) const {
        return get(key).get(key2, rest...);
    }

    void add_member(const char* key, const fastring& val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(std::string(val.c_str()));
    }

    void add_member(const char* key, const char* val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(std::string(val ? val : ""));
    }

    void add_member(const char* key, const std::string& val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(val);
    }

    void add_member(const char* key, int32 val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(static_cast<int64_t>(val));
    }

    void add_member(const char* key, uint32 val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(static_cast<int64_t>(val));
    }

    void add_member(const char* key, int64 val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(static_cast<int64_t>(val));
    }

    void add_member(const char* key, uint64 val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(static_cast<int64_t>(val));
    }

    void add_member(const char* key, bool val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(val);
    }

    void add_member(const char* key, double val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = picojson::value(val);
    }

    void add_member(const char* key, const Json& val) {
        if (!_value.is<picojson::object>())
            _value = picojson::value(picojson::object());
        _value.get<picojson::object>()[key] = val._value;
    }

    void push_back(Json val) {
        if (!_value.is<picojson::array>())
            _value = picojson::value(picojson::array());
        _value.get<picojson::array>().push_back(val._value);
    }

    bool has_member(const char* key) const {
        if (!_value.is<picojson::object>()) return false;
        auto& obj = _value.get<picojson::object>();
        return obj.find(key) != obj.end();
    }

    void remove(const char* key) {
        if (!_value.is<picojson::object>()) return;
        _value.get<picojson::object>().erase(key);
    }

    const char* as_c_str() const {
        static thread_local std::string buf;
        if (_value.is<std::string>()) {
            buf = _value.get<std::string>();
            return buf.c_str();
        }
        return "";
    }

    fastring as_string() const {
        if (_value.is<std::string>())
            return fastring(_value.get<std::string>());
        return fastring();
    }

    int64 as_int64() const {
        if (_value.is<int64_t>())
            return _value.get<int64_t>();
        if (_value.is<double>())
            return static_cast<int64_t>(_value.get<double>());
        return 0;
    }

    int as_int() const {
        return static_cast<int>(as_int64());
    }

    double as_double() const {
        if (_value.is<double>())
            return _value.get<double>();
        if (_value.is<int64_t>())
            return static_cast<double>(_value.get<int64_t>());
        return 0.0;
    }

    bool as_bool() const {
        if (_value.is<bool>())
            return _value.get<bool>();
        return false;
    }

    bool is_null() const { return _value.is<picojson::null>(); }
    bool is_object() const { return _value.is<picojson::object>(); }
    bool is_array() const { return _value.is<picojson::array>(); }
    bool is_string() const { return _value.is<std::string>(); }
    bool is_int() const { return _value.is<int64_t>(); }
    bool is_double() const { return _value.is<double>(); }
    bool is_bool() const { return _value.is<bool>(); }

    uint32 size() const {
        if (_value.is<picojson::object>())
            return static_cast<uint32>(_value.get<picojson::object>().size());
        if (_value.is<picojson::array>())
            return static_cast<uint32>(_value.get<picojson::array>().size());
        return 0;
    }

    uint32 array_size() const {
        if (_value.is<picojson::array>())
            return static_cast<uint32>(_value.get<picojson::array>().size());
        return 0;
    }

    Json& operator[](uint32 i) {
        static thread_local Json null;
        if (!_value.is<picojson::array>()) return null;
        auto& arr = _value.get<picojson::array>();
        if (i >= arr.size()) return null;
        null._value = arr[i];
        return null;
    }

  private:
    picojson::value _value;
};

namespace json {

inline Json array() { return Json(Json::_arr_t()); }
inline Json object() { return Json(Json::_obj_t()); }
inline Json parse(const fastring& s) {
    Json j;
    j.parse_from(s);
    return j;
}

} // namespace json

} // namespace co

// coost exposes json::Json in the global json namespace.
namespace json = co::json;

inline fastream& operator<<(fastream& fs, const co::Json& x) {
    return x.dbg(fs);
}

inline std::ostream& operator<<(std::ostream& os, const co::Json& x) {
    return os << x.str().c_str();
}

#endif // CO_JSON_H
