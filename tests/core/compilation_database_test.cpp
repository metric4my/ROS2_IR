#include "test.hpp"
#include "ros2sa/compilation_database.hpp"

#include <filesystem>
#include <fstream>

using namespace ros2sa;

TEST_CASE("explicit compilation database must exist") {
  bool rejected = false;
  try { (void)discover_compilation_databases(".", std::filesystem::path("definitely-missing.json")); }
  catch (const CompilationDatabaseError&) { rejected = true; }
  CHECK(rejected);
}

TEST_CASE("colcon discovery finds and sorts package databases") {
  const auto root = std::filesystem::temp_directory_path() / "ros2sa-discovery-test";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "pkg_b");
  std::filesystem::create_directories(root / "pkg_a");
  std::ofstream(root / "pkg_b" / "compile_commands.json") << "[]";
  std::ofstream(root / "pkg_a" / "compile_commands.json") << "[]";
  const auto databases = discover_compilation_databases(root, std::nullopt);
  CHECK_EQ(databases.size(), std::size_t{2});
  CHECK(databases[0].generic_string() < databases[1].generic_string());
  std::filesystem::remove_all(root);
}
