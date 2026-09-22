#include "ros2sa/clang_lockset_runner.hpp"

#include <map>
#include <set>

namespace ros2sa {

IntraproceduralLocksetResult ClangLocksetRunner::analyze(
    const FunctionControlFlow& flow,
    const std::string& function_usr,
    const std::vector<CppLockEventFact>& lock_events,
    const std::vector<CppMemoryAccessFact>& accesses,
    const LockState& entry_state) const {
  std::map<std::string, std::vector<const CppLockEventFact*>> events;
  std::set<std::string> access_points;
  for (const auto& event : lock_events)
    if (event.function_usr == function_usr)
      events[event.program_point_key].push_back(&event);
  for (const auto& access : accesses)
    if (access.function_usr == function_usr)
      access_points.insert(access.program_point_key);

  const auto states = ClangDataflowAdapter{}.run(
      flow, entry_state,
      [&events](const ProgramPoint& point, const LockState& before) {
        return LocksetAnalysis::transfer_point(events[point.stable_key()], before);
      });

  IntraproceduralLocksetResult result;
  result.before = states.before;
  result.after = states.after;
  result.exit_state = states.exit_state;
  const std::set<std::string> exceptional(
      states.exceptional_precision_degraded.begin(),
      states.exceptional_precision_degraded.end());
  for (const auto& point : access_points) {
    const auto found = states.before.find(point);
    if (found == states.before.end()) continue;
    auto observation = found->second;
    if (exceptional.count(point)) observation.degrade_precision();
    result.observations.emplace(point, std::move(observation));
  }
  return result;
}

}  // namespace ros2sa
