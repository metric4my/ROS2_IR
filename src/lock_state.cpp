#include "ros2sa/lock_state.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace ros2sa {
namespace {
int value(RecursiveDepth depth) { return static_cast<int>(depth); }
RecursiveDepth depth(int number) {
  return static_cast<RecursiveDepth>(std::max(0, std::min(2, number)));
}
std::string part(const std::string& text) {
  return std::to_string(text.size()) + ":" + text + ";";
}
bool same_mutex(const std::optional<LockIdentity>& left,
                const std::optional<LockIdentity>& right) {
  if (!left || !right) return !left && !right;
  return left->stable_key() == right->stable_key();
}
}  // namespace

std::string LockIdentity::stable_key() const {
  return part(object.stable_key()) + (mode == LockMode::exclusive ? "exclusive" : "shared");
}

void LockState::acquire(const LockIdentity& lock, bool recursive) {
  auto& bounds = held_[lock.stable_key()];
  if (recursive) {
    bounds.may = depth(value(bounds.may) + 1);
    bounds.must = depth(value(bounds.must) + 1);
  } else {
    bounds = {RecursiveDepth::one, RecursiveDepth::one};
  }
}

void LockState::release(const LockIdentity& lock, bool recursive) {
  const auto key = lock.stable_key();
  const auto found = held_.find(key);
  if (found == held_.end()) return;
  if (recursive) {
    if (found->second.may == RecursiveDepth::two_or_more ||
        found->second.must == RecursiveDepth::two_or_more)
      precision_degraded_ = true;
    found->second.may = found->second.may == RecursiveDepth::two_or_more
                            ? RecursiveDepth::two_or_more
                            : depth(value(found->second.may) - 1);
    found->second.must = depth(value(found->second.must) - 1);
  } else {
    found->second = {};
  }
  if (found->second.may == RecursiveDepth::zero &&
      found->second.must == RecursiveDepth::zero)
    held_.erase(found);
}

bool LockState::may_contains(const LockIdentity& lock) const {
  return recursive_depth(lock).may != RecursiveDepth::zero;
}

bool LockState::must_contains(const LockIdentity& lock) const {
  return recursive_depth(lock).must != RecursiveDepth::zero;
}

RecursiveDepthBounds LockState::recursive_depth(const LockIdentity& lock) const {
  const auto found = held_.find(lock.stable_key());
  return found == held_.end() ? RecursiveDepthBounds{} : found->second;
}

void LockState::set_owner(std::string owner_id, UniqueLockOwnerState owner) {
  if (!owner.may_own) {
    owner.must_own = false;
  }
  precision_degraded_ = precision_degraded_ || owner.precision_degraded;
  owners_[std::move(owner_id)] = std::move(owner);
}

UniqueLockOwnerState LockState::owner(const std::string& owner_id) const {
  const auto found = owners_.find(owner_id);
  return found == owners_.end() ? UniqueLockOwnerState{} : found->second;
}

void LockState::transfer_owner(const std::string& source_id,
                               const std::string& target_id) {
  if (source_id == target_id) return;
  const auto source = owner(source_id);
  set_owner(target_id, source);
  set_owner(source_id, {});
}

bool LockState::valid() const {
  for (const auto& item : held_)
    if (value(item.second.must) > value(item.second.may)) return false;
  for (const auto& item : owners_)
    if (item.second.must_own && !item.second.may_own) return false;
  return true;
}

void LockState::weaken_all_must_locks() {
  for (auto& item : held_) item.second.must = RecursiveDepth::zero;
  for (auto& item : owners_) {
    item.second.must_own = false;
    item.second.precision_degraded = true;
  }
  precision_degraded_ = true;
}

std::string LockState::canonical_key() const {
  std::ostringstream out;
  out << (precision_degraded_ ? 'd' : 'p');
  for (const auto& item : held_)
    out << part(item.first) << value(item.second.may) << value(item.second.must);
  out << '|';
  for (const auto& item : owners_) {
    out << part(item.first) << item.second.may_own << item.second.must_own
        << item.second.precision_degraded;
    out << part(item.second.mutex ? item.second.mutex->stable_key() : "");
  }
  return out.str();
}

LockState join(const LockState& left, const LockState& right) {
  LockState result;
  result.precision_degraded_ = left.precision_degraded_ || right.precision_degraded_;
  for (const auto& item : left.held_) result.held_[item.first] = {};
  for (const auto& item : right.held_) result.held_[item.first] = {};
  for (auto& item : result.held_) {
    const auto left_found = left.held_.find(item.first);
    const auto right_found = right.held_.find(item.first);
    const auto a = left_found == left.held_.end() ? RecursiveDepthBounds{} : left_found->second;
    const auto b = right_found == right.held_.end() ? RecursiveDepthBounds{} : right_found->second;
    item.second.may = depth(std::max(value(a.may), value(b.may)));
    item.second.must = depth(std::min(value(a.must), value(b.must)));
  }
  for (const auto& item : left.owners_) result.owners_[item.first] = {};
  for (const auto& item : right.owners_) result.owners_[item.first] = {};
  for (auto& item : result.owners_) {
    const auto a = left.owner(item.first);
    const auto b = right.owner(item.first);
    item.second.may_own = a.may_own || b.may_own;
    item.second.must_own = a.must_own && b.must_own;
    item.second.precision_degraded =
        a.precision_degraded || b.precision_degraded;
    if (same_mutex(a.mutex, b.mutex)) item.second.mutex = a.mutex;
    else {
      item.second.mutex.reset();
      item.second.must_own = false;
      item.second.precision_degraded = true;
      result.precision_degraded_ = true;
    }
  }
  return result;
}

}  // namespace ros2sa
