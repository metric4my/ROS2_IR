#pragma once

#include "ros2sa/global_symbol_index.hpp"
#include "ros2sa/project_aggregator.hpp"
#include "ros2sa/semantic_catalog.hpp"

#include <string>
#include <vector>

namespace clang::tooling { class CompilationDatabase; }

namespace ros2sa {
class Ros2Extractor {
 public:
  int extract(const clang::tooling::CompilationDatabase& database,
              const std::vector<std::string>& sources,
              const std::string& project_root,
              const SemanticCatalog& catalog,
              const GlobalSymbolIndex& symbols,
              ProjectFacts& output) const;
};
}  // namespace ros2sa
