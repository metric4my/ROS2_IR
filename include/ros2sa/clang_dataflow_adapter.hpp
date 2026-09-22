#pragma once

#include "ros2sa/lock_state.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace clang {
class ASTContext;
class FunctionDecl;
class Stmt;
class Decl;
class CXXCtorInitializer;
}

namespace ros2sa {

enum class ProgramPointKind { statement, initializer, automatic_dtor, temporary_dtor,
                              member_dtor, base_dtor, lifetime_end, other };
enum class DataflowBackend { public_cfg_fallback };

struct ProgramPoint {
  unsigned block_id = 0;
  unsigned element_index = 0;
  ProgramPointKind kind = ProgramPointKind::other;
  // Transient Clang semantic origins, valid only while the AST is alive.
  // Project-wide facts must resolve these to stable identities before storage.
  const clang::Stmt* statement = nullptr;
  const clang::Stmt* cleanup_trigger = nullptr;
  const clang::Decl* declaration = nullptr;
  const clang::CXXCtorInitializer* initializer = nullptr;
  bool exceptional_transition = false;
  bool potential_exception_transition = false;
  std::string stable_key() const;
};

struct FunctionControlFlow {
  std::vector<ProgramPoint> points;
  std::vector<std::pair<std::string, std::string>> edges;
  std::string entry_key;
  std::string exit_key;
  DataflowBackend backend = DataflowBackend::public_cfg_fallback;
  bool flow_sensitive_header_available = false;
  bool add_implicit_dtors = false;
  bool add_temporary_dtors = false;
  bool add_initializers = false;
  bool exception_edges_explicit = false;
  bool exception_edges_modeled = false;
  bool exception_cleanup_exact = false;
  bool valid() const { return static_cast<bool>(native_cfg_); }

 private:
  // Clang CFG ownership stays private; callers use transient semantic origins.
  std::shared_ptr<const void> native_cfg_;
  friend class ClangDataflowAdapter;
};

using TransferCallback = std::function<LockState(const ProgramPoint&, const LockState&)>;

struct ProgramPointStates {
  std::map<std::string, LockState> before;
  std::map<std::string, LockState> after;
  std::vector<std::string> exceptional_precision_degraded;
  LockState exit_state;
};

class ClangDataflowAdapter {
 public:
  FunctionControlFlow build(const clang::FunctionDecl& function, clang::ASTContext& context) const;
  ProgramPointStates run(const FunctionControlFlow& flow, const LockState& initial,
                         const TransferCallback& transfer) const;
};

}  // namespace ros2sa
