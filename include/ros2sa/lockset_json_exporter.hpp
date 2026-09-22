#pragma once

#include "ros2sa/lockset_model.hpp"

#include <string>
#include <vector>

namespace ros2sa {
std::vector<std::string> validate_lockset_sidecar(const LocksetSidecar& model);
std::string export_lockset_json(const LocksetSidecar& model);
}  // namespace ros2sa
