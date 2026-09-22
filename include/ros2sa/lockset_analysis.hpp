#pragma once

#include "ros2sa/clang_semantic_service.hpp"
#include "ros2sa/lock_state.hpp"

#include <map>
#include <vector>

namespace ros2sa {

struct IntraproceduralLocksetResult {
  std::map<std::string, LockState> before;
  std::map<std::string, LockState> after;
  std::map<std::string, LockState> observations;
  LockState exit_state;
};

class LocksetAnalysis {
 public:
  static LockState transfer_point(
      const std::vector<const CppLockEventFact*>& events,
      const LockState& before);

  IntraproceduralLocksetResult analyze(
      const CppControlFlowFact& cfg,
      const std::vector<CppLockEventFact>& lock_events,
      const std::vector<CppMemoryAccessFact>& accesses,
      const LockState& entry_state) const;
};

}  // namespace ros2sa
