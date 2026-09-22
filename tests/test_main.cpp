#include "test.hpp"

#include <iostream>

int main() {
  int failures = 0;
  for (const auto& test : ros2sa::test::registry()) {
    try {
      test.second();
      std::cout << "PASS " << test.first << '\n';
    } catch (const std::exception& error) {
      ++failures;
      std::cerr << "FAIL " << test.first << ": " << error.what() << '\n';
    }
  }
  std::cout << ros2sa::test::registry().size() << " tests, " << failures << " failures\n";
  return failures == 0 ? 0 : 1;
}
