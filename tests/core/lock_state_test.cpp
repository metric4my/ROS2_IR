#include "test.hpp"
#include "ros2sa/lock_state.hpp"

using namespace ros2sa;

namespace {
LockIdentity lock(const char* symbol) {
  return {AbstractObjectIdentity{{BaseObjectKind::global_static, symbol, symbol,
                                   ObjectResolution::resolved}, {}, ObjectResolution::resolved, ""},
          LockMode::exclusive};
}
}

TEST_CASE("lock state merge unions may and intersects must") {
  auto a = LockState{};
  auto b = LockState{};
  a.acquire(lock("a"));
  b.acquire(lock("b"));
  const auto merged = join(a, b);
  CHECK(merged.may_contains(lock("a")));
  CHECK(merged.may_contains(lock("b")));
  CHECK(!merged.must_contains(lock("a")));
  CHECK(!merged.must_contains(lock("b")));
  CHECK(merged.valid());
}

TEST_CASE("recursive depth saturates and one release still holds") {
  auto state = LockState{};
  const auto mu = lock("recursive_mu");
  state.acquire(mu, true);
  CHECK_EQ(state.recursive_depth(mu).must, RecursiveDepth::one);
  state.acquire(mu, true);
  CHECK_EQ(state.recursive_depth(mu).must, RecursiveDepth::two_or_more);
  state.acquire(mu, true);
  state.release(mu, true);
  CHECK(state.must_contains(mu));
  CHECK(state.may_contains(mu));
  CHECK(state.precision_degraded());
  CHECK(state.valid());
}

TEST_CASE("recursive merge retains may depth without false must") {
  const auto mu = lock("recursive_mu");
  auto held = LockState{};
  held.acquire(mu, true);
  const auto merged = join(held, LockState{});
  CHECK_EQ(merged.recursive_depth(mu).may, RecursiveDepth::one);
  CHECK_EQ(merged.recursive_depth(mu).must, RecursiveDepth::zero);
  CHECK(merged.may_contains(mu));
  CHECK(!merged.must_contains(mu));
}

TEST_CASE("unique lock owner transfer clears source and preserves target") {
  const auto mu = lock("mu");
  auto state = LockState{};
  state.acquire(mu);
  state.set_owner("owner_a", UniqueLockOwnerState{mu, true, true, false});
  state.transfer_owner("owner_a", "owner_b");
  CHECK(!state.owner("owner_a").may_own);
  CHECK(!state.owner("owner_a").must_own);
  CHECK(state.owner("owner_b").may_own);
  CHECK(state.owner("owner_b").must_own);
  CHECK_EQ(state.owner("owner_b").mutex->stable_key(), mu.stable_key());
}

TEST_CASE("unique lock owner merge weakens must ownership") {
  const auto mu = lock("mu");
  auto left = LockState{};
  left.set_owner("guard", UniqueLockOwnerState{mu, true, true, false});
  const auto merged = join(left, LockState{});
  CHECK(merged.owner("guard").may_own);
  CHECK(!merged.owner("guard").must_own);
  CHECK(merged.valid());
  CHECK_EQ(merged.canonical_key(), join(LockState{}, left).canonical_key());
}
