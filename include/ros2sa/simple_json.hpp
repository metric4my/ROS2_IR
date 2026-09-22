#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace ros2sa::json {

class Error : public std::runtime_error { using std::runtime_error::runtime_error; };

struct Value {
  using Array = std::vector<Value>;
  using Object = std::map<std::string, Value>;
  using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
  Storage storage;

  bool is_object() const { return std::holds_alternative<Object>(storage); }
  bool is_array() const { return std::holds_alternative<Array>(storage); }
  const Object& object() const;
  const Array& array() const;
  const std::string& string() const;
  double number() const;
  const Value* get(const std::string& key) const;
};

Value parse(const std::string& input);
std::string escape(const std::string& input);

}  // namespace ros2sa::json
