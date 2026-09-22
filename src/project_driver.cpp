#include "ros2sa/project_driver.hpp"

#include "ros2sa/clang_semantic_service.hpp"
#include "ros2sa/compilation_database.hpp"
#include "ros2sa/project_aggregator.hpp"
#include "ros2sa/ros2_extractor.hpp"
#include "ros2sa/semantic_catalog.hpp"

#include <clang/Tooling/JSONCompilationDatabase.h>

#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ros2sa {
ProjectModel ProjectDriver::analyze(const ProjectOptions& options) const {
  const auto paths = discover_compilation_databases(options.build_root, options.compilation_database);
  struct Database { std::unique_ptr<clang::tooling::JSONCompilationDatabase> value; std::vector<std::string> files; };
  std::vector<Database> databases;
  for (const auto& path : paths) {
    std::string error;
    auto database = clang::tooling::JSONCompilationDatabase::loadFromFile(
        path.string(), error, clang::tooling::JSONCommandLineSyntax::AutoDetect);
    if (!database) throw std::runtime_error("cannot load " + path.string() + ": " + error);
    auto files = database->getAllFiles();
    if (files.empty()) throw std::runtime_error("compilation database has no translation units: " + path.string());
    databases.push_back({std::move(database), std::move(files)});
  }

  const auto catalog = SemanticCatalog::from_file(options.semantics.string());
  GlobalSymbolIndex symbols;
  CppProjectFacts cpp_facts;
  ClangSemanticService semantic_service;
  for (const auto& database : databases) {
    if (semantic_service.collect(*database.value, database.files, options.project_root.string(), symbols, cpp_facts) != 0)
      throw std::runtime_error("Clang semantic pass failed");
  }

  ProjectFacts ros2_facts;
  Ros2Extractor extractor;
  for (const auto& database : databases) {
    if (extractor.extract(*database.value, database.files, options.project_root.string(), catalog, symbols, ros2_facts) != 0)
      throw std::runtime_error("Clang ROS2 extraction pass failed");
  }
  return ProjectAggregator(options.project_root).aggregate(ros2_facts);
}
}  // namespace ros2sa
