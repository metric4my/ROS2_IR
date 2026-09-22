#pragma once

#include "ros2sa/abstract_object.hpp"

#include <map>
#include <optional>
#include <string>

namespace ros2sa {

enum class LockMode { exclusive, shared };
enum class RecursiveDepth { zero = 0, one = 1, two_or_more = 2 };

struct LockIdentity {
  AbstractObjectIdentity object;
  LockMode mode = LockMode::exclusive;
  std::string stable_key() const;
};

struct RecursiveDepthBounds {
  RecursiveDepth may = RecursiveDepth::zero;
  RecursiveDepth must = RecursiveDepth::zero;
};

struct UniqueLockOwnerState {
  std::optional<LockIdentity> mutex;
  bool may_own = false;
  bool must_own = false;
  bool precision_degraded = false;
};

class LockState {
 public:
  void acquire(const LockIdentity& lock, bool recursive = false);
  void release(const LockIdentity& lock, bool recursive = false);
  bool may_contains(const LockIdentity& lock) const;
  bool must_contains(const LockIdentity& lock) const;
  RecursiveDepthBounds recursive_depth(const LockIdentity& lock) const;

  void set_owner(std::string owner_id, UniqueLockOwnerState owner);
  UniqueLockOwnerState owner(const std::string& owner_id) const;
  void transfer_owner(const std::string& source_id, const std::string& target_id);

  bool valid() const;
  void degrade_precision() { precision_degraded_ = true; }
  void weaken_all_must_locks();
  bool precision_degraded() const { return precision_degraded_; }
  std::string canonical_key() const;

  friend LockState join(const LockState& left, const LockState& right);

 private:
  std::map<std::string, RecursiveDepthBounds> held_;
  std::map<std::string, UniqueLockOwnerState> owners_;
  bool precision_degraded_ = false;
};

LockState join(const LockState& left, const LockState& right);

}  // namespace ros2sa
