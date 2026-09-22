#pragma once

#include <cstddef>
#include <string>

namespace ros2sa {

enum class LockOperationRole {
  member_call, constructor, destructor, move_constructor, move_assignment
};
enum class LockConstructionTag {
  none, defer_lock, adopt_lock, try_to_lock, unsupported
};
enum class AbstractLockOperationKind {
  acquire, release, try_acquire, scoped_acquire, scoped_release,
  deferred_owner, adopt_ownership, transfer_ownership,
  abandon_ownership, unknown_effect
};

struct ResolvedLockOperation {
  std::string canonical_decl_usr;
  std::string canonical_owner_type;
  std::string canonical_member_name;
  LockOperationRole role = LockOperationRole::member_call;
  LockConstructionTag tag = LockConstructionTag::none;
  std::size_t lock_argument_count = 0;
};

struct AbstractLockOperation {
  AbstractLockOperationKind kind = AbstractLockOperationKind::unknown_effect;
  std::size_t lock_argument_count = 0;
  bool precision_degraded = false;
};

class LockSemanticModel {
 public:
  static const LockSemanticModel& standard_library();
  AbstractLockOperation classify(const ResolvedLockOperation& operation) const;
};

}  // namespace ros2sa
