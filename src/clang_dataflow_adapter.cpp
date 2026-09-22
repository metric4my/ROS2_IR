#include "ros2sa/clang_dataflow_adapter.hpp"

#include <clang/AST/ASTContext.h>
#include <clang/AST/Decl.h>
#include <clang/AST/ExprCXX.h>
#include <clang/Analysis/CFG.h>
#include <llvm/Config/llvm-config.h>

#include <deque>
#include <map>
#include <set>
#include <stdexcept>

namespace ros2sa {
#ifndef ROS2SA_LOCKSET_PUBLIC_CFG_FALLBACK
#error "Task 5 requires an explicitly selected Clang dataflow backend"
#endif
static_assert(LLVM_VERSION_MAJOR >= 14, "Clang 14 or newer is required");
namespace {
ProgramPointKind point_kind(clang::CFGElement::Kind kind) {
  switch (kind) {
    case clang::CFGElement::Statement:
    case clang::CFGElement::Constructor:
    case clang::CFGElement::CXXRecordTypedCall: return ProgramPointKind::statement;
    case clang::CFGElement::Initializer: return ProgramPointKind::initializer;
    case clang::CFGElement::AutomaticObjectDtor: return ProgramPointKind::automatic_dtor;
    case clang::CFGElement::TemporaryDtor: return ProgramPointKind::temporary_dtor;
    case clang::CFGElement::MemberDtor: return ProgramPointKind::member_dtor;
    case clang::CFGElement::BaseDtor: return ProgramPointKind::base_dtor;
    case clang::CFGElement::LifetimeEnds: return ProgramPointKind::lifetime_end;
    default: return ProgramPointKind::other;
  }
}
ProgramPoint make_point(const clang::CFGBlock& block, unsigned index,
                        const clang::CFGElement& element) {
  ProgramPoint point{block.getBlockID(), index, point_kind(element.getKind())};
  if (auto statement = element.getAs<clang::CFGStmt>()) point.statement = statement->getStmt();
  if (auto dtor = element.getAs<clang::CFGAutomaticObjDtor>()) {
    point.declaration = dtor->getVarDecl();
    point.cleanup_trigger = dtor->getTriggerStmt();
  }
  if (auto dtor = element.getAs<clang::CFGTemporaryDtor>())
    point.statement = dtor->getBindTemporaryExpr();
  if (auto dtor = element.getAs<clang::CFGMemberDtor>()) point.declaration = dtor->getFieldDecl();
  if (auto initializer = element.getAs<clang::CFGInitializer>())
    point.initializer = initializer->getInitializer();
  point.exceptional_transition = llvm::isa_and_nonnull<clang::CXXThrowExpr>(point.statement);
  // A public CFG successor does not expose a portable normal-vs-EH edge tag.
  // Conservatively mark states after calls/constructors as EH-affected, even
  // when the ordinary continuation is taken. This degrades precision only;
  // it does not erase held-lock information.
  point.potential_exception_transition =
      llvm::isa_and_nonnull<clang::CallExpr, clang::CXXConstructExpr,
                            clang::CXXNewExpr>(point.statement);
  return point;
}
}

std::string ProgramPoint::stable_key() const {
  return std::to_string(block_id) + ":" + std::to_string(element_index);
}

FunctionControlFlow ClangDataflowAdapter::build(const clang::FunctionDecl& function,
                                                 clang::ASTContext& context) const {
  FunctionControlFlow result;
  result.flow_sensitive_header_available = ROS2SA_FLOW_SENSITIVE_HEADER_AVAILABLE;
  clang::CFG::BuildOptions options;
  options.AddImplicitDtors = true;
  options.AddTemporaryDtors = true;
  options.AddInitializers = true;
  // Public CFG EH edges do not guarantee complete C++ unwinding cleanup on all
  // supported Clang versions. Expose the decision and do not assert exact EH locksets.
  options.AddEHEdges = true;
  result.add_implicit_dtors = options.AddImplicitDtors;
  result.add_temporary_dtors = options.AddTemporaryDtors;
  result.add_initializers = options.AddInitializers;
  result.exception_edges_explicit = true;
  result.exception_edges_modeled = options.AddEHEdges;
  const auto* body = function.getBody();
  if (!body) return result;
  auto cfg = clang::CFG::buildCFG(&function, const_cast<clang::Stmt*>(body), &context, options);
  if (!cfg) return result;
  auto block_entry = [](unsigned id) { return "block:" + std::to_string(id) + ":entry"; };
  auto block_exit = [](unsigned id) { return "block:" + std::to_string(id) + ":exit"; };
  result.entry_key = block_entry(cfg->getEntry().getBlockID());
  result.exit_key = block_exit(cfg->getExit().getBlockID());
  for (const auto* block : *cfg) {
    unsigned index = 0;
    std::string previous = block_entry(block->getBlockID());
    for (const auto& element : *block) {
      auto point = make_point(*block, index++, element);
      result.edges.emplace_back(previous, point.stable_key());
      previous = point.stable_key();
      result.points.push_back(std::move(point));
    }
    result.edges.emplace_back(previous, block_exit(block->getBlockID()));
    for (const auto successor : block->succs())
      if (const auto* next = successor.getReachableBlock())
        result.edges.emplace_back(block_exit(block->getBlockID()),
                                  block_entry(next->getBlockID()));
  }
  result.native_cfg_ = std::shared_ptr<const void>(cfg.release(), [](const void* pointer) {
    delete static_cast<const clang::CFG*>(pointer);
  });
  return result;
}

ProgramPointStates ClangDataflowAdapter::run(const FunctionControlFlow& flow,
                                              const LockState& initial,
                                              const TransferCallback& transfer) const {
  if (!flow.valid()) throw std::invalid_argument("missing Clang CFG");
  const auto& cfg = *static_cast<const clang::CFG*>(flow.native_cfg_.get());
  ProgramPointStates result;
  std::map<unsigned, LockState> entries;
  std::map<unsigned, bool> exceptional_entries;
  std::set<std::string> degraded;
  std::deque<const clang::CFGBlock*> pending;
  entries.emplace(cfg.getEntry().getBlockID(), initial);
  exceptional_entries.emplace(cfg.getEntry().getBlockID(), false);
  pending.push_back(&cfg.getEntry());
  while (!pending.empty()) {
    const auto* block = pending.front();
    pending.pop_front();
    auto state = entries.at(block->getBlockID());
    bool exceptional_path = exceptional_entries.at(block->getBlockID());
    unsigned index = 0;
    for (const auto& element : *block) {
      const ProgramPoint point = make_point(*block, index++, element);
      const auto key = point.stable_key();
      if (exceptional_path || point.exceptional_transition ||
          point.potential_exception_transition) degraded.insert(key);
      exceptional_path |= point.exceptional_transition || point.potential_exception_transition;
      result.before[key] = state;
      state = transfer(point, state);
      result.after[key] = state;
    }
    for (const auto successor : block->succs()) {
      const auto* next = successor.getReachableBlock();
      if (!next) continue;
      const auto id = next->getBlockID();
      const auto existing = entries.find(id);
      if (existing == entries.end()) {
        entries.emplace(id, state);
        exceptional_entries.emplace(id, exceptional_path);
        pending.push_back(next);
      } else {
        auto merged = join(existing->second, state);
        const bool new_exceptional = exceptional_entries.at(id) || exceptional_path;
        if (merged.canonical_key() != existing->second.canonical_key() ||
            new_exceptional != exceptional_entries.at(id)) {
          existing->second = std::move(merged);
          exceptional_entries[id] = new_exceptional;
          pending.push_back(next);
        }
      }
    }
  }
  const auto exit = entries.find(cfg.getExit().getBlockID());
  if (exit != entries.end()) result.exit_state = exit->second;
  result.exceptional_precision_degraded.assign(degraded.begin(), degraded.end());
  return result;
}

}  // namespace ros2sa
