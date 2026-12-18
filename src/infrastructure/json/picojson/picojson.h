// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PICOJSON_H
#define PICOJSON_H

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Conditional int64 support — mirrors the original macro contract.
// Source files define PICOJSON_USE_INT64 before including this header
// to opt in to the int64_t value type.
#ifdef PICOJSON_USE_INT64
#define __STDC_FORMAT_MACROS
#include <cinttypes>
#include <cerrno>
#endif

#include <stdexcept>

#ifndef PICOJSON_ASSERT
#define PICOJSON_ASSERT(x) do { if (!(x)) throw std::runtime_error("picojson: " #x); } while (0)
#endif

namespace picojson {

// Type tags — values mirror the original enum so that code which
// references them (including the internal parse context) compiles.
enum {
  null_type,
  boolean_type,
  number_type,
  string_type,
  array_type,
  object_type
#ifdef PICOJSON_USE_INT64
  ,
  int64_type
#endif
};

enum { INDENT_WIDTH = 2, DEFAULT_MAX_DEPTHS = 100 };

struct null {};

class value {
public:
  typedef std::vector<value> array;
  typedef std::map<std::string, value> object;

  value();
  value(int type, bool);
  explicit value(bool b);
#ifdef PICOJSON_USE_INT64
  explicit value(int64_t i);
#endif
  explicit value(double n);
  explicit value(const std::string &s);
  explicit value(const array &a);
  explicit value(const object &o);
  explicit value(std::string &&s);
  explicit value(array &&a);
  explicit value(object &&o);
  explicit value(const char *s);
  value(const char *s, size_t len);
  ~value();
  value(const value &x);
  value &operator=(const value &x);
  value(value &&x) noexcept;
  value &operator=(value &&x) noexcept;
  void swap(value &x) noexcept;

  template <typename T> bool is() const;
  template <typename T> const T &get() const;
  template <typename T> T &get();
  template <typename T> void set(const T &);
  template <typename T> void set(T &&);

  bool evaluate_as_boolean() const;
  const value &get(const size_t idx) const;
  const value &get(const std::string &key) const;
  value &get(const size_t idx);
  value &get(const std::string &key);

  bool contains(const size_t idx) const;
  bool contains(const std::string &key) const;
  std::string to_str() const;
  template <typename Iter> void serialize(Iter os, bool prettify = false) const;
  std::string serialize(bool prettify = false) const;

  int type() const { return type_; }

private:
  template <typename T> value(const T *);
  template <typename Iter> static void _indent(Iter os, int indent);
  template <typename Iter> void _serialize(Iter os, int indent) const;
  std::string _serialize(int indent) const;
  void clear();
  void init_from(int type);

  int type_;
  // Scalar members — only the member matching type_ is meaningful.
  bool bool_ = false;
  double number_ = 0.0;
#ifdef PICOJSON_USE_INT64
  int64_t int64_ = 0;
#endif
  // Heap-allocated members — null when type does not match.
  std::string *string_ = nullptr;
  array *array_ = nullptr;
  object *object_ = nullptr;
};

typedef value::array array;
typedef value::object object;

// ---------------------------------------------------------------------------
// Construction / destruction / assignment
// ---------------------------------------------------------------------------

inline void value::init_from(int type) {
  type_ = type;
  switch (type) {
  case boolean_type: bool_ = false; break;
  case number_type: number_ = 0.0; break;
#ifdef PICOJSON_USE_INT64
  case int64_type: int64_ = 0; break;
#endif
  case string_type: string_ = new std::string(); break;
  case array_type: array_ = new array(); break;
  case object_type: object_ = new object(); break;
  default: break;
  }
}

inline value::value() : type_(null_type) {}

inline value::value(int type, bool) {
  init_from(type);
}

inline value::value(bool b) : type_(boolean_type), bool_(b) {}

#ifdef PICOJSON_USE_INT64
inline value::value(int64_t i) : type_(int64_type), int64_(i) {}
#endif

inline value::value(double n) : type_(number_type) {
  if (std::isnan(n) || std::isinf(n)) {
    number_ = 0.0;
  } else {
    number_ = n;
  }
}

inline value::value(const std::string &s) : type_(string_type), string_(new std::string(s)) {}

inline value::value(const array &a) : type_(array_type), array_(new array(a)) {}

inline value::value(const object &o) : type_(object_type), object_(new object(o)) {}

inline value::value(std::string &&s) : type_(string_type), string_(new std::string(std::move(s))) {}

inline value::value(array &&a) : type_(array_type), array_(new array(std::move(a))) {}

inline value::value(object &&o) : type_(object_type), object_(new object(std::move(o))) {}

inline value::value(const char *s) : type_(string_type), string_(new std::string(s)) {}

inline value::value(const char *s, size_t len) : type_(string_type), string_(new std::string(s, len)) {}

inline void value::clear() {
  delete string_; string_ = nullptr;
  delete array_; array_ = nullptr;
  delete object_; object_ = nullptr;
}

inline value::~value() { clear(); }

inline value::value(const value &x) : type_(x.type_) {
  switch (type_) {
  case string_type: string_ = new std::string(*x.string_); break;
  case array_type: array_ = new array(*x.array_); break;
  case object_type: object_ = new object(*x.object_); break;
  default:
    bool_ = x.bool_;
    number_ = x.number_;
#ifdef PICOJSON_USE_INT64
    int64_ = x.int64_;
#endif
    break;
  }
}

inline value &value::operator=(const value &x) {
  if (this != &x) {
    value t(x);
    swap(t);
  }
  return *this;
}

inline value::value(value &&x) noexcept : type_(null_type) { swap(x); }

inline value &value::operator=(value &&x) noexcept {
  swap(x);
  return *this;
}

inline void value::swap(value &x) noexcept {
  std::swap(type_, x.type_);
  std::swap(bool_, x.bool_);
  std::swap(number_, x.number_);
#ifdef PICOJSON_USE_INT64
  std::swap(int64_, x.int64_);
#endif
  std::swap(string_, x.string_);
  std::swap(array_, x.array_);
  std::swap(object_, x.object_);
}

// ---------------------------------------------------------------------------
// is<T>() specialisations
// ---------------------------------------------------------------------------

#define PICOJSON_IS(ctype, jtype)                                              \
  template <> inline bool value::is<ctype>() const {                           \
    return type_ == jtype##_type;                                              \
  }

PICOJSON_IS(null, null)
PICOJSON_IS(bool, boolean)
#ifdef PICOJSON_USE_INT64
PICOJSON_IS(int64_t, int64)
#endif
PICOJSON_IS(std::string, string)
PICOJSON_IS(array, array)
PICOJSON_IS(object, object)
#undef PICOJSON_IS

template <> inline bool value::is<double>() const {
  return type_ == number_type
#ifdef PICOJSON_USE_INT64
         || type_ == int64_type
#endif
      ;
}

// ---------------------------------------------------------------------------
// get<T>() specialisations
// ---------------------------------------------------------------------------

#define PICOJSON_GET(ctype, member)                                            \
  template <> inline const ctype &value::get<ctype>() const {                  \
    PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<ctype>()); \
    return member;                                                             \
  }                                                                            \
  template <> inline ctype &value::get<ctype>() {                              \
    PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<ctype>()); \
    return member;                                                             \
  }

PICOJSON_GET(bool, bool_)
PICOJSON_GET(std::string, *string_)
PICOJSON_GET(array, *array_)
PICOJSON_GET(object, *object_)
#undef PICOJSON_GET

#ifdef PICOJSON_USE_INT64
template <> inline const double &value::get<double>() const {
  PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<double>());
  if (type_ == int64_type) {
    // Promote int64 to double on demand (const version returns a static).
    static double promoted;
    promoted = static_cast<double>(int64_);
    return promoted;
  }
  return number_;
}
template <> inline double &value::get<double>() {
  PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<double>());
  if (type_ == int64_type) {
    type_ = number_type;
    number_ = static_cast<double>(int64_);
  }
  return number_;
}
template <> inline const int64_t &value::get<int64_t>() const {
  PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<int64_t>());
  return int64_;
}
template <> inline int64_t &value::get<int64_t>() {
  PICOJSON_ASSERT("type mismatch! call is<type>() before get<type>()" && is<int64_t>());
  return int64_;
}
#else
PICOJSON_GET(double, number_)
#endif

#undef PICOJSON_GET

// ---------------------------------------------------------------------------
// set<T>() specialisations
// ---------------------------------------------------------------------------

#define PICOJSON_SET(ctype, jtype, setter)                                     \
  template <> inline void value::set<ctype>(const ctype &_val) {               \
    clear();                                                                   \
    type_ = jtype##_type;                                                       \
    setter;                                                                    \
  }

PICOJSON_SET(bool, boolean, bool_ = _val)
PICOJSON_SET(std::string, string, string_ = new std::string(_val))
PICOJSON_SET(array, array, array_ = new array(_val))
PICOJSON_SET(object, object, object_ = new object(_val))
PICOJSON_SET(double, number, number_ = _val)
#ifdef PICOJSON_USE_INT64
PICOJSON_SET(int64_t, int64, int64_ = _val)
#endif
#undef PICOJSON_SET

#define PICOJSON_MOVESET(ctype, jtype, setter)                                 \
  template <> inline void value::set<ctype>(ctype &&_val) {                    \
    clear();                                                                   \
    type_ = jtype##_type;                                                       \
    setter;                                                                    \
  }

PICOJSON_MOVESET(std::string, string, string_ = new std::string(std::move(_val)))
PICOJSON_MOVESET(array, array, array_ = new array(std::move(_val)))
PICOJSON_MOVESET(object, object, object_ = new object(std::move(_val)))
#undef PICOJSON_MOVESET

// ---------------------------------------------------------------------------
// Misc value API
// ---------------------------------------------------------------------------

inline bool value::evaluate_as_boolean() const {
  switch (type_) {
  case null_type: return false;
  case boolean_type: return bool_;
  case number_type: return number_ != 0;
#ifdef PICOJSON_USE_INT64
  case int64_type: return int64_ != 0;
#endif
  case string_type: return !string_->empty();
  default: return true;
  }
}

inline const value &value::get(const size_t idx) const {
  static value s_null;
  PICOJSON_ASSERT(is<array>());
  return idx < array_->size() ? (*array_)[idx] : s_null;
}

inline value &value::get(const size_t idx) {
  static value s_null;
  PICOJSON_ASSERT(is<array>());
  return idx < array_->size() ? (*array_)[idx] : s_null;
}

inline const value &value::get(const std::string &key) const {
  static value s_null;
  PICOJSON_ASSERT(is<object>());
  object::const_iterator i = object_->find(key);
  return i != object_->end() ? i->second : s_null;
}

inline value &value::get(const std::string &key) {
  static value s_null;
  PICOJSON_ASSERT(is<object>());
  object::iterator i = object_->find(key);
  return i != object_->end() ? i->second : s_null;
}

inline bool value::contains(const size_t idx) const {
  PICOJSON_ASSERT(is<array>());
  return idx < array_->size();
}

inline bool value::contains(const std::string &key) const {
  PICOJSON_ASSERT(is<object>());
  return object_->find(key) != object_->end();
}

// ---------------------------------------------------------------------------
// to_str()
// ---------------------------------------------------------------------------

inline std::string value::to_str() const {
  switch (type_) {
  case null_type:
    return "null";
  case boolean_type:
    return bool_ ? "true" : "false";
#ifdef PICOJSON_USE_INT64
  case int64_type: {
    char buf[sizeof("-9223372036854775808")];
    std::snprintf(buf, sizeof(buf), "%" PRId64, int64_);
    return buf;
  }
#endif
  case number_type: {
    char buf[256];
    double tmp;
    std::snprintf(buf, sizeof(buf),
                  std::fabs(number_) < (1ULL << 53) && std::modf(number_, &tmp) == 0
                      ? "%.f" : "%.17g",
                  number_);
    return buf;
  }
  case string_type:
    return *string_;
  case array_type:
    return "array";
  case object_type:
    return "object";
  default:
    PICOJSON_ASSERT(0);
    return std::string();
  }
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------

namespace detail {

template <typename Iter> inline void emit_str(const std::string &s, Iter &oi) {
  *oi++ = '"';
  for (size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    switch (c) {
    case '"':  *oi++ = '\\'; *oi++ = '"'; break;
    case '\\': *oi++ = '\\'; *oi++ = '\\'; break;
    case '/':  *oi++ = '\\'; *oi++ = '/'; break;
    case '\b': *oi++ = '\\'; *oi++ = 'b'; break;
    case '\f': *oi++ = '\\'; *oi++ = 'f'; break;
    case '\n': *oi++ = '\\'; *oi++ = 'n'; break;
    case '\r': *oi++ = '\\'; *oi++ = 'r'; break;
    case '\t': *oi++ = '\\'; *oi++ = 't'; break;
    default:
      if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c & 0xff);
        for (char *p = buf; *p; ++p) *oi++ = *p;
      } else {
        *oi++ = c;
      }
      break;
    }
  }
  *oi++ = '"';
}

} // namespace detail

template <typename Iter> void value::_indent(Iter os, int indent) {
  *os++ = '\n';
  for (int i = 0; i < indent * INDENT_WIDTH; ++i) {
    *os++ = ' ';
  }
}

template <typename Iter> void value::_serialize(Iter os, int indent) const {
  switch (type_) {
  case string_type:
    detail::emit_str(*string_, os);
    break;
  case array_type: {
    *os++ = '[';
    if (indent != -1) ++indent;
    for (array::const_iterator it = array_->begin(); it != array_->end(); ++it) {
      if (it != array_->begin()) *os++ = ',';
      if (indent != -1) _indent(os, indent);
      it->_serialize(os, indent);
    }
    if (indent != -1) {
      --indent;
      if (!array_->empty()) _indent(os, indent);
    }
    *os++ = ']';
    break;
  }
  case object_type: {
    *os++ = '{';
    if (indent != -1) ++indent;
    for (object::const_iterator it = object_->begin(); it != object_->end(); ++it) {
      if (it != object_->begin()) *os++ = ',';
      if (indent != -1) _indent(os, indent);
      detail::emit_str(it->first, os);
      *os++ = ':';
      if (indent != -1) *os++ = ' ';
      it->second._serialize(os, indent);
    }
    if (indent != -1) {
      --indent;
      if (!object_->empty()) _indent(os, indent);
    }
    *os++ = '}';
    break;
  }
  default: {
    std::string s = to_str();
    std::copy(s.begin(), s.end(), os);
    break;
  }
  }
  if (indent == 0) *os++ = '\n';
}

inline std::string value::_serialize(int indent) const {
  std::string s;
  _serialize(std::back_inserter(s), indent);
  return s;
}

template <typename Iter> void value::serialize(Iter os, bool prettify) const {
  _serialize(os, prettify ? 0 : -1);
}

inline std::string value::serialize(bool prettify) const {
  return _serialize(prettify ? 0 : -1);
}

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------

namespace detail {

template <typename Iter> class cursor {
public:
  cursor(const Iter &first, const Iter &last)
      : cur_(first), end_(last), consumed_(false), line_(1) {}

  int peek() {
    if (consumed_) {
      if (cur_ != end_ && *cur_ == '\n') ++line_;
      ++cur_;
      consumed_ = false;
    }
    if (cur_ == end_) return -1;
    consumed_ = true;
    return static_cast<unsigned char>(*cur_);
  }

  void putback() { consumed_ = false; }

  Iter position() {
    if (consumed_) {
      ++cur_;
      consumed_ = false;
    }
    return cur_;
  }

  int line() const { return line_; }

  void skip_whitespace() {
    for (;;) {
      int ch = peek();
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') continue;
      putback();
      break;
    }
  }

  bool expect(int expected) {
    skip_whitespace();
    if (peek() != expected) { putback(); return false; }
    return true;
  }

  bool match(const char *pat, size_t len) {
    for (size_t i = 0; i < len; ++i) {
      if (peek() != static_cast<unsigned char>(pat[i])) {
        putback();
        return false;
      }
    }
    return true;
  }

private:
  Iter cur_, end_;
  bool consumed_;
  int line_;
};

template <typename Iter>
inline int parse_hex4(cursor<Iter> &in) {
  int result = 0;
  for (int i = 0; i < 4; ++i) {
    int ch = in.peek();
    if (ch == -1) return -1;
    int digit;
    if (ch >= '0' && ch <= '9') digit = ch - '0';
    else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
    else { in.putback(); return -1; }
    result = result * 16 + digit;
  }
  return result;
}

template <typename Str, typename Iter>
inline bool parse_codepoint(Str &out, cursor<Iter> &in) {
  int cp = parse_hex4(in);
  if (cp == -1) return false;

  if (cp >= 0xd800 && cp <= 0xdbff) {
    // High surrogate — expect a low surrogate next.
    if (in.peek() != '\\' || in.peek() != 'u') { in.putback(); return false; }
    int lo = parse_hex4(in);
    if (lo < 0xdc00 || lo > 0xdfff) return false;
    cp = ((cp - 0xd800) << 10) | (lo - 0xdc00);
    cp += 0x10000;
  } else if (cp >= 0xdc00 && cp <= 0xdfff) {
    return false; // Lone low surrogate.
  }

  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
  return true;
}

template <typename Str, typename Iter>
inline bool parse_string_body(Str &out, cursor<Iter> &in) {
  for (;;) {
    int ch = in.peek();
    if (ch < 0x20) { in.putback(); return false; }
    if (ch == '"') return true;
    if (ch == '\\') {
      ch = in.peek();
      if (ch == -1) return false;
      switch (ch) {
      case '"':  out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case '/':  out.push_back('/'); break;
      case 'b':  out.push_back('\b'); break;
      case 'f':  out.push_back('\f'); break;
      case 'n':  out.push_back('\n'); break;
      case 'r':  out.push_back('\r'); break;
      case 't':  out.push_back('\t'); break;
      case 'u':
        if (!parse_codepoint(out, in)) return false;
        break;
      default: return false;
      }
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
}

template <typename Iter>
inline std::string collect_number(cursor<Iter> &in) {
  std::string s;
  for (;;) {
    int ch = in.peek();
    if ((ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
        ch == 'e' || ch == 'E') {
      s.push_back(static_cast<char>(ch));
    } else if (ch == '.') {
      s.push_back('.');
    } else {
      in.putback();
      break;
    }
  }
  return s;
}

} // namespace detail

// --- Parse context (builds a value tree) ---

template <typename Iter> class default_parse_context {
public:
  default_parse_context(value *out, size_t depths = DEFAULT_MAX_DEPTHS)
      : out_(out), depths_(depths) {}

  bool set_null() { *out_ = value(); return true; }
  bool set_bool(bool b) { *out_ = value(b); return true; }
#ifdef PICOJSON_USE_INT64
  bool set_int64(int64_t i) { *out_ = value(i); return true; }
#endif
  bool set_number(double f) { *out_ = value(f); return true; }

  template <typename C> bool parse_string(C &in) {
    *out_ = value(string_type, false);
    return detail::parse_string_body(out_->get<std::string>(), in);
  }

  bool parse_array_start() {
    if (depths_ == 0) return false;
    --depths_;
    *out_ = value(array_type, false);
    return true;
  }
  template <typename C> bool parse_array_item(C &in, size_t) {
    array &a = out_->get<array>();
    a.push_back(value());
    default_parse_context ctx(&a.back(), depths_);
    return _parse(ctx, in);
  }
  bool parse_array_stop(size_t) { ++depths_; return true; }

  bool parse_object_start() {
    if (depths_ == 0) return false;
    --depths_;
    *out_ = value(object_type, false);
    return true;
  }
  template <typename C> bool parse_object_item(C &in, const std::string &key) {
    object &o = out_->get<object>();
    default_parse_context ctx(&o[key], depths_);
    return _parse(ctx, in);
  }
  bool parse_object_stop() { ++depths_; return true; }

private:
  value *out_;
  size_t depths_;
};

// --- Null parse context (validates without building) ---

template <typename Iter> class null_parse_context {
public:
  struct dummy_str { void push_back(int) {} };

  null_parse_context(size_t depths = DEFAULT_MAX_DEPTHS) : depths_(depths) {}

  bool set_null() { return true; }
  bool set_bool(bool) { return true; }
#ifdef PICOJSON_USE_INT64
  bool set_int64(int64_t) { return true; }
#endif
  bool set_number(double) { return true; }
  template <typename C> bool parse_string(C &in) {
    dummy_str s;
    return detail::parse_string_body(s, in);
  }
  bool parse_array_start() { if (depths_ == 0) return false; --depths_; return true; }
  template <typename C> bool parse_array_item(C &in, size_t) { return _parse(*this, in); }
  bool parse_array_stop(size_t) { ++depths_; return true; }
  bool parse_object_start() { if (depths_ == 0) return false; --depths_; return true; }
  template <typename C> bool parse_object_item(C &in, const std::string &) { ++depths_; return _parse(*this, in); }
  bool parse_object_stop() { return true; }

private:
  size_t depths_;
};

// --- Core recursive descent ---

template <typename Context, typename Iter>
inline bool _parse(Context &ctx, detail::cursor<Iter> &in) {
  in.skip_whitespace();
  int ch = in.peek();
  switch (ch) {
  case 'n':
    return in.match("ull", 3) && ctx.set_null();
  case 'f':
    return in.match("alse", 4) && ctx.set_bool(false);
  case 't':
    return in.match("rue", 3) && ctx.set_bool(true);
  case '"':
    return ctx.parse_string(in);
  case '[': {
    if (!ctx.parse_array_start()) return false;
    size_t idx = 0;
    if (in.expect(']')) return ctx.parse_array_stop(idx);
    do {
      if (!ctx.parse_array_item(in, idx)) return false;
      ++idx;
    } while (in.expect(','));
    return in.expect(']') && ctx.parse_array_stop(idx);
  }
  case '{': {
    if (!ctx.parse_object_start()) return false;
    if (in.expect('}')) return ctx.parse_object_stop();
    do {
      if (!in.expect('"')) return false;
      std::string key;
      if (!detail::parse_string_body(key, in)) return false;
      if (!in.expect(':')) return false;
      if (!ctx.parse_object_item(in, key)) return false;
    } while (in.expect(','));
    return in.expect('}') && ctx.parse_object_stop();
  }
  default:
    if ((ch >= '0' && ch <= '9') || ch == '-') {
      in.putback();
      std::string num = detail::collect_number(in);
      if (num.empty()) return false;
#ifdef PICOJSON_USE_INT64
      {
        errno = 0;
        char *endp = nullptr;
        long long ival = strtoll(num.c_str(), &endp, 10);
        if (errno == 0 && endp == num.c_str() + num.size() &&
            ival >= std::numeric_limits<int64_t>::min() &&
            ival <= std::numeric_limits<int64_t>::max()) {
          ctx.set_int64(static_cast<int64_t>(ival));
          return true;
        }
      }
#endif
      char *endp = nullptr;
      double f = std::strtod(num.c_str(), &endp);
      if (endp == num.c_str() + num.size()) {
        if (std::isinf(f) || std::isnan(f)) return false;
        ctx.set_number(f);
        return true;
      }
      return false;
    }
    break;
  }
  in.putback();
  return false;
}

template <typename Context, typename Iter>
inline Iter _parse(Context &ctx, const Iter &first, const Iter &last, std::string *err) {
  detail::cursor<Iter> in(first, last);
  if (!_parse(ctx, in) && err) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "syntax error at line %d near: ", in.line());
    *err = buf;
    for (;;) {
      int ch = in.peek();
      if (ch == -1 || ch == '\n') break;
      if (ch >= ' ') err->push_back(static_cast<char>(ch));
    }
  }
  return in.position();
}

template <typename Iter>
inline Iter parse(value &out, const Iter &first, const Iter &last, std::string *err) {
  default_parse_context<Iter> ctx(&out);
  return _parse(ctx, first, last, err);
}

inline std::string parse(value &out, const std::string &s) {
  std::string err;
  parse(out, s.begin(), s.end(), &err);
  return err;
}

inline std::string parse(value &out, std::istream &is) {
  std::string err;
  parse(out, std::istreambuf_iterator<char>(is.rdbuf()),
        std::istreambuf_iterator<char>(), &err);
  return err;
}

// Obsolete overload retained for compatibility.
template <typename Iter>
inline std::string parse(value &out, Iter &pos, const Iter &last) {
  std::string err;
  pos = parse(out, pos, last, &err);
  return err;
}

// ---------------------------------------------------------------------------
// Comparison
// ---------------------------------------------------------------------------

inline bool operator==(const value &x, const value &y) {
  if (x.is<null>()) return y.is<null>();
  if (x.is<bool>()) return y.is<bool>() && x.get<bool>() == y.get<bool>();
  if (x.is<double>()) return y.is<double>() && x.get<double>() == y.get<double>();
  if (x.is<std::string>()) return y.is<std::string>() && x.get<std::string>() == y.get<std::string>();
  if (x.is<array>()) return y.is<array>() && x.get<array>() == y.get<array>();
  if (x.is<object>()) return y.is<object>() && x.get<object>() == y.get<object>();
  PICOJSON_ASSERT(0);
  return false;
}

inline bool operator!=(const value &x, const value &y) {
  return !(x == y);
}

} // namespace picojson

// ---------------------------------------------------------------------------
// Stream operators
// ---------------------------------------------------------------------------

inline std::istream &operator>>(std::istream &is, picojson::value &x) {
  std::string err = picojson::parse(x, is);
  if (!err.empty()) {
    is.setstate(std::ios::failbit);
  }
  return is;
}

inline std::ostream &operator<<(std::ostream &os, const picojson::value &x) {
  x.serialize(std::ostream_iterator<char>(os));
  return os;
}

namespace std {
template <> inline void swap(picojson::value &x, picojson::value &y) noexcept {
  x.swap(y);
}
}

#endif // PICOJSON_H
