#pragma once

#include "ros2sa/model.hpp"

#include <string>
#include <string_view>

namespace ros2sa {

std::string stable_id(std::string_view kind, std::string_view stable_key,
                      const SourceLocation& location);

}  // namespace ros2sa
