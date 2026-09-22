#include "ros2sa/lock_semantic_model.hpp"

namespace ros2sa {
namespace {
std::string template_owner(const std::string& canonical_type) {
  const auto angle = canonical_type.find('<');
  return angle == std::string::npos ? canonical_type : canonical_type.substr(0, angle);
}
AbstractLockOperation effect(AbstractLockOperationKind kind, std::size_t count = 0) {
  return {kind, count, kind == AbstractLockOperationKind::unknown_effect};
}
}

const LockSemanticModel& LockSemanticModel::standard_library() {
  static const LockSemanticModel model;
  return model;
}

AbstractLockOperation LockSemanticModel::classify(
    const ResolvedLockOperation& operation) const {
  if (operation.canonical_decl_usr.empty())
    return effect(AbstractLockOperationKind::unknown_effect);
  const auto owner = template_owner(operation.canonical_owner_type);
  const auto name = operation.canonical_member_name;

  if (owner == "std::mutex" || owner == "std::recursive_mutex") {
    if (operation.role == LockOperationRole::member_call && name == "lock")
      return effect(AbstractLockOperationKind::acquire, 1);
    if (operation.role == LockOperationRole::member_call && name == "unlock")
      return effect(AbstractLockOperationKind::release, 1);
    return effect(AbstractLockOperationKind::unknown_effect);
  }

  if (owner == "std::lock_guard" || owner == "std::scoped_lock") {
    const auto constructor_name =
        owner == "std::lock_guard" ? "lock_guard" : "scoped_lock";
    if (operation.role == LockOperationRole::constructor &&
        name == constructor_name) {
      if (operation.tag == LockConstructionTag::none)
        return effect(AbstractLockOperationKind::scoped_acquire,
                      operation.lock_argument_count);
      if (operation.tag == LockConstructionTag::adopt_lock)
        return effect(AbstractLockOperationKind::adopt_ownership,
                      operation.lock_argument_count);
    }
    if (operation.role == LockOperationRole::destructor)
      return effect(AbstractLockOperationKind::scoped_release,
                    operation.lock_argument_count);
    return effect(AbstractLockOperationKind::unknown_effect);
  }

  if (owner != "std::unique_lock")
    return effect(AbstractLockOperationKind::unknown_effect);
  if (operation.role == LockOperationRole::move_constructor ||
      operation.role == LockOperationRole::move_assignment)
    return effect(AbstractLockOperationKind::transfer_ownership, 1);
  if (operation.role == LockOperationRole::destructor)
    return effect(AbstractLockOperationKind::scoped_release, 1);
  if (operation.role == LockOperationRole::constructor &&
      name == "unique_lock") {
    switch (operation.tag) {
      case LockConstructionTag::none:
        return effect(AbstractLockOperationKind::scoped_acquire, 1);
      case LockConstructionTag::defer_lock:
        return effect(AbstractLockOperationKind::deferred_owner, 1);
      case LockConstructionTag::adopt_lock:
        return effect(AbstractLockOperationKind::adopt_ownership, 1);
      case LockConstructionTag::try_to_lock:
        return effect(AbstractLockOperationKind::try_acquire, 1);
      case LockConstructionTag::unsupported:
        return effect(AbstractLockOperationKind::unknown_effect);
    }
  }
  if (operation.role == LockOperationRole::member_call) {
    if (name == "lock")
      return effect(AbstractLockOperationKind::acquire, 1);
    if (name == "unlock")
      return effect(AbstractLockOperationKind::release, 1);
    if (name == "release")
      return effect(AbstractLockOperationKind::abandon_ownership, 1);
  }
  return effect(AbstractLockOperationKind::unknown_effect);
}
}  // namespace ros2sa
