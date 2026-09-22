#include "ros2sa/clang_semantic_service.hpp"
#include "ros2sa/cpp_fact_collector.hpp"

#include <clang/AST/ASTConsumer.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/ASTTypeTraits.h>
#include <clang/AST/ParentMapContext.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendAction.h>
#include <clang/Index/USRGeneration.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Tooling/Tooling.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/Config/llvm-config.h>
#if LLVM_VERSION_MAJOR == 15
#include <llvm/ADT/Optional.h>
#endif

#include <filesystem>

namespace ros2sa {
namespace {
std::optional<std::string> make_usr(const clang::Decl* declaration) {
  if (!declaration) return std::nullopt;
  llvm::SmallString<128> buffer;
  if (clang::index::generateUSRForDecl(declaration->getCanonicalDecl(), buffer)) return std::nullopt;
  return buffer.str().str();
}
SourceLocation source_location(const clang::SourceManager& source_manager, clang::SourceLocation location) {
  location = source_manager.getSpellingLoc(location);
  if (location.isInvalid()) return {};
  return {source_manager.getFilename(location).str(), source_manager.getSpellingLineNumber(location),
          source_manager.getSpellingColumnNumber(location)};
}
bool belongs_to(const std::filesystem::path& root, const SourceLocation& location) {
  if (location.file.empty()) return false;
  const auto path = std::filesystem::absolute(location.file).lexically_normal();
  const auto relative = path.lexically_relative(root);
  return !relative.empty() && *relative.begin() != "..";
}

class Includes final : public clang::PPCallbacks {
 public:
  Includes(const clang::SourceManager& sm, CppProjectFacts& facts) : sm_(sm), facts_(facts) {}
#if LLVM_VERSION_MAJOR <= 14
  void InclusionDirective(clang::SourceLocation hash, const clang::Token&, llvm::StringRef,
      bool, clang::CharSourceRange, const clang::FileEntry* file, llvm::StringRef,
      llvm::StringRef, const clang::Module*, clang::SrcMgr::CharacteristicKind) override {
    record(hash, file ? file->getName() : llvm::StringRef());
  }
#elif LLVM_VERSION_MAJOR == 15
  void InclusionDirective(clang::SourceLocation hash, const clang::Token&, llvm::StringRef,
      bool, clang::CharSourceRange, llvm::Optional<clang::FileEntryRef> file, llvm::StringRef,
      llvm::StringRef, const clang::Module*, clang::SrcMgr::CharacteristicKind) override {
    record(hash, file ? file->getName() : llvm::StringRef());
  }
#elif LLVM_VERSION_MAJOR <= 18
  void InclusionDirective(clang::SourceLocation hash, const clang::Token&, llvm::StringRef,
      bool, clang::CharSourceRange, clang::OptionalFileEntryRef file, llvm::StringRef,
      llvm::StringRef, const clang::Module*, clang::SrcMgr::CharacteristicKind) override {
    record(hash, file ? file->getName() : llvm::StringRef());
  }
#else
  void InclusionDirective(clang::SourceLocation hash, const clang::Token&, llvm::StringRef,
      bool, clang::CharSourceRange, clang::OptionalFileEntryRef file, llvm::StringRef,
      llvm::StringRef, const clang::Module*, bool, clang::SrcMgr::CharacteristicKind) override {
    record(hash, file ? file->getName() : llvm::StringRef());
  }
#endif
 private:
  void record(clang::SourceLocation hash, llvm::StringRef included) {
    const auto where = source_location(sm_, hash);
    facts_.includes.push_back({sm_.getFileEntryForID(sm_.getMainFileID())->getName().str(), included.str(), where});
  }
  const clang::SourceManager& sm_;
  CppProjectFacts& facts_;
};

class SymbolVisitor final : public clang::RecursiveASTVisitor<SymbolVisitor> {
 public:
  SymbolVisitor(clang::ASTContext& context, std::filesystem::path root,
                GlobalSymbolIndex& symbols, CppProjectFacts& facts)
      : context_(context), root_(std::move(root)), symbols_(symbols), facts_(facts) {}

  bool VisitNamedDecl(clang::NamedDecl* declaration) {
    if (declaration->isImplicit()) return true;
    const auto id = make_usr(declaration);
    const auto where = source_location(context_.getSourceManager(), declaration->getLocation());
    if (!id || !belongs_to(root_, where)) return true;
    std::string type;
    if (const auto* value = llvm::dyn_cast<clang::ValueDecl>(declaration))
      type = value->getType().getCanonicalType().getAsString();
    else if (const auto* type_declaration = llvm::dyn_cast<clang::TypeDecl>(declaration))
      type = context_.getTypeDeclType(type_declaration).getCanonicalType().getAsString();
    std::optional<SourceLocation> definition;
    if (const auto* function = llvm::dyn_cast<clang::FunctionDecl>(declaration)) {
      if (function->isThisDeclarationADefinition()) definition = where;
    } else if (const auto* tag = llvm::dyn_cast<clang::TagDecl>(declaration)) {
      if (tag->isThisDeclarationADefinition()) definition = where;
    } else if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(declaration)) {
      if (variable->isThisDeclarationADefinition()) definition = where;
    }
    symbols_.observe({*id, declaration->getQualifiedNameAsString(), type, where, definition});
    return true;
  }

  bool VisitCallExpr(clang::CallExpr* call) {
    const auto* callee = call->getDirectCallee();
    const auto id = make_usr(callee);
    if (id) facts_.calls.push_back({enclosing_function(call), *id, source_location(context_.getSourceManager(), call->getExprLoc())});
    return true;
  }

 private:
  std::string enclosing_function(const clang::Stmt* statement) const {
    clang::DynTypedNode node = clang::DynTypedNode::create(*statement);
    for (unsigned depth = 0; depth < 64; ++depth) {
      const auto parents = context_.getParents(node);
      if (parents.empty()) break;
      node = parents[0];
      if (const auto* function = node.get<clang::FunctionDecl>()) return make_usr(function).value_or("");
    }
    return {};
  }
  clang::ASTContext& context_;
  std::filesystem::path root_;
  GlobalSymbolIndex& symbols_;
  CppProjectFacts& facts_;
};

class SymbolConsumer final : public clang::ASTConsumer {
 public:
  SymbolConsumer(clang::ASTContext& context, const std::string& root,
                 GlobalSymbolIndex& symbols, CppProjectFacts& facts)
      : visitor_(context, std::filesystem::absolute(root).lexically_normal(), symbols, facts),
        root_(root), symbols_(symbols), facts_(facts) {}
  void HandleTranslationUnit(clang::ASTContext& context) override {
    visitor_.TraverseDecl(context.getTranslationUnitDecl());
    CppFactCollector{}.collect(context, root_, symbols_, facts_);
  }
 private:
  SymbolVisitor visitor_;
  std::string root_;
  GlobalSymbolIndex& symbols_;
  CppProjectFacts& facts_;
};

class SymbolAction final : public clang::ASTFrontendAction {
 public:
  SymbolAction(std::string root, GlobalSymbolIndex& symbols, CppProjectFacts& facts)
      : root_(std::move(root)), symbols_(symbols), facts_(facts) {}
  bool BeginSourceFileAction(clang::CompilerInstance& compiler) override {
    compiler.getPreprocessor().addPPCallbacks(std::make_unique<Includes>(compiler.getSourceManager(), facts_));
    return true;
  }
  std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance& compiler, llvm::StringRef) override {
    return std::make_unique<SymbolConsumer>(compiler.getASTContext(), root_, symbols_, facts_);
  }
 private:
  std::string root_;
  GlobalSymbolIndex& symbols_;
  CppProjectFacts& facts_;
};

class SymbolFactory final : public clang::tooling::FrontendActionFactory {
 public:
  SymbolFactory(std::string root, GlobalSymbolIndex& symbols, CppProjectFacts& facts)
      : root_(std::move(root)), symbols_(symbols), facts_(facts) {}
  std::unique_ptr<clang::FrontendAction> create() override {
    return std::make_unique<SymbolAction>(root_, symbols_, facts_);
  }
 private:
  std::string root_; GlobalSymbolIndex& symbols_; CppProjectFacts& facts_;
};
}  // namespace

int ClangSemanticService::collect(const clang::tooling::CompilationDatabase& database,
    const std::vector<std::string>& sources, const std::string& project_root,
    GlobalSymbolIndex& symbols, CppProjectFacts& facts) const {
  clang::tooling::ClangTool tool(database, sources);
  SymbolFactory factory(project_root, symbols, facts);
  return tool.run(&factory);
}
}  // namespace ros2sa
