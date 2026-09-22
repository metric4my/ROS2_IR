#pragma once

#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ros2sa::test {

using Test = std::pair<std::string, std::function<void()>>;
inline std::vector<Test>& registry() { static std::vector<Test> tests; return tests; }

struct Registrar {
  Registrar(std::string name, std::function<void()> function) {
    registry().emplace_back(std::move(name), std::move(function));
  }
};

template <typename Actual, typename Expected>
void equal(const Actual& actual, const Expected& expected, const char* expression) {
  if (!(actual == expected)) {
    std::ostringstream message;
    message << "expected equality: " << expression;
    throw std::runtime_error(message.str());
  }
}

inline void truth(bool value, const char* expression) {
  if (!value) throw std::runtime_error(std::string("expected true: ") + expression);
}

}  // namespace ros2sa::test

#define ROS2SA_CONCAT_INNER(a, b) a##b
#define ROS2SA_CONCAT(a, b) ROS2SA_CONCAT_INNER(a, b)
#define TEST_CASE(name) \
  static void ROS2SA_CONCAT(test_, __LINE__)(); \
  static ::ros2sa::test::Registrar ROS2SA_CONCAT(registrar_, __LINE__)(name, ROS2SA_CONCAT(test_, __LINE__)); \
  static void ROS2SA_CONCAT(test_, __LINE__)()
#define CHECK(expression) ::ros2sa::test::truth(static_cast<bool>(expression), #expression)
#define CHECK_EQ(actual, expected) ::ros2sa::test::equal((actual), (expected), #actual " == " #expected)
