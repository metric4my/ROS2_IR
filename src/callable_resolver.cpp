#include "ros2sa/callable_resolver.hpp"

#include <clang/AST/ASTContext.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExprCXX.h>
#include <clang/Index/USRGeneration.h>
#include <llvm/ADT/SmallString.h>

namespace ros2sa {
namespace {
std::optional<std::string> usr(const clang::Decl* declaration) {
  if (!declaration) return std::nullopt;
  llvm::SmallString<128> buffer;
  if (clang::index::generateUSRForDecl(declaration->getCanonicalDecl(), buffer)) return std::nullopt;
  return buffer.str().str();
}
}  // namespace

void CallableResolver::bind(const clang::ValueDecl* target, const clang::Expr* value) {
  if (target && value)
    bindings_[llvm::cast<clang::ValueDecl>(target->getCanonicalDecl())] = value;
}

std::optional<std::string> CallableResolver::resolve(const clang::Expr* expression) const {
  std::unordered_set<const clang::ValueDecl*> visited;
  return resolve_impl(expression, visited);
}

std::optional<std::string> CallableResolver::resolve_impl(
    const clang::Expr* expression, std::unordered_set<const clang::ValueDecl*>& visited) const {
  if (!expression) return std::nullopt;
  expression = expression->IgnoreParenImpCasts();
  if (const auto* cleanup = llvm::dyn_cast<clang::ExprWithCleanups>(expression))
    return resolve_impl(cleanup->getSubExpr(), visited);
  if (const auto* temporary = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
    return resolve_impl(temporary->getSubExpr(), visited);
  if (const auto* temporary = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(expression))
    return resolve_impl(temporary->getSubExpr(), visited);
  if (const auto* unary = llvm::dyn_cast<clang::UnaryOperator>(expression))
    return resolve_impl(unary->getSubExpr(), visited);
  if (const auto* lambda = llvm::dyn_cast<clang::LambdaExpr>(expression))
    return usr(lambda->getCallOperator());
  if (const auto* reference = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
    const auto* declaration = llvm::cast<clang::ValueDecl>(reference->getDecl()->getCanonicalDecl());
    if (llvm::isa<clang::FunctionDecl>(declaration)) return usr(declaration);
    if (!visited.insert(declaration).second) return std::nullopt;
    const auto bound = bindings_.find(declaration);
    if (bound != bindings_.end()) return resolve_impl(bound->second, visited);
    if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(declaration))
      return resolve_impl(variable->getAnyInitializer(), visited);
    return std::nullopt;
  }
  if (const auto* member = llvm::dyn_cast<clang::MemberExpr>(expression))
    return usr(member->getMemberDecl());
  if (const auto* construct = llvm::dyn_cast<clang::CXXConstructExpr>(expression)) {
    if (construct->getNumArgs() == 1) return resolve_impl(construct->getArg(0), visited);
    return std::nullopt;
  }
  if (const auto* call = llvm::dyn_cast<clang::CallExpr>(expression)) {
    const auto* callee = call->getDirectCallee();
    if (callee && callee->getQualifiedNameAsString() == "std::bind" && call->getNumArgs() > 0)
      return resolve_impl(call->getArg(0), visited);
    if (callee) return usr(callee);
  }
  return std::nullopt;
}
}  // namespace ros2sa
