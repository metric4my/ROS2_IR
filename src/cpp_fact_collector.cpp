#include "ros2sa/cpp_fact_collector.hpp"

#include "ros2sa/clang_dataflow_adapter.hpp"

#include <clang/AST/ASTContext.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/ParentMapContext.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/Index/USRGeneration.h>
#include <clang/Basic/SourceManager.h>
#include <llvm/ADT/SmallString.h>

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace ros2sa {
namespace {
std::optional<std::string> usr(const clang::Decl* declaration) {
  if (!declaration) return std::nullopt;
  llvm::SmallString<128> buffer;
  if (clang::index::generateUSRForDecl(declaration->getCanonicalDecl(), buffer)) return std::nullopt;
  return buffer.str().str();
}

SourceLocation where(const clang::SourceManager& sm, clang::SourceLocation location) {
  location = sm.getSpellingLoc(location);
  if (location.isInvalid()) return {};
  return {sm.getFilename(location).str(), sm.getSpellingLineNumber(location),
          sm.getSpellingColumnNumber(location)};
}

std::string location_key(const SourceLocation& location) {
  return location.file + ":" + std::to_string(location.line) + ":" +
         std::to_string(location.column);
}

bool owned(const clang::SourceManager& sm, clang::SourceLocation location,
           const std::filesystem::path& project_root) {
  location = sm.getSpellingLoc(location);
  if (location.isInvalid()) return false;
  if (project_root.empty()) return sm.isWrittenInMainFile(location);
  const auto file = std::filesystem::absolute(sm.getFilename(location).str()).lexically_normal();
  const auto relative = file.lexically_relative(project_root);
  return !relative.empty() && *relative.begin() != "..";
}

std::string stable_decl_id(const clang::Decl* declaration, const clang::SourceManager& sm) {
  if (auto id = usr(declaration)) return *id;
  // A source occurrence, not a variable spelling, is the stable fallback for
  // Clang declarations that do not have a generated USR (e.g. local objects).
  return "decl@" + location_key(where(sm, declaration->getLocation()));
}

std::string owner_type(const clang::CXXRecordDecl* record) {
  if (!record) return {};
  if (const auto* specialization = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
    return specialization->getSpecializedTemplate()->getQualifiedNameAsString();
  return record->getQualifiedNameAsString();
}

bool lock_owner_type(const std::string& type) {
  return type == "std::mutex" || type == "std::recursive_mutex" ||
         type == "std::timed_mutex" || type == "std::recursive_timed_mutex" ||
         type == "std::lock_guard" || type == "std::scoped_lock" ||
         type == "std::unique_lock";
}

bool potentially_locking_member(const std::string& type, const std::string& name) {
  if (!lock_owner_type(type)) return false;
  return name == "lock" || name == "unlock" || name == "try_lock" ||
         name == "try_lock_for" || name == "try_lock_until" ||
         (type == "std::unique_lock" && (name == "release" || name == "swap"));
}

std::string path_key(const RelativeObjectPath& path) {
  std::string key = std::to_string(static_cast<int>(path.base.kind));
  if (path.base.kind == FormalBaseKind::parameter)
    key += ":" + std::to_string(path.base.parameter_index);
  if (path.base.kind == FormalBaseKind::concrete)
    key += ":" + std::to_string(static_cast<int>(path.base.concrete_base.kind)) +
           ":" + path.base.concrete_base.symbol_id + ":" +
           std::to_string(static_cast<int>(path.base.concrete_base.resolution));
  for (const auto& field : path.fields) key += "/" + field.declaration_usr;
  return key;
}
std::string fact_key(const CppFunctionFact& fact) {
  return fact.usr + "|" + location_key(fact.location) + "|" +
         std::to_string(fact.is_definition);
}
std::string fact_key(const CppCallSiteFact& fact) {
  std::string key = fact.caller_usr + "|" + fact.callee_usr + "|" +
                    location_key(fact.location) + "|" + fact.program_point_key;
  if (fact.receiver) key += "|receiver=" + path_key(*fact.receiver);
  for (const auto& argument : fact.arguments) key += "|arg=" + path_key(argument);
  return key;
}
std::string fact_key(const CppMemoryAccessFact& fact) {
  return fact.function_usr + "|" + location_key(fact.location) + "|" +
         path_key(fact.object) + "|" + std::to_string(static_cast<int>(fact.kind)) +
         "|" + fact.program_point_key;
}
std::string fact_key(const CppLockEventFact& fact) {
  return fact.function_usr + "|" + location_key(fact.location) + "|" +
         path_key(fact.object) + "|" +
         std::to_string(static_cast<int>(fact.operation.kind)) + "|" +
         fact.owner_id + "|" + fact.source_owner_id + "|" +
         fact.target_owner_id + "|" + fact.program_point_key + "|" +
         std::to_string(fact.recursive) + "|" +
         std::to_string(fact.owner_semantics) + "|" +
         std::to_string(fact.alternative_binding) + "|" +
         std::to_string(fact.move_assignment);
}
std::string fact_key(const CppAddressTakenFact& fact) {
  return fact.function_usr + "|" + fact.target_usr + "|" +
         location_key(fact.location);
}
std::string fact_key(const CppControlFlowFact& fact) { return fact.function_usr; }

template <typename T>
void seed_keys(std::set<std::string>& keys, const std::vector<T>& facts) {
  for (const auto& fact : facts) keys.insert(fact_key(fact));
}

class CollectorVisitor final : public clang::RecursiveASTVisitor<CollectorVisitor> {
 public:
  CollectorVisitor(clang::ASTContext& context, GlobalSymbolIndex& symbols,
                   CppProjectFacts& facts, std::filesystem::path project_root)
      : context_(context), symbols_(symbols), facts_(facts),
        project_root_(std::move(project_root)) {
    seed_keys(function_keys_, facts_.functions);
    seed_keys(call_keys_, facts_.call_sites);
    seed_keys(access_keys_, facts_.memory_accesses);
    seed_keys(lock_keys_, facts_.lock_events);
    seed_keys(address_keys_, facts_.address_taken);
    seed_keys(control_flow_keys_, facts_.control_flows);
  }

  bool TraverseFunctionDecl(clang::FunctionDecl* function) {
    return within_function(function, [&] {
      return clang::RecursiveASTVisitor<CollectorVisitor>::TraverseFunctionDecl(function);
    });
  }
  bool TraverseCXXMethodDecl(clang::CXXMethodDecl* method) {
    return within_function(method, [&] {
      return clang::RecursiveASTVisitor<CollectorVisitor>::TraverseCXXMethodDecl(method);
    });
  }
  bool TraverseCXXConstructorDecl(clang::CXXConstructorDecl* constructor) {
    return within_function(constructor, [&] {
      return clang::RecursiveASTVisitor<CollectorVisitor>::TraverseCXXConstructorDecl(constructor);
    });
  }
  bool TraverseCXXDestructorDecl(clang::CXXDestructorDecl* destructor) {
    return within_function(destructor, [&] {
      return clang::RecursiveASTVisitor<CollectorVisitor>::TraverseCXXDestructorDecl(destructor);
    });
  }

 private:
  template <typename Traverse>
  bool within_function(clang::FunctionDecl* function, Traverse base_traverse) {
    if (!function) return true;
    const auto* previous = current_function_;
    const auto previous_points = std::move(points_);
    const auto previous_owners = std::move(owner_mutexes_);
    current_function_ = owned(sm(), function->getLocation(), project_root_) &&
                                function->isThisDeclarationADefinition() ? function : nullptr;
    points_.clear();
    owner_mutexes_.clear();
    FunctionControlFlow flow;
    if (current_function_) {
      flow = ClangDataflowAdapter{}.build(*function, context_);
      for (const auto& point : flow.points)
        if (point.statement) points_.emplace(point.statement, point.stable_key());
      CppControlFlowFact cfg_fact;
      cfg_fact.function_usr = usr(function).value_or("");
      cfg_fact.entry_key = flow.entry_key;
      cfg_fact.exit_key = flow.exit_key;
      cfg_fact.edges = flow.edges;
      for (const auto& point : flow.points)
        cfg_fact.program_points.push_back(point.stable_key());
      const auto cfg_key = fact_key(cfg_fact);
      add_unique(facts_.control_flows, control_flow_keys_, cfg_key,
                 std::move(cfg_fact));
    }
    const bool result = base_traverse();
    if (current_function_) {
      for (const auto& point : flow.points) {
        if (point.kind == ProgramPointKind::automatic_dtor && point.declaration) {
          const auto* variable = llvm::dyn_cast<clang::VarDecl>(point.declaration);
          if (variable) emit_guard_destructor(*variable, point);
        } else if (point.kind == ProgramPointKind::temporary_dtor && point.statement) {
          emit_temporary_destructor(*point.statement, point);
        } else if (point.kind == ProgramPointKind::member_dtor && point.declaration) {
          const auto* field = llvm::dyn_cast<clang::FieldDecl>(point.declaration);
          if (field) emit_member_destructor(*field, point);
        }
      }
    }
    current_function_ = previous;
    points_ = previous_points;
    owner_mutexes_ = previous_owners;
    return result;
  }

 public:

  bool VisitFunctionDecl(clang::FunctionDecl* function) {
    if (!function || !owned(sm(), function->getLocation(), project_root_)) return true;
    const auto id = usr(function);
    if (!id) return true;
    const auto location = where(sm(), function->getLocation());
    CppFunctionFact fact{*id, function->getQualifiedNameAsString(), location,
                         function->isThisDeclarationADefinition()};
    const auto key = fact_key(fact);
    add_unique(facts_.functions, function_keys_, key, std::move(fact));
    symbols_.observe({*id, function->getQualifiedNameAsString(),
                      function->getType().getCanonicalType().getAsString(), location,
                      function->isThisDeclarationADefinition()
                          ? std::optional<SourceLocation>(location) : std::nullopt});
    return true;
  }

  bool VisitCallExpr(clang::CallExpr* call) {
    if (!in_owned_function(call->getExprLoc())) return true;
    CppCallSiteFact fact;
    fact.caller_usr = function_id();
    fact.callee_usr = usr(call->getDirectCallee()).value_or("");
    fact.indirect = fact.callee_usr.empty();
    fact.location = where(sm(), call->getExprLoc());
    fact.program_point_key = point_for(call);
    if (const auto* member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
      fact.receiver = object_path(member->getImplicitObjectArgument());
    for (const auto* argument : call->arguments()) fact.arguments.push_back(object_path(argument));
    const auto key = fact_key(fact);
    add_unique(facts_.call_sites, call_keys_, key, std::move(fact));

    const auto* method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(call->getDirectCallee());
    const auto* member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
    if (method && method->isMoveAssignmentOperator() &&
        owner_type(method->getParent()) == "std::unique_lock" &&
        call->getNumArgs() >= 2) {
      const auto target = object_path(call->getArg(0));
      const auto source = object_path(call->getArg(1));
      const auto target_key = path_key(target);
      const auto found = owner_mutexes_.find(path_key(source));
      const auto effect = LockSemanticModel::standard_library().classify(
          {usr(method).value_or(""), owner_type(method->getParent()),
           method->getNameAsString(), LockOperationRole::move_assignment,
           LockConstructionTag::none, 1});
      if (found == owner_mutexes_.end()) {
        auto degraded = effect;
        degraded.precision_degraded = true;
        emit_lock(source, degraded, call->getExprLoc(), point_for(call), target_key,
                  path_key(source), target_key, false, true, false, true);
      } else {
        owner_mutexes_[target_key] = found->second;
        for (const auto& mutex : found->second)
          emit_lock(mutex, effect, call->getExprLoc(), point_for(call), target_key,
                    path_key(source), target_key,
                    recursive_mutexes_.count(path_key(mutex)) != 0, true, false, true);
      }
    }
    if (method && member) {
      const auto effect = LockSemanticModel::standard_library().classify(
          {usr(method).value_or(""), owner_type(method->getParent()),
           method->getNameAsString(), LockOperationRole::member_call,
           LockConstructionTag::none, 1});
      if (effect.kind != AbstractLockOperationKind::unknown_effect ||
          potentially_locking_member(owner_type(method->getParent()),
                                     method->getNameAsString())) {
        const auto owner = object_path(member->getImplicitObjectArgument());
        const auto owner_key = path_key(owner);
        const auto bound = owner_mutexes_.find(owner_key);
        if (owner_type(method->getParent()) == "std::unique_lock" &&
            bound != owner_mutexes_.end()) {
          for (const auto& mutex : bound->second)
            emit_lock(mutex, effect, call->getExprLoc(), point_for(call), owner_key,
                      {}, {}, recursive_mutexes_.count(path_key(mutex)) != 0, true);
        } else {
          emit_lock(owner, effect, call->getExprLoc(), point_for(call), {}, {}, {},
                    owner_type(method->getParent()) == "std::recursive_mutex", false);
        }
      }
    }
    return true;
  }

  bool VisitCXXConstructExpr(clang::CXXConstructExpr* construct) {
    if (!in_owned_function(construct->getExprLoc())) return true;
    const auto* constructor = construct->getConstructor();
    if (!constructor) return true;
    CppCallSiteFact call;
    call.caller_usr = function_id();
    call.callee_usr = usr(constructor).value_or("");
    call.indirect = call.callee_usr.empty();
    call.location = where(sm(), construct->getExprLoc());
    call.program_point_key = point_for(construct);
    call.receiver = constructed_object(construct);
    for (const auto* argument : construct->arguments())
      call.arguments.push_back(object_path(argument));
    const auto call_key = fact_key(call);
    add_unique(facts_.call_sites, call_keys_, call_key, std::move(call));
    const auto role = constructor->isMoveConstructor()
                          ? LockOperationRole::move_constructor
                          : LockOperationRole::constructor;
    auto effect = LockSemanticModel::standard_library().classify(
        {usr(constructor).value_or(""), owner_type(constructor->getParent()),
         constructor->getNameAsString(), role,
         construction_tag(*construct), construct->getNumArgs()});
    const auto type = owner_type(constructor->getParent());
    if (type == "std::unique_lock" && role == LockOperationRole::constructor &&
        construct->getNumArgs() > 1 && construction_tag(*construct) == LockConstructionTag::none)
      effect = {AbstractLockOperationKind::unknown_effect, 1, true};
    if (construct->getNumArgs() == 0 ||
        (effect.kind == AbstractLockOperationKind::unknown_effect && !lock_owner_type(type)))
      return true;
    const auto owner = guard_owner(construct);
    if (role == LockOperationRole::move_constructor) {
      const auto source = object_path(construct->getArg(0));
      const auto found = owner_mutexes_.find(path_key(source));
      if (found == owner_mutexes_.end()) {
        auto degraded = effect;
        degraded.precision_degraded = true;
        const auto source_key = path_key(source);
        emit_lock(std::move(source), degraded, construct->getExprLoc(),
                  point_for(construct), owner, source_key, owner, false, true);
      } else {
        owner_mutexes_[owner] = found->second;
        for (const auto& mutex : found->second)
          emit_lock(mutex, effect, construct->getExprLoc(),
                    point_for(construct), owner, path_key(source), owner,
                    recursive_mutexes_.count(path_key(mutex)) != 0, true);
      }
      return true;
    }
    std::vector<RelativeObjectPath> mutexes;
    for (const auto* argument : construct->arguments()) {
      if (is_lock_tag(argument)) continue;
      if (type == "std::unique_lock" && effect.kind == AbstractLockOperationKind::unknown_effect &&
          argument != construct->getArg(0)) continue;
      auto mutex = object_path(argument);
      if (mutex.base.kind == FormalBaseKind::unresolved && mutex.fields.empty()) continue;
      mutexes.push_back(mutex);
      if (is_recursive_mutex(argument)) recursive_mutexes_.insert(path_key(mutex));
      auto per_mutex = effect;
      per_mutex.lock_argument_count = 1;
      emit_lock(std::move(mutex), per_mutex, construct->getExprLoc(),
                point_for(construct), owner, {}, {}, is_recursive_mutex(argument),
                owner_type(constructor->getParent()) == "std::unique_lock");
    }
    if (!owner.empty()) {
      owner_mutexes_[owner] = mutexes;
      auto& persistent = persistent_owner_mutexes_[owner];
      for (const auto& mutex : mutexes) {
        bool present = false;
        for (const auto& existing : persistent)
          if (path_key(existing) == path_key(mutex)) present = true;
        if (!present) persistent.push_back(mutex);
      }
    }
    return true;
  }

  bool VisitMemberExpr(clang::MemberExpr* member) {
    if (!in_owned_function(member->getExprLoc()) ||
        !llvm::isa<clang::FieldDecl>(member->getMemberDecl())) return true;
    emit_access(object_path(member), access_kind(member), member->getExprLoc(),
                point_for(member));
    return true;
  }

  bool VisitDeclRefExpr(clang::DeclRefExpr* reference) {
    if (!in_owned_function(reference->getExprLoc())) return true;
    if (const auto* function = llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())) {
      if (function_pointer_use(reference)) {
        const auto target = usr(function);
        if (target) {
          const auto location = where(sm(), reference->getExprLoc());
          CppAddressTakenFact fact{function_id(), *target, location};
          const auto key = fact_key(fact);
          add_unique(facts_.address_taken, address_keys_, key,
                     std::move(fact));
        }
      }
      return true;
    }
    if (!llvm::isa<clang::VarDecl, clang::ParmVarDecl>(reference->getDecl())) return true;
    emit_access(object_path(reference), access_kind(reference), reference->getExprLoc(),
                point_for(reference));
    return true;
  }

 private:
  const clang::SourceManager& sm() const { return context_.getSourceManager(); }
  std::string function_id() const { return usr(current_function_).value_or(""); }
  bool in_owned_function(clang::SourceLocation location) const {
    return current_function_ && owned(sm(), location, project_root_);
  }

  template <typename T>
  void add_unique(std::vector<T>& output, std::set<std::string>& keys,
                  std::string key, T value) {
    if (keys.insert(std::move(key)).second) output.push_back(std::move(value));
  }

  RelativeObjectPath object_path(const clang::Expr* expression) const {
    RelativeObjectPath result;
    result.base = FormalObjectBase::unresolved();
    if (!expression) return result;
    expression = expression->IgnoreParenImpCasts();
    const auto unresolved_id = "unresolved@" +
        location_key(where(sm(), expression->getExprLoc()));
    result.base = FormalObjectBase::concrete(
        {BaseObjectKind::unresolved, unresolved_id, unresolved_id,
         ObjectResolution::may_alias});
    if (const auto* member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      result = member->isArrow() ? pointee_path(member->getBase())
                                 : object_path(member->getBase());
      const auto* field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field)
        result.fields.push_back({stable_decl_id(field, sm()),
                                 field->getQualifiedNameAsString()});
      return result;
    }
    if (llvm::isa<clang::CXXThisExpr>(expression)) {
      result.base = FormalObjectBase::this_object();
      return result;
    }
    if (const auto* reference = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
      const auto* declaration = reference->getDecl();
      if (const auto* parameter = llvm::dyn_cast<clang::ParmVarDecl>(declaration)) {
        if (current_function_) {
          for (unsigned i = 0; i < current_function_->getNumParams(); ++i)
            if (current_function_->getParamDecl(i)->getCanonicalDecl() ==
                parameter->getCanonicalDecl()) {
              result.base = FormalObjectBase::parameter(i);
              return result;
            }
        }
      }
      if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(declaration)) {
        if (variable->getType()->isReferenceType()) {
          if (variable->hasInit()) return object_path(variable->getInit());
          result.base = FormalObjectBase::concrete(
              {BaseObjectKind::unresolved, stable_decl_id(variable, sm()),
               variable->getQualifiedNameAsString(), ObjectResolution::may_alias});
          return result;
        }
        const auto id = stable_decl_id(variable, sm());
        const auto kind = variable->hasGlobalStorage()
                              ? BaseObjectKind::global_static : BaseObjectKind::instance;
        result.base = FormalObjectBase::concrete(
            {kind, id, variable->getQualifiedNameAsString(), ObjectResolution::resolved});
      }
      return result;
    }
    if (const auto* unary = llvm::dyn_cast<clang::UnaryOperator>(expression)) {
      if (unary->getOpcode() == clang::UO_Deref)
        return pointee_path(unary->getSubExpr());
      if (unary->getOpcode() == clang::UO_AddrOf)
        return object_path(unary->getSubExpr());
    }
    if (const auto* call = llvm::dyn_cast<clang::CallExpr>(expression)) {
      const auto* callee = call->getDirectCallee();
      if (callee && callee->getQualifiedNameAsString() == "std::move" &&
          call->getNumArgs() == 1)
        return object_path(call->getArg(0));
    }
    if (const auto* allocation = llvm::dyn_cast<clang::CXXNewExpr>(expression)) {
      const auto id = "allocation@" + location_key(where(sm(), allocation->getExprLoc()));
      result.base = FormalObjectBase::concrete(
          {BaseObjectKind::allocation_site, id, id, ObjectResolution::resolved});
    }
    return result;
  }

  RelativeObjectPath pointee_path(const clang::Expr* expression) const {
    if (!expression) return {};
    expression = expression->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(expression)) {
      RelativeObjectPath self;
      self.base = FormalObjectBase::this_object();
      return self;
    }
    if (const auto* reference = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
      if (const auto* parameter = llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl()))
        return object_path(reference);
      if (const auto* variable = llvm::dyn_cast<clang::VarDecl>(reference->getDecl())) {
        if (variable->hasInit()) {
          const auto* initializer = variable->getInit()->IgnoreParenImpCasts();
          if (const auto* address = llvm::dyn_cast<clang::UnaryOperator>(initializer))
            if (address->getOpcode() == clang::UO_AddrOf)
              return object_path(address->getSubExpr());
        }
        RelativeObjectPath unresolved;
        unresolved.base = FormalObjectBase::concrete(
            {BaseObjectKind::unresolved, stable_decl_id(variable, sm()),
             variable->getQualifiedNameAsString(), ObjectResolution::may_alias});
        return unresolved;
      }
    }
    if (const auto* allocation = llvm::dyn_cast<clang::CXXNewExpr>(expression))
      return object_path(allocation);
    RelativeObjectPath unresolved;
    const auto id = "unresolved@" + location_key(where(sm(), expression->getExprLoc()));
    unresolved.base = FormalObjectBase::concrete(
        {BaseObjectKind::unresolved, id, id, ObjectResolution::may_alias});
    return unresolved;
  }

  CppAccessKind access_kind(const clang::Expr* expression) const {
    clang::DynTypedNode node = clang::DynTypedNode::create(*expression);
    for (unsigned depth = 0; depth < 12; ++depth) {
      const auto parents = context_.getParents(node);
      if (parents.empty()) break;
      node = parents[0];
      if (const auto* unary = node.get<clang::UnaryOperator>()) {
        if (unary->isIncrementDecrementOp()) return CppAccessKind::read_write;
      }
      if (const auto* binary = node.get<clang::BinaryOperator>()) {
        if (binary->isAssignmentOp()) {
          const auto* left = binary->getLHS()->IgnoreParenImpCasts();
          if (left == expression->IgnoreParenImpCasts())
            return binary->isCompoundAssignmentOp()
                ? CppAccessKind::read_write : CppAccessKind::write;
          return CppAccessKind::read;
        }
      }
      if (node.get<clang::CallExpr>() || node.get<clang::FunctionDecl>()) break;
    }
    return CppAccessKind::read;
  }

  std::string point_for(const clang::Stmt* statement) const {
    clang::DynTypedNode node = clang::DynTypedNode::create(*statement);
    for (unsigned depth = 0; depth < 32; ++depth) {
      if (const auto* current = node.get<clang::Stmt>()) {
        const auto found = points_.find(current);
        if (found != points_.end()) return found->second;
      }
      const auto parents = context_.getParents(node);
      if (parents.empty()) break;
      node = parents[0];
    }
    return {};
  }

  bool function_pointer_use(const clang::DeclRefExpr* reference) const {
    const auto parents = context_.getParents(*reference);
    if (parents.empty()) return false;
    if (const auto* unary = parents[0].get<clang::UnaryOperator>())
      return unary->getOpcode() == clang::UO_AddrOf;
    const auto* cast = parents[0].get<clang::ImplicitCastExpr>();
    if (!cast || cast->getCastKind() != clang::CK_FunctionToPointerDecay) return false;
    const auto cast_parents = context_.getParents(*cast);
    if (!cast_parents.empty()) {
      if (const auto* call = cast_parents[0].get<clang::CallExpr>()) {
        if (call->getDirectCallee() == reference->getDecl() &&
            call->getCallee()->IgnoreParenImpCasts() == reference)
          return false;
      }
    }
    return true;
  }

  std::string guard_owner(const clang::Expr* construct) const {
    clang::DynTypedNode node = clang::DynTypedNode::create(*construct);
    for (unsigned depth = 0; depth < 8; ++depth) {
      const auto parents = context_.getParents(node);
      if (parents.empty()) break;
      node = parents[0];
      if (const auto* variable = node.get<clang::VarDecl>())
        return path_key(object_path_for_decl(*variable));
      if (const auto* initializer = node.get<clang::CXXCtorInitializer>()) {
        if (const auto* member = initializer->getMember())
          return "member:" + stable_decl_id(member, sm());
      }
      if (node.get<clang::FunctionDecl>()) break;
    }
    return "temporary@" + location_key(where(sm(), construct->getExprLoc()));
  }

  std::optional<RelativeObjectPath> constructed_object(const clang::Expr* construct) const {
    clang::DynTypedNode node = clang::DynTypedNode::create(*construct);
    for (unsigned depth = 0; depth < 8; ++depth) {
      const auto parents = context_.getParents(node);
      if (parents.empty()) break;
      node = parents[0];
      if (const auto* variable = node.get<clang::VarDecl>())
        return object_path_for_decl(*variable);
      if (const auto* initializer = node.get<clang::CXXCtorInitializer>()) {
        if (const auto* member = initializer->getMember()) {
          RelativeObjectPath path;
          path.base = FormalObjectBase::this_object();
          path.fields.push_back({stable_decl_id(member, sm()),
                                 member->getQualifiedNameAsString()});
          return path;
        }
      }
    }
    return temporary_object(*construct);
  }

  RelativeObjectPath temporary_object(const clang::Expr& construct) const {
    RelativeObjectPath temporary;
    const auto id = "temporary@" + location_key(where(sm(), construct.getExprLoc()));
    temporary.base = FormalObjectBase::concrete(
        {BaseObjectKind::instance, id, id, ObjectResolution::resolved});
    return temporary;
  }

  LockConstructionTag construction_tag(const clang::CXXConstructExpr& construct) const {
    for (const auto* argument : construct.arguments()) {
      const auto type = argument->getType().getCanonicalType().getAsString();
      // This uses Clang's canonical argument type, not source spelling.
      if (type.find("std::defer_lock_t") != std::string::npos)
        return LockConstructionTag::defer_lock;
      if (type.find("std::adopt_lock_t") != std::string::npos)
        return LockConstructionTag::adopt_lock;
      if (type.find("std::try_to_lock_t") != std::string::npos)
        return LockConstructionTag::try_to_lock;
    }
    return LockConstructionTag::none;
  }

  bool is_lock_tag(const clang::Expr* argument) const {
    const auto type = argument->getType().getCanonicalType().getAsString();
    return type.find("std::defer_lock_t") != std::string::npos ||
           type.find("std::adopt_lock_t") != std::string::npos ||
           type.find("std::try_to_lock_t") != std::string::npos;
  }

  bool is_recursive_mutex(const clang::Expr* argument) const {
    const auto type = argument->getType().getCanonicalType().getAsString();
    return type.find("std::recursive_mutex") != std::string::npos;
  }

  void emit_access(RelativeObjectPath object, CppAccessKind kind,
                   clang::SourceLocation location, std::string point) {
    const auto source = where(sm(), location);
    CppMemoryAccessFact fact{function_id(), std::move(object), kind, source,
                             std::move(point)};
    const auto key = fact_key(fact);
    add_unique(facts_.memory_accesses, access_keys_, key,
               std::move(fact));
  }

  void emit_lock(RelativeObjectPath object, AbstractLockOperation effect,
                 clang::SourceLocation location, std::string point,
                 std::string owner = {}, std::string source_owner = {},
                 std::string target_owner = {}, bool recursive = false,
                 bool owner_semantics = false,
                 bool alternative_binding = false,
                 bool move_assignment = false) {
    const auto source = where(sm(), location);
    CppLockEventFact fact{function_id(), std::move(object), effect,
                          std::move(owner), std::move(source_owner),
                          std::move(target_owner), source, std::move(point),
                          recursive, owner_semantics, alternative_binding,
                          move_assignment};
    const auto key = fact_key(fact);
    add_unique(facts_.lock_events, lock_keys_, key, std::move(fact));
  }

  void emit_guard_destructor(const clang::VarDecl& variable,
                             const ProgramPoint& point) {
    const auto* record = variable.getType()->getAsCXXRecordDecl();
    if (!record) return;
    emit_destructor_call(*record, object_path_for_decl(variable),
                         variable.getLocation(), point.stable_key());
    const auto owner = path_key(object_path_for_decl(variable));
    const auto bound = owner_mutexes_.find(owner);
    const auto effect = LockSemanticModel::standard_library().classify(
        {stable_decl_id(record, sm()), owner_type(record),
         "~" + record->getNameAsString(), LockOperationRole::destructor,
         LockConstructionTag::none, 1});
    if (effect.kind == AbstractLockOperationKind::unknown_effect) return;
    if (bound != owner_mutexes_.end()) {
      for (const auto& mutex : bound->second) {
        auto per_mutex = effect;
        per_mutex.lock_argument_count = 1;
        emit_lock(mutex, per_mutex, variable.getLocation(), point.stable_key(), owner,
                  {}, {}, recursive_mutexes_.count(path_key(mutex)) != 0,
                  owner_type(record) == "std::unique_lock");
      }
      return;
    }
    if (!variable.getInit()) return;
    const auto* construct = llvm::dyn_cast<clang::CXXConstructExpr>(
        variable.getInit()->IgnoreParenImpCasts());
    if (!construct || construct->getNumArgs() == 0) return;
    for (const auto* argument : construct->arguments()) {
      if (is_lock_tag(argument)) continue;
      emit_lock(object_path(argument), effect, variable.getLocation(),
                point.stable_key(), owner, {}, {}, is_recursive_mutex(argument),
                owner_type(record) == "std::unique_lock");
    }
  }

  RelativeObjectPath object_path_for_decl(const clang::VarDecl& variable) const {
    RelativeObjectPath result;
    const auto id = stable_decl_id(&variable, sm());
    result.base = FormalObjectBase::concrete(
        {variable.hasGlobalStorage() ? BaseObjectKind::global_static : BaseObjectKind::instance,
         id, variable.getQualifiedNameAsString(), ObjectResolution::resolved});
    return result;
  }

  void emit_temporary_destructor(const clang::Stmt& statement,
                                 const ProgramPoint& point) {
    const auto* bind = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(&statement);
    if (!bind) return;
    const auto* construct = llvm::dyn_cast<clang::CXXConstructExpr>(
        bind->getSubExpr()->IgnoreParenImpCasts());
    if (!construct) return;
    const auto* constructor = construct->getConstructor();
    emit_destructor_call(*constructor->getParent(), temporary_object(*construct),
                         construct->getExprLoc(), point.stable_key());
    if (construct->getNumArgs() == 0) return;
    const auto effect = LockSemanticModel::standard_library().classify(
        {usr(constructor).value_or(""), owner_type(constructor->getParent()),
         "~" + constructor->getParent()->getNameAsString(),
         LockOperationRole::destructor, LockConstructionTag::none,
         construct->getNumArgs()});
    if (effect.kind == AbstractLockOperationKind::unknown_effect) return;
    const auto owner = "temporary@" + location_key(where(sm(), construct->getExprLoc()));
    for (const auto* argument : construct->arguments()) {
      if (!is_lock_tag(argument))
        emit_lock(object_path(argument), effect, construct->getExprLoc(),
                  point.stable_key(), owner, {}, {}, is_recursive_mutex(argument),
                  owner_type(constructor->getParent()) == "std::unique_lock");
    }
  }

  void emit_member_destructor(const clang::FieldDecl& field,
                              const ProgramPoint& point) {
    const auto* record = field.getType()->getAsCXXRecordDecl();
    if (!record) return;
    RelativeObjectPath receiver;
    receiver.base = FormalObjectBase::this_object();
    receiver.fields.push_back({stable_decl_id(&field, sm()),
                               field.getQualifiedNameAsString()});
    emit_destructor_call(*record, receiver, field.getLocation(), point.stable_key());
    const auto effect = LockSemanticModel::standard_library().classify(
        {stable_decl_id(record, sm()), owner_type(record),
         "~" + record->getNameAsString(), LockOperationRole::destructor,
         LockConstructionTag::none, 1});
    if (effect.kind == AbstractLockOperationKind::unknown_effect) return;
    const auto owner = "member:" + stable_decl_id(&field, sm());
    const auto found = persistent_owner_mutexes_.find(owner);
    if (found != persistent_owner_mutexes_.end()) {
      for (const auto& mutex : found->second)
      {
        auto release = effect;
        if (found->second.size() > 1) release.precision_degraded = true;
        emit_lock(mutex, release, field.getLocation(), point.stable_key(), owner,
                  {}, {}, recursive_mutexes_.count(path_key(mutex)) != 0,
                  owner_type(record) == "std::unique_lock",
                  owner_type(record) != "std::scoped_lock" &&
                      found->second.size() > 1);
      }
      return;
    }
    const auto* parent = llvm::dyn_cast<clang::CXXRecordDecl>(field.getParent());
    std::vector<RelativeObjectPath> alternatives;
    if (parent) {
      for (const auto* constructor : parent->ctors()) {
        for (const auto* initializer : constructor->inits()) {
          if (initializer->getMember() != &field || !initializer->getInit()) continue;
          const auto* construct = llvm::dyn_cast<clang::CXXConstructExpr>(
              initializer->getInit()->IgnoreParenImpCasts());
          if (!construct) continue;
          for (const auto* argument : construct->arguments()) {
            if (is_lock_tag(argument)) continue;
            const auto mutex = object_path(argument);
            bool present = false;
            for (const auto& existing : alternatives)
              if (path_key(existing) == path_key(mutex)) present = true;
            if (!present) alternatives.push_back(mutex);
          }
        }
      }
    }
    if (!alternatives.empty()) {
      for (const auto& mutex : alternatives) {
        auto release = effect;
        if (alternatives.size() > 1) release.precision_degraded = true;
        emit_lock(mutex, release, field.getLocation(), point.stable_key(), owner,
                  {}, {}, recursive_mutexes_.count(path_key(mutex)) != 0,
                  owner_type(record) == "std::unique_lock",
                  owner_type(record) != "std::scoped_lock" &&
                      alternatives.size() > 1);
      }
      return;
    }
    {
      RelativeObjectPath unresolved;
      unresolved.base = FormalObjectBase::concrete(
          {BaseObjectKind::unresolved, owner, owner, ObjectResolution::may_alias});
      auto degraded = effect;
      degraded.precision_degraded = true;
      emit_lock(std::move(unresolved), degraded, field.getLocation(),
                point.stable_key(), owner);
    }
  }

  void emit_destructor_call(const clang::CXXRecordDecl& record,
                            std::optional<RelativeObjectPath> receiver,
                            clang::SourceLocation location, std::string point) {
    const auto* destructor = record.getDestructor();
    const auto callee = usr(destructor);
    if (!callee) return;
    CppCallSiteFact call;
    call.caller_usr = function_id();
    call.callee_usr = *callee;
    call.location = where(sm(), location);
    call.program_point_key = std::move(point);
    call.receiver = std::move(receiver);
    const auto key = fact_key(call);
    add_unique(facts_.call_sites, call_keys_, key, std::move(call));
  }

  clang::ASTContext& context_;
  GlobalSymbolIndex& symbols_;
  CppProjectFacts& facts_;
  std::filesystem::path project_root_;
  const clang::FunctionDecl* current_function_ = nullptr;
  std::map<const clang::Stmt*, std::string> points_;
  std::map<std::string, std::vector<RelativeObjectPath>> owner_mutexes_;
  std::map<std::string, std::vector<RelativeObjectPath>> persistent_owner_mutexes_;
  std::set<std::string> recursive_mutexes_;
  std::set<std::string> function_keys_, call_keys_, access_keys_,
                        lock_keys_, address_keys_, control_flow_keys_;
};
}

void CppFactCollector::collect(clang::ASTContext& context, GlobalSymbolIndex& symbols,
                               CppProjectFacts& facts) const {
  CollectorVisitor visitor(context, symbols, facts, {});
  visitor.TraverseDecl(context.getTranslationUnitDecl());
}

void CppFactCollector::collect(clang::ASTContext& context, const std::string& project_root,
                               GlobalSymbolIndex& symbols, CppProjectFacts& facts) const {
  CollectorVisitor visitor(context, symbols, facts,
                           std::filesystem::absolute(project_root).lexically_normal());
  visitor.TraverseDecl(context.getTranslationUnitDecl());
}

}  // namespace ros2sa
