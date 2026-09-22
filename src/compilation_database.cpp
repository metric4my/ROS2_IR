#include "ros2sa/compilation_database.hpp"

#include <algorithm>
#include <set>

namespace ros2sa {
std::vector<std::filesystem::path> discover_compilation_databases(
    const std::filesystem::path& build_root,
    const std::optional<std::filesystem::path>& explicit_database) {
  if (explicit_database) {
    if (!std::filesystem::is_regular_file(*explicit_database))
      throw CompilationDatabaseError("compilation database does not exist: " + explicit_database->string());
    return {std::filesystem::weakly_canonical(*explicit_database)};
  }
  if (!std::filesystem::is_directory(build_root))
    throw CompilationDatabaseError("build root does not exist: " + build_root.string());
  std::set<std::filesystem::path> unique;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(
           build_root, std::filesystem::directory_options::skip_permission_denied)) {
    if (entry.is_regular_file() && entry.path().filename() == "compile_commands.json")
      unique.insert(std::filesystem::weakly_canonical(entry.path()));
  }
  if (unique.empty()) throw CompilationDatabaseError("no compile_commands.json found below: " + build_root.string());
  return {unique.begin(), unique.end()};
}
}  // namespace ros2sa
