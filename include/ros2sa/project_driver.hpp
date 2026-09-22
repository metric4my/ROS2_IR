#pragma once

#include "ros2sa/model.hpp"

#include <filesystem>
#include <optional>

namespace ros2sa {
struct ProjectOptions {
  std::filesystem::path project_root;
  std::filesystem::path build_root;
  std::optional<std::filesystem::path> compilation_database;
  std::filesystem::path semantics;
};

class ProjectDriver {
 public:
  ProjectModel analyze(const ProjectOptions& options) const;
};
}  // namespace ros2sa
