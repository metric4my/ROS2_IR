#include "test.hpp"
#include "ros2sa/lockset_analysis.hpp"

using namespace ros2sa;

namespace {
RelativeObjectPath object(const char* name) {
  RelativeObjectPath path;
  path.base = FormalObjectBase::concrete(
      {BaseObjectKind::global_static, name, name, ObjectResolution::resolved});
  return path;
}
CppControlFlowFact linear(std::initializer_list<const char*> points) {
  CppControlFlowFact cfg;
  cfg.function_usr = "f";
  cfg.entry_key = "entry";
  cfg.exit_key = "exit";
  std::string previous = cfg.entry_key;
  for (const auto* point : points) {
    cfg.program_points.push_back(point);
    cfg.edges.emplace_back(previous, point);
    previous = point;
  }
  cfg.edges.emplace_back(previous, cfg.exit_key);
  return cfg;
}
CppLockEventFact event(const char* point, const char* lock,
                       AbstractLockOperationKind kind, const char* owner = "") {
  return {"f", object(lock), {kind, 1, kind == AbstractLockOperationKind::unknown_effect},
          owner, "", "", {}, point};
}
CppMemoryAccessFact access(const char* point) {
  return {"f", object("data"), CppAccessKind::write, {}, point};
}
LockIdentity lock(const char* name) {
  return {bind_object_path(object(name), {}), LockMode::exclusive};
}
}

TEST_CASE("lockset transfer records state before access and applies unlock") {
  const auto result = LocksetAnalysis{}.analyze(
      linear({"lock", "write", "unlock", "after"}),
      {event("lock", "mu", AbstractLockOperationKind::acquire),
       event("unlock", "mu", AbstractLockOperationKind::release)},
      {access("write"), access("after")}, LockState{});
  CHECK(result.observations.at("write").must_contains(lock("mu")));
  CHECK(!result.observations.at("after").may_contains(lock("mu")));
}

TEST_CASE("branch join unions may and intersects must") {
  CppControlFlowFact cfg{"f", {"locked", "plain", "join"},
      {{"entry", "locked"}, {"entry", "plain"}, {"locked", "join"},
       {"plain", "join"}, {"join", "exit"}}, "entry", "exit"};
  const auto result = LocksetAnalysis{}.analyze(
      cfg, {event("locked", "mu", AbstractLockOperationKind::acquire)},
      {access("join")}, LockState{});
  CHECK(result.observations.at("join").may_contains(lock("mu")));
  CHECK(!result.observations.at("join").must_contains(lock("mu")));
}

TEST_CASE("RAII multi-lock acquire and releases follow program points") {
  const auto result = LocksetAnalysis{}.analyze(
      linear({"a+", "b+", "write", "b-", "a-", "after"}),
      {event("a+", "a", AbstractLockOperationKind::scoped_acquire, "guard"),
       event("b+", "b", AbstractLockOperationKind::scoped_acquire, "guard"),
       event("b-", "b", AbstractLockOperationKind::scoped_release, "guard"),
       event("a-", "a", AbstractLockOperationKind::scoped_release, "guard")},
      {access("write"), access("after")}, LockState{});
  CHECK(result.observations.at("write").must_contains(lock("a")));
  CHECK(result.observations.at("write").must_contains(lock("b")));
  CHECK(!result.observations.at("after").may_contains(lock("a")));
  CHECK(!result.observations.at("after").may_contains(lock("b")));
}

TEST_CASE("unique lock defer lock move release and unknown effect degrade precisely") {
  auto deferred = event("defer", "mu", AbstractLockOperationKind::deferred_owner, "u1");
  deferred.owner_semantics = true;
  auto acquire = event("lock", "mu", AbstractLockOperationKind::acquire, "u1");
  acquire.owner_semantics = true;
  auto move = event("move", "mu", AbstractLockOperationKind::transfer_ownership, "u2");
  move.owner_semantics = true;
  move.source_owner_id = "u1";
  move.target_owner_id = "u2";
  auto release = event("release", "mu", AbstractLockOperationKind::abandon_ownership, "u2");
  release.owner_semantics = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"defer", "lock", "move", "release", "unknown", "write"}),
      {deferred, acquire, move, release,
       event("unknown", "mu", AbstractLockOperationKind::unknown_effect)},
      {access("write")}, LockState{});
  CHECK(!result.exit_state.owner("u1").may_own);
  CHECK(!result.exit_state.owner("u2").may_own);
  CHECK(result.exit_state.may_contains(lock("mu")));
  CHECK(!result.exit_state.must_contains(lock("mu")));
  CHECK(result.observations.at("write").precision_degraded());
}

TEST_CASE("fully unresolved unknown effect weakens every must-held lock") {
  auto unknown = event("unknown", "ignored", AbstractLockOperationKind::unknown_effect);
  unknown.object.base = FormalObjectBase::unresolved();
  const auto result = LocksetAnalysis{}.analyze(
      linear({"a", "b", "unknown", "write"}),
      {event("a", "a", AbstractLockOperationKind::acquire),
       event("b", "b", AbstractLockOperationKind::acquire), unknown},
      {access("write")}, LockState{});
  CHECK(result.observations.at("write").may_contains(lock("a")));
  CHECK(result.observations.at("write").may_contains(lock("b")));
  CHECK(!result.observations.at("write").must_contains(lock("a")));
  CHECK(!result.observations.at("write").must_contains(lock("b")));
  CHECK(result.observations.at("write").precision_degraded());
}

TEST_CASE("recursive lock depth remains held after one release") {
  auto first = event("l1", "rmu", AbstractLockOperationKind::acquire);
  auto second = event("l2", "rmu", AbstractLockOperationKind::acquire);
  auto release = event("u", "rmu", AbstractLockOperationKind::release);
  first.recursive = second.recursive = release.recursive = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"l1", "l2", "u", "write"}), {first, second, release},
      {access("write")}, LockState{});
  CHECK(result.observations.at("write").must_contains(lock("rmu")));
}

TEST_CASE("unique-lock try acquisition is may-held but not must-held") {
  auto attempt = event("try", "mu", AbstractLockOperationKind::try_acquire, "u");
  attempt.owner_semantics = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"try", "write"}), {attempt}, {access("write")}, LockState{});
  CHECK(result.observations.at("write").may_contains(lock("mu")));
  CHECK(!result.observations.at("write").must_contains(lock("mu")));
  CHECK(result.exit_state.owner("u").may_own);
  CHECK(!result.exit_state.owner("u").must_own);
}

TEST_CASE("unique-lock adopt and owner-aware unlock update lockset") {
  auto adopt = event("adopt", "mu", AbstractLockOperationKind::adopt_ownership, "u");
  adopt.owner_semantics = true;
  auto unlock = event("unlock", "mu", AbstractLockOperationKind::release, "u");
  unlock.owner_semantics = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"adopt", "held", "unlock", "after"}), {adopt, unlock},
      {access("held"), access("after")}, LockState{});
  CHECK(result.observations.at("held").must_contains(lock("mu")));
  CHECK(!result.observations.at("after").may_contains(lock("mu")));
  CHECK(!result.exit_state.owner("u").may_own);
  CHECK(result.exit_state.owner("u").mutex.has_value());
}

TEST_CASE("alternative owner bindings join instead of becoming simultaneous must locks") {
  auto a = event("bind", "a", AbstractLockOperationKind::scoped_acquire, "owner");
  auto b = event("bind", "b", AbstractLockOperationKind::scoped_acquire, "owner");
  a.owner_semantics = b.owner_semantics = true;
  a.operation.precision_degraded = b.operation.precision_degraded = true;
  a.alternative_binding = b.alternative_binding = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"bind", "write"}), {a, b}, {access("write")}, LockState{});
  CHECK(result.observations.at("write").may_contains(lock("a")));
  CHECK(result.observations.at("write").may_contains(lock("b")));
  CHECK(!result.observations.at("write").must_contains(lock("a")));
  CHECK(!result.observations.at("write").must_contains(lock("b")));
  CHECK(!result.exit_state.owner("owner").mutex.has_value());
  CHECK(result.exit_state.owner("owner").precision_degraded);
}

TEST_CASE("resolved unknown lock effect can acquire an initially free mutex") {
  const auto result = LocksetAnalysis{}.analyze(
      linear({"unknown", "write"}),
      {event("unknown", "mu", AbstractLockOperationKind::unknown_effect)},
      {access("write")}, LockState{});
  const auto& state = result.observations.at("write");
  CHECK(state.may_contains(lock("mu")));
  CHECK(!state.must_contains(lock("mu")));
  CHECK(state.precision_degraded());
}

TEST_CASE("conditional unique-lock destructor clears owner after possible release") {
  auto attempt = event("try", "mu", AbstractLockOperationKind::try_acquire, "u");
  auto destroy = event("destroy", "mu", AbstractLockOperationKind::scoped_release, "u");
  attempt.owner_semantics = destroy.owner_semantics = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"try", "destroy"}), {attempt, destroy}, {}, LockState{});
  CHECK(!result.exit_state.owner("u").may_own);
  CHECK(!result.exit_state.may_contains(lock("mu")));
}

TEST_CASE("unique-lock move assignment releases target's previous mutex") {
  auto acquire_a = event("a", "a", AbstractLockOperationKind::acquire, "target");
  auto acquire_b = event("b", "b", AbstractLockOperationKind::acquire, "source");
  auto move = event("move", "b", AbstractLockOperationKind::transfer_ownership, "target");
  acquire_a.owner_semantics = acquire_b.owner_semantics = move.owner_semantics = true;
  move.source_owner_id = "source";
  move.target_owner_id = "target";
  move.move_assignment = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"a", "b", "move"}), {acquire_a, acquire_b, move}, {}, LockState{});
  CHECK(!result.exit_state.may_contains(lock("a")));
  CHECK(result.exit_state.must_contains(lock("b")));
  CHECK(!result.exit_state.owner("source").may_own);
}

TEST_CASE("moved unique-lock unlock uses runtime owner binding") {
  auto acquire = event("acquire", "a", AbstractLockOperationKind::acquire, "source");
  auto move = event("move", "a", AbstractLockOperationKind::transfer_ownership, "target");
  auto unlock = event("unlock", "stale", AbstractLockOperationKind::release, "target");
  acquire.owner_semantics = move.owner_semantics = unlock.owner_semantics = true;
  move.source_owner_id = "source";
  move.target_owner_id = "target";
  const auto result = LocksetAnalysis{}.analyze(
      linear({"acquire", "move", "unlock"}), {acquire, move, unlock}, {}, LockState{});
  CHECK(!result.exit_state.may_contains(lock("a")));
  CHECK(!result.exit_state.owner("target").may_own);
}

TEST_CASE("alternative unique-lock destruction preserves conservative candidate locks") {
  auto acquire_a = event("bind", "a", AbstractLockOperationKind::scoped_acquire, "u");
  auto acquire_b = event("bind", "b", AbstractLockOperationKind::scoped_acquire, "u");
  auto release_a = event("destroy", "a", AbstractLockOperationKind::scoped_release, "u");
  auto release_b = event("destroy", "b", AbstractLockOperationKind::scoped_release, "u");
  for (auto* candidate : {&acquire_a, &acquire_b, &release_a, &release_b}) {
    candidate->owner_semantics = true;
    candidate->alternative_binding = true;
    candidate->operation.precision_degraded = true;
  }
  const auto result = LocksetAnalysis{}.analyze(
      linear({"bind", "destroy", "after"}),
      {acquire_a, acquire_b, release_a, release_b}, {access("after")}, LockState{});
  CHECK(result.observations.at("after").may_contains(lock("a")));
  CHECK(result.observations.at("after").may_contains(lock("b")));
  CHECK(!result.observations.at("after").must_contains(lock("a")));
  CHECK(!result.observations.at("after").must_contains(lock("b")));
  CHECK(!result.exit_state.owner("u").may_own);
  CHECK(result.observations.at("after").precision_degraded());
}

TEST_CASE("alternative owner destruction does not release independently held locks") {
  auto own_a = event("base-a", "a", AbstractLockOperationKind::acquire);
  auto own_b = event("base-b", "b", AbstractLockOperationKind::acquire);
  auto release_a = event("destroy", "a", AbstractLockOperationKind::scoped_release, "u");
  auto release_b = event("destroy", "b", AbstractLockOperationKind::scoped_release, "u");
  release_a.owner_semantics = release_b.owner_semantics = true;
  release_a.alternative_binding = release_b.alternative_binding = true;
  release_a.operation.precision_degraded = release_b.operation.precision_degraded = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"base-a", "base-b", "destroy", "after"}),
      {own_a, own_b, release_a, release_b}, {access("after")}, LockState{});
  CHECK(result.observations.at("after").must_contains(lock("a")));
  CHECK(result.observations.at("after").must_contains(lock("b")));
  CHECK(!result.exit_state.owner("u").may_own);
  CHECK(result.observations.at("after").precision_degraded());
}

TEST_CASE("unknown unique-lock construction records conditional ownership for destruction") {
  auto construct = event("construct", "mu", AbstractLockOperationKind::unknown_effect, "u");
  auto destroy = event("destroy", "mu", AbstractLockOperationKind::scoped_release, "u");
  construct.owner_semantics = destroy.owner_semantics = true;
  const auto result = LocksetAnalysis{}.analyze(
      linear({"construct", "held", "destroy", "after"}), {construct, destroy},
      {access("held"), access("after")}, LockState{});
  CHECK(result.observations.at("held").may_contains(lock("mu")));
  CHECK(result.observations.at("held").owner("u").may_own);
  CHECK(!result.observations.at("after").may_contains(lock("mu")));
  CHECK(!result.exit_state.owner("u").may_own);
}

TEST_CASE("fully unresolved unknown effect records an unresolved may-lock") {
  auto unknown = event("unknown", "ignored", AbstractLockOperationKind::unknown_effect);
  unknown.object.base = FormalObjectBase::unresolved();
  const LockIdentity unresolved{bind_object_path(unknown.object, {}), LockMode::exclusive};
  const auto result = LocksetAnalysis{}.analyze(
      linear({"unknown", "after"}), {unknown}, {access("after")}, LockState{});
  CHECK(result.observations.at("after").may_contains(unresolved));
  CHECK(!result.observations.at("after").must_contains(unresolved));
  CHECK(result.observations.at("after").precision_degraded());
}
