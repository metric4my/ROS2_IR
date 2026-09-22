#include "ros2sa/lockset_analysis.hpp"

#include <deque>
#include <set>
#include <string>

namespace ros2sa {
namespace {
AbstractObjectIdentity relative_object(const RelativeObjectPath& path) {
  AbstractObjectIdentity object;
  switch (path.base.kind) {
    case FormalBaseKind::this_object:
      object.base = {BaseObjectKind::formal_this, "this", "this",
                     ObjectResolution::resolved};
      object.resolution = ObjectResolution::resolved;
      break;
    case FormalBaseKind::parameter: {
      const auto id = "param" + std::to_string(path.base.parameter_index);
      object.base = {BaseObjectKind::formal_parameter, id, id,
                     ObjectResolution::resolved};
      object.resolution = ObjectResolution::resolved;
      break;
    }
    case FormalBaseKind::concrete:
      object.base = path.base.concrete_base;
      object.resolution = path.base.concrete_base.resolution;
      break;
    case FormalBaseKind::unresolved:
      object.base = {BaseObjectKind::unresolved, "", "unresolved",
                     ObjectResolution::unresolved};
      object.resolution = ObjectResolution::unresolved;
      break;
  }
  object.fields = path.fields;
  return object;
}

LockIdentity lock_identity(const CppLockEventFact& event) {
  return {relative_object(event.object), LockMode::exclusive};
}

LockState release_owned(LockState state, const CppLockEventFact& event,
                        const LockIdentity& lock) {
  if (!event.owner_semantics || event.owner_id.empty()) {
    state.release(lock, event.recursive);
    return state;
  }
  const auto owner = state.owner(event.owner_id);
  if (!owner.mutex) {
    if (owner.may_own) state.weaken_all_must_locks();
    state.set_owner(event.owner_id, {});
    return state;
  }
  const auto& owned_lock = *owner.mutex;
  if (owner.must_own) {
    state.release(owned_lock, event.recursive);
    state.set_owner(event.owner_id, {owner.mutex, false, false,
                                     owner.precision_degraded});
  } else if (owner.may_own) {
    state.release(owned_lock, event.recursive);
  }
  state.set_owner(event.owner_id, {owner.mutex, false, false,
                                   owner.precision_degraded});
  return state;
}

LockState transfer(const CppLockEventFact& event, LockState state) {
  const auto lock = lock_identity(event);
  switch (event.operation.kind) {
    case AbstractLockOperationKind::acquire:
    case AbstractLockOperationKind::scoped_acquire:
      state.acquire(lock, event.recursive);
      if (event.owner_semantics && !event.owner_id.empty())
        state.set_owner(event.owner_id, {lock, true, true,
                                         event.operation.precision_degraded});
      break;
    case AbstractLockOperationKind::try_acquire: {
      auto acquired = state;
      acquired.acquire(lock, event.recursive);
      if (event.owner_semantics && !event.owner_id.empty()) {
        acquired.set_owner(event.owner_id, {lock, true, true, false});
        state.set_owner(event.owner_id, {lock, false, false, false});
      }
      state = join(state, acquired);
      break;
    }
    case AbstractLockOperationKind::release:
    case AbstractLockOperationKind::scoped_release:
      state = release_owned(std::move(state), event, lock);
      break;
    case AbstractLockOperationKind::deferred_owner:
      if (!event.owner_id.empty())
        state.set_owner(event.owner_id, {lock, false, false, false});
      break;
    case AbstractLockOperationKind::adopt_ownership:
      state.acquire(lock, event.recursive);
      if (!event.owner_id.empty())
        state.set_owner(event.owner_id, {lock, true, true, false});
      break;
    case AbstractLockOperationKind::transfer_ownership:
      if (event.move_assignment && !event.target_owner_id.empty()) {
        const auto prior = state.owner(event.target_owner_id);
        if (prior.may_own && prior.mutex) {
          CppLockEventFact release = event;
          release.owner_id = event.target_owner_id;
          state = release_owned(std::move(state), release, *prior.mutex);
        } else if (prior.may_own) {
          state.weaken_all_must_locks();
        }
      }
      state.transfer_owner(event.source_owner_id, event.target_owner_id);
      break;
    case AbstractLockOperationKind::abandon_ownership:
      if (!event.owner_id.empty()) state.set_owner(event.owner_id, {});
      break;
    case AbstractLockOperationKind::unknown_effect:
      if (event.object.base.kind == FormalBaseKind::unresolved ||
          (event.object.base.kind == FormalBaseKind::concrete &&
           event.object.base.concrete_base.resolution != ObjectResolution::resolved)) {
        state.weaken_all_must_locks();
        auto acquired = state;
        acquired.acquire(lock, event.recursive);
        state = join(state, acquired);
      } else {
        auto released = state;
        released.release(lock, event.recursive);
        auto acquired = state;
        acquired.acquire(lock, event.recursive);
        state = join(join(state, released), acquired);
        state.degrade_precision();
      }
      if (event.owner_semantics && !event.owner_id.empty())
        state.set_owner(event.owner_id, {lock, true, false, true});
      break;
  }
  if (event.operation.precision_degraded) state.degrade_precision();
  return state;
}
}

LockState LocksetAnalysis::transfer_point(
    const std::vector<const CppLockEventFact*>& point_events,
    const LockState& before) {
  auto state = before;
  std::set<const CppLockEventFact*> handled;
  for (const auto* event : point_events) {
    if (handled.count(event)) continue;
    if (!event->alternative_binding) {
      state = transfer(*event, std::move(state));
      continue;
    }
    if (event->owner_semantics &&
        (event->operation.kind == AbstractLockOperationKind::release ||
         event->operation.kind == AbstractLockOperationKind::scoped_release)) {
      for (const auto* candidate : point_events) {
        if (!candidate->alternative_binding ||
            candidate->owner_id != event->owner_id ||
            candidate->operation.kind != event->operation.kind)
          continue;
        handled.insert(candidate);
      }
      // The joined lattice no longer records which mutually-exclusive mutex
      // this owner held.  Clearing every candidate would be unsound when a
      // candidate is also held independently, so retain the conservative
      // may-locks and only end the owner's lifetime.
      state.degrade_precision();
      state.set_owner(event->owner_id, {});
      continue;
    }
    std::optional<LockState> alternatives;
    for (const auto* candidate : point_events) {
      if (!candidate->alternative_binding ||
          candidate->owner_id != event->owner_id ||
          candidate->operation.kind != event->operation.kind)
        continue;
      handled.insert(candidate);
      auto branch = transfer(*candidate, state);
      alternatives = alternatives ? join(*alternatives, branch) : branch;
    }
    if (alternatives) state = std::move(*alternatives);
  }
  return state;
}

IntraproceduralLocksetResult LocksetAnalysis::analyze(
    const CppControlFlowFact& cfg,
    const std::vector<CppLockEventFact>& lock_events,
    const std::vector<CppMemoryAccessFact>& accesses,
    const LockState& entry_state) const {
  IntraproceduralLocksetResult result;
  std::map<std::string, std::vector<std::string>> successors;
  std::map<std::string, std::vector<const CppLockEventFact*>> events;
  std::set<std::string> access_points;
  for (const auto& edge : cfg.edges) successors[edge.first].push_back(edge.second);
  for (const auto& event : lock_events)
    if (event.function_usr == cfg.function_usr)
      events[event.program_point_key].push_back(&event);
  for (const auto& access : accesses)
    if (access.function_usr == cfg.function_usr)
      access_points.insert(access.program_point_key);

  std::map<std::string, LockState> entries;
  std::deque<std::string> pending;
  entries.emplace(cfg.entry_key, entry_state);
  pending.push_back(cfg.entry_key);
  while (!pending.empty()) {
    const auto point = pending.front();
    pending.pop_front();
    auto state = entries.at(point);
    result.before[point] = state;
    if (access_points.count(point)) result.observations[point] = state;
    state = transfer_point(events[point], state);
    result.after[point] = state;
    for (const auto& successor : successors[point]) {
      const auto found = entries.find(successor);
      if (found == entries.end()) {
        entries.emplace(successor, state);
        pending.push_back(successor);
      } else {
        auto merged = join(found->second, state);
        if (merged.canonical_key() != found->second.canonical_key()) {
          found->second = std::move(merged);
          pending.push_back(successor);
        }
      }
    }
  }
  const auto exit = entries.find(cfg.exit_key);
  if (exit != entries.end()) result.exit_state = exit->second;
  return result;
}

}  // namespace ros2sa
