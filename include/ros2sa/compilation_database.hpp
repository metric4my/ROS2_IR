#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ros2sa {
class CompilationDatabaseError : public std::runtime_error { using std::runtime_error::runtime_error; };
std::vector<std::filesystem::path> discover_compilation_databases(
    const std::filesystem::path& build_root,
    const std::optional<std::filesystem::path>& explicit_database);
}  // namespace ros2sa
