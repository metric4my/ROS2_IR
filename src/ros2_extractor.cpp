#include "ros2sa/ros2_extractor.hpp"
#include "ros2sa/callable_resolver.hpp"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendAction.h>
#include <clang/Index/USRGeneration.h>
#include <clang/Tooling/Tooling.h>
#include <llvm/ADT/SmallString.h>

#include <filesystem>
#include <map>
#include <set>

namespace ros2sa {
namespace {
std::optional<std::string> make_usr(const clang::Decl* declaration) {
  if (!declaration) return std::nullopt;
  llvm::SmallString<128> buffer;
  if (clang::index::generateUSRForDecl(declaration->getCanonicalDecl(), buffer)) return std::nullopt;
  return buffer.str().str();
}
SourceLocation where(const clang::ASTContext& context, clang::SourceLocation location) {
  const auto& sm = context.getSourceManager();
  location = sm.getSpellingLoc(location);
  if (location.isInvalid()) return {};
  return {sm.getFilename(location).str(), sm.getSpellingLineNumber(location), sm.getSpellingColumnNumber(location)};
}
bool project_location(const std::filesystem::path& root, const SourceLocation& location) {
  if (location.file.empty()) return false;
  const auto relative = std::filesystem::absolute(location.file).lexically_normal().lexically_relative(root);
  return !relative.empty() && *relative.begin() != "..";
}
std::string value_key(const clang::ValueDecl* declaration, const clang::ASTContext& context) {
  if (const auto id = make_usr(declaration)) return *id;
  const auto location = where(context, declaration->getLocation());
  return "local:" + declaration->getQualifiedNameAsString() + "@" + location.file + ":" +
      std::to_string(location.line) + ":" + std::to_string(location.column);
}
const clang::ValueDecl* referenced_value(const clang::Expr* expression) {
  if (!expression) return nullptr;
  expression = expression->IgnoreParenImpCasts();
  if (const auto* reference = llvm::dyn_cast<clang::DeclRefExpr>(expression)) return reference->getDecl();
  if (const auto* member = llvm::dyn_cast<clang::MemberExpr>(expression)) return member->getMemberDecl();
  return nullptr;
}
const clang::CallExpr* underlying_call(const clang::Expr* expression) {
  if (!expression) return nullptr;
  expression = expression->IgnoreParenImpCasts();
  if (const auto* cleanup = llvm::dyn_cast<clang::ExprWithCleanups>(expression)) return underlying_call(cleanup->getSubExpr());
  return llvm::dyn_cast<clang::CallExpr>(expression);
}
std::string callee_name(const clang::CallExpr* call) {
  return call && call->getDirectCallee() ? call->getDirectCallee()->getQualifiedNameAsString() : std::string();
}
std::string enum_name(const clang::Expr* expression) {
  if (const auto* value = referenced_value(expression)) return value->getNameAsString();
  return "Unresolved";
}

bool derives_node(const clang::CXXRecordDecl* record, const SemanticCatalog& catalog,
                  std::set<const clang::CXXRecordDecl*>& seen) {
  if (!record || !seen.insert(record->getCanonicalDecl()).second) return false;
  if (catalog.is_node_type(record->getQualifiedNameAsString())) return true;
  const auto* definition = record->getDefinition();
  if (!definition) return false;
  for (const auto& base : definition->bases()) {
    if (const auto* base_record = base.getType()->getAsCXXRecordDecl())
      if (derives_node(base_record, catalog, seen)) return true;
  }
  return false;
}
bool is_node_record(const clang::CXXRecordDecl* record, const SemanticCatalog& catalog) {
  std::set<const clang::CXXRecordDecl*> seen;
  return derives_node(record, catalog, seen) && !catalog.is_node_type(record->getQualifiedNameAsString());
}
const clang::CXXRecordDecl* node_record_from_type(clang::QualType type, const SemanticCatalog& catalog) {
  type = type.getNonReferenceType().getCanonicalType();
  if (type->isPointerType()) return node_record_from_type(type->getPointeeType(), catalog);
  const auto* record = type->getAsCXXRecordDecl();
  if (record && is_node_record(record, catalog)) return record;
  if (const auto* specialization = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(record)) {
    for (const auto& argument : specialization->getTemplateArgs().asArray())
      if (argument.getKind() == clang::TemplateArgument::Type)
        if (const auto* nested = node_record_from_type(argument.getAsType(), catalog)) return nested;
  }
  return nullptr;
}
const clang::CXXRecordDecl* executor_record_from_type(clang::QualType type, const SemanticCatalog& catalog) {
  type = type.getNonReferenceType().getCanonicalType();
  if (type->isPointerType()) return executor_record_from_type(type->getPointeeType(), catalog);
  const auto* record = type->getAsCXXRecordDecl();
  if (record && catalog.is_executor_type(record->getQualifiedNameAsString())) return record;
  return nullptr;
}

class ExtractionVisitor final : public clang::RecursiveASTVisitor<ExtractionVisitor> {
 public:
  ExtractionVisitor(clang::ASTContext& context, std::filesystem::path root,
      const SemanticCatalog& catalog, ProjectFacts& output)
      : context_(context), root_(std::move(root)), catalog_(catalog), output_(output), resolver_(context) {}

  bool VisitCXXRecordDecl(clang::CXXRecordDecl* record) {
    const auto location = where(context_, record->getLocation());
    if (!record->isThisDeclarationADefinition() || !project_location(root_, location) || !is_node_record(record, catalog_)) return true;
    if (const auto id = make_usr(record)) output_.nodes.push_back({*id, record->getNameAsString(), record->getQualifiedNameAsString(), location});
    return true;
  }

  bool TraverseCXXMethodDecl(clang::CXXMethodDecl* method) {
    const auto* previous = current_record_;
    current_record_ = method ? method->getParent() : nullptr;
    const bool result = clang::RecursiveASTVisitor<ExtractionVisitor>::TraverseCXXMethodDecl(method);
    current_record_ = previous;
    return result;
  }
  bool TraverseCXXConstructorDecl(clang::CXXConstructorDecl* method) {
    const auto* previous = current_record_;
    current_record_ = method ? method->getParent() : nullptr;
    const bool result = clang::RecursiveASTVisitor<ExtractionVisitor>::TraverseCXXConstructorDecl(method);
    current_record_ = previous;
    return result;
  }
  bool TraverseCXXDestructorDecl(clang::CXXDestructorDecl* method) {
    const auto* previous = current_record_;
    current_record_ = method ? method->getParent() : nullptr;
    const bool result = clang::RecursiveASTVisitor<ExtractionVisitor>::TraverseCXXDestructorDecl(method);
    current_record_ = previous;
    return result;
  }
  bool TraverseCXXConversionDecl(clang::CXXConversionDecl* method) {
    const auto* previous = current_record_;
    current_record_ = method ? method->getParent() : nullptr;
    const bool result = clang::RecursiveASTVisitor<ExtractionVisitor>::TraverseCXXConversionDecl(method);
    current_record_ = previous;
    return result;
  }

  bool VisitVarDecl(clang::VarDecl* variable) {
    if (variable->getInit()) resolver_.bind(variable, variable->getInit());
    if (const auto* referenced = referenced_value(variable->getInit()))
      entity_aliases_[value_key(variable, context_)] = value_key(referenced, context_);
    const auto location = where(context_, variable->getLocation());
    if (!project_location(root_, location)) return true;
    if (const auto* executor = executor_record_from_type(variable->getType(), catalog_);
        executor && !(variable->getType()->isReferenceType() && referenced_value(variable->getInit())))
      output_.executors.push_back({value_key(variable, context_), executor->getQualifiedNameAsString(), location});
    if (const auto* call = underlying_call(variable->getInit()); call && callee_name(call) == catalog_.callback_group_factory().qualified_name) {
      const auto key = value_key(variable, context_);
      const auto arg = catalog_.callback_group_factory().group_type_arg;
      output_.callbackgroups.push_back({key, arg < call->getNumArgs() ? enum_name(call->getArg(arg)) : "Unresolved",
          current_node_key(), false, location});
    }
    return true;
  }

  bool VisitBinaryOperator(clang::BinaryOperator* operation) {
    if (!operation->isAssignmentOp()) return true;
    const auto* target = referenced_value(operation->getLHS());
    if (target) resolver_.bind(target, operation->getRHS());
    if (target) {
      if (const auto* referenced = referenced_value(operation->getRHS()))
        entity_aliases_[value_key(target, context_)] = resolve_entity_key(value_key(referenced, context_));
      if (const auto* call = underlying_call(operation->getRHS());
          call && callee_name(call) == catalog_.callback_group_factory().qualified_name) {
        const auto location = where(context_, operation->getLHS()->getExprLoc());
        const auto arg = catalog_.callback_group_factory().group_type_arg;
        output_.callbackgroups.push_back({value_key(target, context_),
            arg < call->getNumArgs() ? enum_name(call->getArg(arg)) : "Unresolved",
            current_node_key(), false, location});
      }
    }
    const auto* member = llvm::dyn_cast<clang::MemberExpr>(operation->getLHS()->IgnoreParenImpCasts());
    if (!member) return true;
    bool callback_group_field = false;
    for (const auto& factory : catalog_.callback_factories())
      callback_group_field |= factory.callback_group_field && *factory.callback_group_field == member->getMemberNameInfo().getAsString();
    if (!callback_group_field) return true;
    const auto* options = referenced_value(member->getBase());
    const auto* group = referenced_value(operation->getRHS());
    if (options && group) option_groups_[value_key(options, context_)] = resolve_entity_key(value_key(group, context_));
    return true;
  }

  bool VisitCallExpr(clang::CallExpr* call) {
    const auto location = where(context_, call->getExprLoc());
    if (!project_location(root_, location)) return true;
    const auto name = callee_name(call);
    if (const auto* factory = catalog_.callback_factory(name)) {
      std::optional<std::string> function, group;
      if (factory->callback_arg < call->getNumArgs()) function = resolver_.resolve(call->getArg(factory->callback_arg));
      if (factory->callback_group_arg && *factory->callback_group_arg < call->getNumArgs()) {
        if (const auto* declaration = referenced_value(call->getArg(*factory->callback_group_arg))) group = resolve_entity_key(value_key(declaration, context_));
      }
      if (!group && factory->options_arg && *factory->options_arg < call->getNumArgs()) {
        if (const auto* options = referenced_value(call->getArg(*factory->options_arg))) {
          const auto found = option_groups_.find(value_key(options, context_));
          if (found != option_groups_.end()) group = found->second;
        }
      }
      const auto callee = make_usr(call->getDirectCallee()).value_or(name);
      const auto key = callee + "@" + location.file + ":" + std::to_string(location.line) + ":" + std::to_string(location.column);
      output_.callbacks.push_back({key, factory->kind, function, current_node_key(), group, location});
    }
    if (const auto* member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call)) handle_executor_call(member, name, location);
    if (catalog_.is_spin_api(name) && call->getNumArgs() > 0) {
      const auto node = node_key_from_expression(call->getArg(0));
      const auto key = name + "@" + location.file + ":" + std::to_string(location.line) + ":" + std::to_string(location.column);
      output_.spins.push_back({key, "free", std::nullopt, node, location});
    }
    return true;
  }

 private:
  std::optional<std::string> current_node_key() const {
    if (current_record_ && is_node_record(current_record_, catalog_)) return make_usr(current_record_);
    return std::nullopt;
  }
  std::optional<std::string> node_key_from_expression(const clang::Expr* expression) const {
    const auto* record = node_record_from_type(expression->getType(), catalog_);
    return record ? make_usr(record) : std::nullopt;
  }
  std::string resolve_entity_key(std::string key) const {
    std::set<std::string> seen;
    while (seen.insert(key).second) {
      const auto found = entity_aliases_.find(key);
      if (found == entity_aliases_.end()) break;
      key = found->second;
    }
    return key;
  }
  void handle_executor_call(const clang::CXXMemberCallExpr* call, const std::string& name, const SourceLocation& location) {
    const auto* receiver = referenced_value(call->getImplicitObjectArgument());
    if (!receiver) return;
    const auto executor_key = resolve_entity_key(value_key(receiver, context_));
    if (catalog_.is_executor_add_node_api(name) && call->getNumArgs() > 0) {
      if (const auto node = node_key_from_expression(call->getArg(0))) output_.executor_nodes.push_back({executor_key, *node});
    } else if (catalog_.is_executor_add_callback_group_api(name) && call->getNumArgs() > 0) {
      if (const auto* group = referenced_value(call->getArg(0))) output_.executor_callbackgroups.push_back({executor_key, resolve_entity_key(value_key(group, context_))});
    } else if (catalog_.is_executor_spin_api(name)) {
      const auto key = name + "@" + location.file + ":" + std::to_string(location.line) + ":" + std::to_string(location.column);
      output_.spins.push_back({key, "member", executor_key, std::nullopt, location});
    }
  }
  clang::ASTContext& context_;
  std::filesystem::path root_;
  const SemanticCatalog& catalog_;
  ProjectFacts& output_;
  CallableResolver resolver_;
  const clang::CXXRecordDecl* current_record_ = nullptr;
  std::map<std::string, std::string> option_groups_;
  std::map<std::string, std::string> entity_aliases_;
};

class ExtractionConsumer final : public clang::ASTConsumer {
 public:
  ExtractionConsumer(clang::ASTContext& context, const std::string& root,
      const SemanticCatalog& catalog, ProjectFacts& output)
      : visitor_(context, std::filesystem::absolute(root).lexically_normal(), catalog, output) {}
  void HandleTranslationUnit(clang::ASTContext& context) override { visitor_.TraverseDecl(context.getTranslationUnitDecl()); }
 private: ExtractionVisitor visitor_;
};
class ExtractionAction final : public clang::ASTFrontendAction {
 public:
  ExtractionAction(std::string root, const SemanticCatalog& catalog, ProjectFacts& output)
      : root_(std::move(root)), catalog_(catalog), output_(output) {}
  std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance& compiler, llvm::StringRef) override {
    return std::make_unique<ExtractionConsumer>(compiler.getASTContext(), root_, catalog_, output_);
  }
 private: std::string root_; const SemanticCatalog& catalog_; ProjectFacts& output_;
};
class ExtractionFactory final : public clang::tooling::FrontendActionFactory {
 public:
  ExtractionFactory(std::string root, const SemanticCatalog& catalog, ProjectFacts& output)
      : root_(std::move(root)), catalog_(catalog), output_(output) {}
  std::unique_ptr<clang::FrontendAction> create() override { return std::make_unique<ExtractionAction>(root_, catalog_, output_); }
 private: std::string root_; const SemanticCatalog& catalog_; ProjectFacts& output_;
};
}  // namespace

int Ros2Extractor::extract(const clang::tooling::CompilationDatabase& database,
    const std::vector<std::string>& sources, const std::string& project_root,
    const SemanticCatalog& catalog, const GlobalSymbolIndex&, ProjectFacts& output) const {
  clang::tooling::ClangTool tool(database, sources);
  ExtractionFactory factory(project_root, catalog, output);
  return tool.run(&factory);
}
}  // namespace ros2sa
