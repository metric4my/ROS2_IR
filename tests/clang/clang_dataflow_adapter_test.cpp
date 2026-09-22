#include "test.hpp"
#include "ros2sa/clang_dataflow_adapter.hpp"
#include "ros2sa/clang_lockset_runner.hpp"

#include <clang/AST/Decl.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/Stmt.h>
#include <clang/AST/Expr.h>
#include <clang/Tooling/Tooling.h>

#include <memory>
#include <string>
#include <vector>

using namespace ros2sa;

namespace {
std::unique_ptr<clang::ASTUnit> parse(const std::string& code) {
  return clang::tooling::buildASTFromCodeWithArgs(code, {"-std=c++17"});
}

const clang::FunctionDecl* function(const clang::ASTUnit& ast, const std::string& name) {
  for (const auto* decl : ast.getASTContext().getTranslationUnitDecl()->decls()) {
    const auto* found = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (found && found->getNameAsString() == name) return found;
  }
  return nullptr;
}

bool has_point(const FunctionControlFlow& flow, ProgramPointKind kind) {
  for (const auto& point : flow.points)
    if (point.kind == kind) return true;
  return false;
}
LockIdentity lock(const std::string& name) {
  return {AbstractObjectIdentity{{BaseObjectKind::global_static, name, name,
                                   ObjectResolution::resolved}, {}, ObjectResolution::resolved, ""},
          LockMode::exclusive};
}
}

TEST_CASE("Clang adapter explicitly enables RAII CFG options") {
  auto ast = parse("struct Guard { ~Guard(); }; void f() { Guard g; }");
  CHECK(ast != nullptr);
  const auto* decl = function(*ast, "f");
  CHECK(decl != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*decl, ast->getASTContext());
  CHECK_EQ(flow.backend, DataflowBackend::public_cfg_fallback);
  CHECK(flow.add_implicit_dtors);
  CHECK(flow.add_temporary_dtors);
  CHECK(flow.add_initializers);
  CHECK(flow.exception_edges_explicit);
  CHECK(has_point(flow, ProgramPointKind::automatic_dtor));
}

TEST_CASE("Clang adapter retains early-return and nested RAII exits") {
  auto ast = parse("struct Guard { ~Guard(); }; void f(bool b) { Guard outer; "
                   "{ Guard inner; if (b) return; } }");
  CHECK(ast != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*function(*ast, "f"), ast->getASTContext());
  unsigned dtors = 0;
  unsigned inner = 0;
  unsigned outer = 0;
  for (const auto& point : flow.points)
    if (point.kind == ProgramPointKind::automatic_dtor) {
      ++dtors;
      const auto* variable = llvm::dyn_cast_or_null<clang::VarDecl>(point.declaration);
      CHECK(variable != nullptr);
      if (variable->getNameAsString() == "inner") ++inner;
      if (variable->getNameAsString() == "outer") ++outer;
    }
  CHECK(dtors >= 2);
  CHECK(inner >= 2);  // ordinary scope exit and early return
  CHECK(outer >= 2);
  auto initial = LockState{};
  initial.acquire(lock("inner"));
  initial.acquire(lock("outer"));
  const auto states = ClangDataflowAdapter{}.run(flow, initial,
      [](const ProgramPoint& point, const LockState& before) {
        auto after = before;
        const auto* variable = llvm::dyn_cast_or_null<clang::VarDecl>(point.declaration);
        if (point.kind == ProgramPointKind::automatic_dtor && variable)
          after.release(lock(variable->getNameAsString()));
        return after;
      });
  for (const auto& point : flow.points) {
    if (point.kind != ProgramPointKind::automatic_dtor) continue;
    const auto* variable = llvm::dyn_cast<clang::VarDecl>(point.declaration);
    const auto key = point.stable_key();
    CHECK(states.before.find(key) != states.before.end());
    CHECK(states.after.find(key) != states.after.end());
    const auto mu = lock(variable->getNameAsString());
    CHECK(states.before.at(key).may_contains(mu));
    CHECK(!states.after.at(key).must_contains(mu));
  }
}

TEST_CASE("Clang adapter retains temporary and initializer CFG elements") {
  auto ast = parse("struct Guard { Guard(); ~Guard(); }; struct Owner { Guard g; "
                   "Owner() : g() {} }; void f() { Guard(); Owner o; }");
  CHECK(ast != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*function(*ast, "f"), ast->getASTContext());
  CHECK(has_point(flow, ProgramPointKind::temporary_dtor));
  const clang::CXXConstructorDecl* constructor = nullptr;
  for (const auto* decl : ast->getASTContext().getTranslationUnitDecl()->decls()) {
    const auto* record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
    if (!record || record->getNameAsString() != "Owner") continue;
    for (const auto* method : record->methods())
      if ((constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(method))) break;
    if (constructor) break;
  }
  CHECK(constructor != nullptr);
  const auto constructor_flow = ClangDataflowAdapter{}.build(*constructor, ast->getASTContext());
  CHECK(has_point(constructor_flow, ProgramPointKind::initializer));
  for (const auto& point : constructor_flow.points)
    if (point.kind == ProgramPointKind::initializer) CHECK(point.initializer != nullptr);
}

TEST_CASE("Clang adapter exposes exceptional cleanup capability") {
  auto ast = parse("struct Guard { ~Guard(); }; void f() { Guard g; throw 1; }");
  CHECK(ast != nullptr);
  const auto* decl = function(*ast, "f");
  CHECK(decl != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*decl, ast->getASTContext());
  CHECK(flow.exception_edges_explicit);
  CHECK(flow.exception_edges_modeled);
  CHECK(!flow.exception_cleanup_exact);
  CHECK(has_point(flow, ProgramPointKind::automatic_dtor));
  bool has_exceptional_transition = false;
  for (const auto& point : flow.points) {
    if (point.exceptional_transition) has_exceptional_transition = true;
  }
  CHECK(has_exceptional_transition);
  const auto states = ClangDataflowAdapter{}.run(flow, LockState{},
      [](const ProgramPoint&, const LockState& state) { return state; });
  CHECK(!states.exceptional_precision_degraded.empty());
}

TEST_CASE("Clang adapter states are available before each program point") {
  auto ast = parse("void f() { int x = 0; ++x; }");
  CHECK(ast != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*function(*ast, "f"), ast->getASTContext());
  const auto states = ClangDataflowAdapter{}.run(flow, LockState{},
      [](const ProgramPoint&, const LockState& state) { return state; });
  CHECK(!flow.points.empty());
  CHECK(!states.before.empty());
}

TEST_CASE("Clang adapter merges branch locksets at the access point") {
  auto ast = parse("int x; void f(bool b) { if (b) { ++x; } else { --x; } ++x; }");
  CHECK(ast != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*function(*ast, "f"), ast->getASTContext());
  const ProgramPoint* first_increment = nullptr;
  const ProgramPoint* last_increment = nullptr;
  const auto& sm = ast->getSourceManager();
  for (const auto& point : flow.points) {
    const auto* unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(point.statement);
    if (!unary || unary->getOpcode() != clang::UO_PreInc) continue;
    const auto offset = sm.getFileOffset(unary->getExprLoc());
    if (!first_increment || offset < sm.getFileOffset(first_increment->statement->getBeginLoc()))
      first_increment = &point;
    if (!last_increment || offset > sm.getFileOffset(last_increment->statement->getBeginLoc()))
      last_increment = &point;
  }
  CHECK(first_increment != nullptr);
  CHECK(last_increment != nullptr);
  CHECK(first_increment != last_increment);
  const auto mu = lock("branch_mu");
  const auto states = ClangDataflowAdapter{}.run(flow, LockState{},
      [first_increment, mu](const ProgramPoint& point, const LockState& before) {
        auto after = before;
        if (point.stable_key() == first_increment->stable_key()) after.acquire(mu);
        return after;
      });
  const auto& at_access = states.before.at(last_increment->stable_key());
  CHECK(at_access.may_contains(mu));
  CHECK(!at_access.must_contains(mu));
}

TEST_CASE("Clang adapter degrades precision after a potentially throwing call") {
  auto ast = parse("void may_throw(); void f() { try { may_throw(); } "
                   "catch (...) { int observed = 1; ++observed; } }");
  CHECK(ast != nullptr);
  const auto flow = ClangDataflowAdapter{}.build(*function(*ast, "f"), ast->getASTContext());
  const ProgramPoint* catch_access = nullptr;
  for (const auto& point : flow.points) {
    const auto* unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(point.statement);
    if (unary && unary->getOpcode() == clang::UO_PreInc) catch_access = &point;
  }
  CHECK(catch_access != nullptr);
  const auto states = ClangDataflowAdapter{}.run(flow, LockState{},
      [](const ProgramPoint&, const LockState& state) { return state; });
  CHECK(states.before.find(catch_access->stable_key()) != states.before.end());
  bool degraded = false;
  for (const auto& key : states.exceptional_precision_degraded)
    if (key == catch_access->stable_key()) degraded = true;
  CHECK(degraded);
}

TEST_CASE("production lockset runner schedules facts through the Clang adapter") {
  auto ast = parse("int x; void f(bool b) { if (b) ++x; ++x; }");
  CHECK(ast != nullptr);
  const auto* decl = function(*ast, "f");
  const auto flow = ClangDataflowAdapter{}.build(*decl, ast->getASTContext());
  std::vector<const ProgramPoint*> increments;
  for (const auto& point : flow.points) {
    const auto* unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(point.statement);
    if (unary && unary->getOpcode() == clang::UO_PreInc) increments.push_back(&point);
  }
  CHECK_EQ(increments.size(), 2u);
  const auto& sm = ast->getSourceManager();
  if (sm.getFileOffset(increments[0]->statement->getBeginLoc()) >
      sm.getFileOffset(increments[1]->statement->getBeginLoc()))
    std::swap(increments[0], increments[1]);
  RelativeObjectPath mutex;
  mutex.base = FormalObjectBase::concrete(
      {BaseObjectKind::global_static, "mu", "mu", ObjectResolution::resolved});
  CppLockEventFact acquire{"f", mutex,
      {AbstractLockOperationKind::acquire, 1, false}, {}, {}, {}, {},
      increments[0]->stable_key()};
  CppMemoryAccessFact access{"f", mutex, CppAccessKind::write, {},
                             increments[1]->stable_key()};
  const auto result = ClangLocksetRunner{}.analyze(
      flow, "f", {acquire}, {access}, LockState{});
  CHECK(result.observations.at(increments[1]->stable_key()).may_contains(lock("mu")));
  CHECK(!result.observations.at(increments[1]->stable_key()).must_contains(lock("mu")));
}
