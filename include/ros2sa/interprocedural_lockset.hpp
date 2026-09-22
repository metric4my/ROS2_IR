#pragma once

#include "ros2sa/clang_semantic_service.hpp"
#include "ros2sa/lock_state.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace ros2sa {

struct InterproceduralLocksetConfig {
  std::size_t context_limit_per_function = 16;
};

struct RootLocksetContext {
  std::string function_id;
  LockState entry_state;
  ObjectBindingEnvironment bindings;
};

struct InterproceduralObservation {
  std::string function_id;
  std::string context_id;
  std::string program_point_key;
  AbstractObjectIdentity object;
  CppAccessKind kind = CppAccessKind::read;
  SourceLocation location;
  LockState state;
};

struct InterproceduralFunctionSummary {
  std::string function_id;
  std::string context_id;
  LockState entry_state;
  ObjectBindingEnvironment bindings;
  LockState exit_state;
  bool precision_degraded = false;
};

struct InterproceduralLocksetResult {
  std::vector<InterproceduralFunctionSummary> summaries;
  std::vector<InterproceduralObservation> observations;
  std::string canonical_key() const;
};

class InterproceduralLocksetAnalysis {
 public:
  explicit InterproceduralLocksetAnalysis(
      InterproceduralLocksetConfig config = {});

  InterproceduralLocksetResult analyze(
      const CppProjectFacts& facts,
      const std::vector<RootLocksetContext>& roots) const;

 private:
  InterproceduralLocksetConfig config_;
};

}  // namespace ros2sa
