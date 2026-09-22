#pragma once

#include "ros2sa/clang_dataflow_adapter.hpp"
#include "ros2sa/lockset_analysis.hpp"

namespace ros2sa {

// Clang-side production scheduler. LLVM-version-specific traversal remains
// confined to ClangDataflowAdapter; the core transfer lattice stays portable.
class ClangLocksetRunner {
 public:
  IntraproceduralLocksetResult analyze(
      const FunctionControlFlow& flow,
      const std::string& function_usr,
      const std::vector<CppLockEventFact>& lock_events,
      const std::vector<CppMemoryAccessFact>& accesses,
      const LockState& entry_state) const;
};

}  // namespace ros2sa
