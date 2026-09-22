#include "ros2sa/simple_json.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace ros2sa::json {

const Value::Object& Value::object() const {
  if (!is_object()) throw Error("expected JSON object");
  return std::get<Object>(storage);
}
const Value::Array& Value::array() const {
  if (!is_array()) throw Error("expected JSON array");
  return std::get<Array>(storage);
}
const std::string& Value::string() const {
  if (!std::holds_alternative<std::string>(storage)) throw Error("expected JSON string");
  return std::get<std::string>(storage);
}
double Value::number() const {
  if (!std::holds_alternative<double>(storage)) throw Error("expected JSON number");
  return std::get<double>(storage);
}
const Value* Value::get(const std::string& key) const {
  if (!is_object()) return nullptr;
  const auto found = object().find(key);
  return found == object().end() ? nullptr : &found->second;
}

namespace {
class Parser {
 public:
  explicit Parser(const std::string& input) : input_(input) {}
  Value run() {
    Value value = parse_value();
    whitespace();
    if (position_ != input_.size()) fail("trailing characters");
    return value;
  }

 private:
  Value parse_value() {
    whitespace();
    if (position_ == input_.size()) fail("unexpected end of input");
    switch (input_[position_]) {
      case '{': return Value{parse_object()};
      case '[': return Value{parse_array()};
      case '"': return Value{parse_string()};
      case 't': literal("true"); return Value{true};
      case 'f': literal("false"); return Value{false};
      case 'n': literal("null"); return Value{nullptr};
      default: return Value{parse_number()};
    }
  }
  Value::Object parse_object() {
    consume('{');
    Value::Object object;
    whitespace();
    if (take('}')) return object;
    do {
      whitespace();
      if (position_ == input_.size() || input_[position_] != '"') fail("expected object key");
      auto key = parse_string();
      whitespace(); consume(':');
      if (!object.emplace(std::move(key), parse_value()).second) fail("duplicate object key");
      whitespace();
    } while (take(','));
    consume('}');
    return object;
  }
  Value::Array parse_array() {
    consume('[');
    Value::Array array;
    whitespace();
    if (take(']')) return array;
    do { array.push_back(parse_value()); whitespace(); } while (take(','));
    consume(']');
    return array;
  }
  std::string parse_string() {
    consume('"');
    std::string value;
    while (position_ < input_.size()) {
      char c = input_[position_++];
      if (c == '"') return value;
      if (static_cast<unsigned char>(c) < 0x20) fail("control character in string");
      if (c != '\\') { value.push_back(c); continue; }
      if (position_ == input_.size()) fail("unterminated escape");
      const char escaped = input_[position_++];
      switch (escaped) {
        case '"': case '\\': case '/': value.push_back(escaped); break;
        case 'b': value.push_back('\b'); break;
        case 'f': value.push_back('\f'); break;
        case 'n': value.push_back('\n'); break;
        case 'r': value.push_back('\r'); break;
        case 't': value.push_back('\t'); break;
        default: fail("unsupported JSON escape; use UTF-8 text directly");
      }
    }
    fail("unterminated string");
  }
  double parse_number() {
    const char* begin = input_.c_str() + position_;
    char* end = nullptr;
    const double number = std::strtod(begin, &end);
    if (end == begin || !std::isfinite(number)) fail("invalid number");
    position_ += static_cast<std::size_t>(end - begin);
    return number;
  }
  void literal(const char* text) {
    const std::string expected(text);
    if (input_.compare(position_, expected.size(), expected) != 0) fail("invalid literal");
    position_ += expected.size();
  }
  void whitespace() { while (position_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[position_]))) ++position_; }
  bool take(char c) { if (position_ < input_.size() && input_[position_] == c) { ++position_; return true; } return false; }
  void consume(char c) { whitespace(); if (!take(c)) fail(std::string("expected '") + c + "'"); }
  [[noreturn]] void fail(const std::string& message) const { throw Error(message + " at byte " + std::to_string(position_)); }
  const std::string& input_;
  std::size_t position_ = 0;
};
}  // namespace

Value parse(const std::string& input) { return Parser(input).run(); }

std::string escape(const std::string& input) {
  std::ostringstream output;
  output << '"';
  for (const unsigned char c : input) {
    switch (c) {
      case '"': output << "\\\""; break;
      case '\\': output << "\\\\"; break;
      case '\b': output << "\\b"; break;
      case '\f': output << "\\f"; break;
      case '\n': output << "\\n"; break;
      case '\r': output << "\\r"; break;
      case '\t': output << "\\t"; break;
      default:
        if (c < 0x20) output << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        else output << static_cast<char>(c);
    }
  }
  output << '"';
  return output.str();
}

}  // namespace ros2sa::json
