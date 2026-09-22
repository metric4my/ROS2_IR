#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace clang { class ASTContext; class Expr; class ValueDecl; }

namespace ros2sa {
class CallableResolver {
 public:
  explicit CallableResolver(clang::ASTContext& context) : context_(context) {}
  void bind(const clang::ValueDecl* target, const clang::Expr* value);
  std::optional<std::string> resolve(const clang::Expr* expression) const;

 private:
  std::optional<std::string> resolve_impl(const clang::Expr* expression,
      std::unordered_set<const clang::ValueDecl*>& visited) const;
  clang::ASTContext& context_;
  std::unordered_map<const clang::ValueDecl*, const clang::Expr*> bindings_;
};
}  // namespace ros2sa
