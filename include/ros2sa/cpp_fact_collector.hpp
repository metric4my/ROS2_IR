#pragma once

#include "ros2sa/clang_semantic_service.hpp"

namespace clang { class ASTContext; }

namespace ros2sa {

// Clang AST/CFG pointers remain within this translation-unit collection call.
// All emitted project facts contain only stable, serializable values.
class CppFactCollector {
 public:
  void collect(clang::ASTContext& context, GlobalSymbolIndex& symbols,
               CppProjectFacts& facts) const;
  void collect(clang::ASTContext& context, const std::string& project_root,
               GlobalSymbolIndex& symbols, CppProjectFacts& facts) const;
};

}  // namespace ros2sa
