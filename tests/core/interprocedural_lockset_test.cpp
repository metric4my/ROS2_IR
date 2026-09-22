#include "test.hpp"
#include "ros2sa/interprocedural_lockset.hpp"

#include <algorithm>
#include <stdexcept>

using namespace ros2sa;

namespace {
RelativeObjectPath concrete(const char* name) {
  RelativeObjectPath path;
  path.base = FormalObjectBase::concrete(
      {BaseObjectKind::global_static, name, name, ObjectResolution::resolved});
  return path;
}
RelativeObjectPath parameter(std::size_t index, const char* field = nullptr) {
  RelativeObjectPath path;
  path.base = FormalObjectBase::parameter(index);
  if (field) path.fields.push_back({std::string("field:") + field, field});
  return path;
}
RelativeObjectPath receiver(const char* field) {
  RelativeObjectPath path;
  path.base = FormalObjectBase::this_object();
  path.fields.push_back({std::string("field:") + field, field});
  return path;
}
CppControlFlowFact linear(const char* function,
                          std::initializer_list<const char*> points) {
  CppControlFlowFact cfg;
  cfg.function_usr = function;
  cfg.entry_key = std::string(function) + ":entry";
  cfg.exit_key = std::string(function) + ":exit";
  std::string previous = cfg.entry_key;
  for (const auto* point : points) {
    const std::string key = std::string(function) + ":" + point;
    cfg.program_points.push_back(key);
    cfg.edges.emplace_back(previous, key);
    previous = key;
  }
  cfg.edges.emplace_back(previous, cfg.exit_key);
  return cfg;
}
CppLockEventFact lock_event(const char* function, const char* point,
                            RelativeObjectPath object,
                            AbstractLockOperationKind kind) {
  CppLockEventFact event;
  event.function_usr = function;
  event.object = std::move(object);
  event.operation.kind = kind;
  event.program_point_key = std::string(function) + ":" + point;
  return event;
}
CppMemoryAccessFact access(const char* function, const char* point,
                           RelativeObjectPath object) {
  return {function, std::move(object), CppAccessKind::write, {},
          std::string(function) + ":" + point};
}
CppCallSiteFact call(const char* caller, const char* point, const char* callee,
                     std::vector<RelativeObjectPath> arguments = {},
                     std::optional<RelativeObjectPath> recv = std::nullopt) {
  CppCallSiteFact fact;
  fact.caller_usr = caller;
  fact.callee_usr = callee;
  fact.program_point_key = std::string(caller) + ":" + point;
  fact.arguments = std::move(arguments);
  fact.receiver = std::move(recv);
  return fact;
}
LockIdentity lock(const char* name) {
  return {bind_object_path(concrete(name), {}), LockMode::exclusive};
}
RootLocksetContext root(const char* function, LockState state = {},
                        ObjectBindingEnvironment bindings = {}) {
  return {function, std::move(state), std::move(bindings)};
}
const InterproceduralObservation& observation(
    const InterproceduralLocksetResult& result, const char* function,
    const char* point, const char* object_name = nullptr) {
  const auto key = std::string(function) + ":" + point;
  const auto found = std::find_if(
      result.observations.begin(), result.observations.end(),
      [&](const auto& item) {
        return item.function_id == function && item.program_point_key == key &&
               (!object_name || item.object.display_name() == object_name);
      });
  if (found == result.observations.end())
    throw std::runtime_error("expected interprocedural observation was not found");
  return *found;
}
CppProjectFacts project(std::initializer_list<CppControlFlowFact> cfgs) {
  CppProjectFacts facts;
  facts.control_flows.assign(cfgs);
  return facts;
}
}

TEST_CASE("caller-held lock protects a callee access") {
  auto facts = project({linear("caller", {"lock", "call"}),
                        linear("callee", {"write"})});
  facts.lock_events.push_back(lock_event(
      "caller", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.call_sites.push_back(call("caller", "call", "callee"));
  facts.memory_accesses.push_back(access("callee", "write", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("caller")});
  CHECK(observation(result, "callee", "write").state.must_contains(lock("mu")));
}

TEST_CASE("callee-local lock protects its access and its exit effect returns") {
  auto facts = project({linear("caller", {"call", "after"}),
                        linear("callee", {"lock", "write"})});
  facts.call_sites.push_back(call("caller", "call", "callee"));
  facts.lock_events.push_back(lock_event(
      "callee", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.memory_accesses = {access("callee", "write", concrete("data")),
                           access("caller", "after", concrete("data"))};
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("caller")});
  CHECK(observation(result, "callee", "write").state.must_contains(lock("mu")));
  CHECK(observation(result, "caller", "after").state.must_contains(lock("mu")));
}

TEST_CASE("callee exit effects on formal objects are rebound into the caller") {
  auto facts = project({linear("caller", {"call", "after"}),
                        linear("callee", {"lock"})});
  facts.call_sites.push_back(call("caller", "call", "callee", {concrete("actual_mu")}));
  facts.lock_events.push_back(lock_event(
      "callee", "lock", parameter(0), AbstractLockOperationKind::acquire));
  facts.memory_accesses.push_back(access("caller", "after", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("caller")});
  CHECK(observation(result, "caller", "after").state.must_contains(lock("actual_mu")));
}

TEST_CASE("locked and unlocked calls create distinct callee contexts") {
  auto facts = project({linear("root", {"plain", "lock", "locked"}),
                        linear("callee", {"write"})});
  facts.call_sites = {call("root", "plain", "callee"),
                      call("root", "locked", "callee")};
  facts.lock_events.push_back(lock_event(
      "root", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.memory_accesses.push_back(access("callee", "write", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("root")});
  std::size_t locked = 0, unlocked = 0;
  for (const auto& item : result.observations) if (item.function_id == "callee") {
    item.state.must_contains(lock("mu")) ? ++locked : ++unlocked;
  }
  CHECK(locked == 1); CHECK(unlocked == 1);
}

TEST_CASE("lock state propagates through f g h") {
  auto facts = project({linear("f", {"lock", "g"}), linear("g", {"h"}),
                        linear("h", {"write"})});
  facts.lock_events.push_back(lock_event(
      "f", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.call_sites = {call("f", "g", "g"), call("g", "h", "h")};
  facts.memory_accesses.push_back(access("h", "write", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("f")});
  CHECK(observation(result, "h", "write").state.must_contains(lock("mu")));
}

TEST_CASE("formal parameter and receiver objects are rebound at call sites") {
  auto facts = project({linear("root", {"a", "b", "method"}),
                        linear("foo", {"write"}), linear("method", {"write"})});
  facts.call_sites = {call("root", "a", "foo", {concrete("a")}),
                      call("root", "b", "foo", {concrete("b")}),
                      call("root", "method", "method", {}, concrete("node"))};
  facts.memory_accesses = {access("foo", "write", parameter(0, "counter")),
                           access("method", "write", receiver("counter"))};
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("root")});
  CHECK(observation(result, "foo", "write", "a.counter").object.display_name() == "a.counter");
  CHECK(observation(result, "foo", "write", "b.counter").object.display_name() == "b.counter");
  CHECK(observation(result, "method", "write", "node.counter").object.display_name() == "node.counter");
}

TEST_CASE("recursive and mutually recursive SCCs terminate and reach accesses") {
  auto facts = project({linear("self", {"call", "write"}),
                        linear("left", {"right", "write"}),
                        linear("right", {"left", "write"})});
  facts.call_sites = {call("self", "call", "self"),
                      call("left", "right", "right"),
                      call("right", "left", "left")};
  facts.memory_accesses = {access("self", "write", concrete("s")),
                           access("left", "write", concrete("l")),
                           access("right", "write", concrete("r"))};
  const auto result = InterproceduralLocksetAnalysis{}.analyze(
      facts, {root("self"), root("left")});
  CHECK(observation(result, "self", "write").function_id == "self");
  CHECK(observation(result, "left", "write").function_id == "left");
  CHECK(observation(result, "right", "write").function_id == "right");
}

TEST_CASE("mutually recursive summaries iterate exit effects to stability") {
  auto facts = project({linear("left", {"right", "write"}),
                        linear("right", {"left", "lock"})});
  facts.call_sites = {call("left", "right", "right"),
                      call("right", "left", "left")};
  facts.lock_events.push_back(lock_event(
      "right", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.memory_accesses.push_back(access("left", "write", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("left")});
  CHECK(observation(result, "left", "write").state.must_contains(lock("mu")));
}

TEST_CASE("context cap conservatively merges entry states") {
  auto facts = project({linear("callee", {"write"})});
  facts.memory_accesses.push_back(access("callee", "write", concrete("data")));
  LockState a, b; a.acquire(lock("a")); b.acquire(lock("b"));
  InterproceduralLocksetAnalysis analysis({1});
  const auto result = analysis.analyze(facts, {root("callee", a), root("callee", b)});
  CHECK(result.observations.size() == 1);
  if (result.observations.empty()) return;
  CHECK(result.observations[0].state.may_contains(lock("a")));
  CHECK(result.observations[0].state.may_contains(lock("b")));
  CHECK(!result.observations[0].state.must_contains(lock("a")));
  CHECK(result.observations[0].state.precision_degraded());
}

TEST_CASE("context cap result is independent of context discovery order") {
  CppControlFlowFact root_cfg{
      "root", {"root:plain", "root:a", "root:b"},
      {{"root:entry", "root:plain"}, {"root:entry", "root:a"},
       {"root:entry", "root:b"}, {"root:plain", "root:exit"},
       {"root:a", "root:exit"}, {"root:b", "root:exit"}},
      "root:entry", "root:exit"};
  auto facts = project({root_cfg, linear("callee", {"write"})});
  facts.call_sites = {call("root", "plain", "callee"),
                      call("root", "a", "callee"),
                      call("root", "b", "callee")};
  facts.lock_events = {
      lock_event("root", "a", concrete("a"), AbstractLockOperationKind::acquire),
      lock_event("root", "b", concrete("b"), AbstractLockOperationKind::acquire)};
  facts.memory_accesses.push_back(access("callee", "write", concrete("data")));
  InterproceduralLocksetAnalysis analysis({2});
  const auto forward = analysis.analyze(facts, {root("root")});
  std::reverse(facts.control_flows[0].edges.begin(), facts.control_flows[0].edges.end());
  std::reverse(facts.call_sites.begin(), facts.call_sites.end());
  std::reverse(facts.lock_events.begin(), facts.lock_events.end());
  const auto reverse = analysis.analyze(facts, {root("root")});
  CHECK(forward.canonical_key() == reverse.canonical_key());
}

TEST_CASE("direct callees without a CFG do not create analysis contexts") {
  auto facts = project({linear("root", {"lock", "external", "after"})});
  facts.lock_events.push_back(lock_event(
      "root", "lock", concrete("mu"), AbstractLockOperationKind::acquire));
  facts.call_sites.push_back(call("root", "external", "external_declaration"));
  facts.memory_accesses.push_back(access("root", "after", concrete("data")));
  const auto result = InterproceduralLocksetAnalysis{}.analyze(facts, {root("root")});
  CHECK(std::none_of(result.summaries.begin(), result.summaries.end(),
                     [](const auto& item) {
                       return item.function_id == "external_declaration";
                     }));
}

TEST_CASE("same-point calls use a deterministic full call identity") {
  auto facts = project({linear("root", {"calls", "after"}),
                        linear("foo", {"lock"})});
  facts.call_sites = {call("root", "calls", "foo", {concrete("a")}),
                      call("root", "calls", "foo", {concrete("b")})};
  facts.lock_events.push_back(lock_event(
      "foo", "lock", parameter(0), AbstractLockOperationKind::acquire));
  facts.memory_accesses.push_back(access("root", "after", concrete("data")));
  const auto forward = InterproceduralLocksetAnalysis{}.analyze(facts, {root("root")});
  std::reverse(facts.call_sites.begin(), facts.call_sites.end());
  const auto reverse = InterproceduralLocksetAnalysis{}.analyze(facts, {root("root")});
  CHECK(forward.canonical_key() == reverse.canonical_key());
  CHECK(observation(forward, "root", "after").state.must_contains(lock("a")));
  CHECK(observation(forward, "root", "after").state.must_contains(lock("b")));
}

TEST_CASE("distinct accesses at one point retain kind and location deterministically") {
  auto facts = project({linear("f", {"access"})});
  auto read = access("f", "access", concrete("data"));
  read.kind = CppAccessKind::read;
  read.location = {"source.cpp", 10, 3};
  auto write = read;
  write.kind = CppAccessKind::write;
  write.location = {"source.cpp", 10, 9};
  facts.memory_accesses = {read, write};
  const auto forward = InterproceduralLocksetAnalysis{}.analyze(facts, {root("f")});
  std::reverse(facts.memory_accesses.begin(), facts.memory_accesses.end());
  const auto reverse = InterproceduralLocksetAnalysis{}.analyze(facts, {root("f")});
  CHECK(forward.observations.size() == 2);
  CHECK(forward.canonical_key() == reverse.canonical_key());
  if (forward.observations.size() != 2) return;
  CHECK(forward.observations[0].kind != forward.observations[1].kind);
  CHECK(forward.observations[0].location.column !=
        forward.observations[1].location.column);
}

TEST_CASE("analysis is independent of fact and root traversal order") {
  auto facts = project({linear("z", {"call"}), linear("a", {"write"})});
  facts.call_sites.push_back(call("z", "call", "a"));
  facts.memory_accesses.push_back(access("a", "write", concrete("data")));
  const auto forward = InterproceduralLocksetAnalysis{}.analyze(
      facts, {root("z"), root("a")});
  std::reverse(facts.control_flows.begin(), facts.control_flows.end());
  std::reverse(facts.call_sites.begin(), facts.call_sites.end());
  const auto reverse = InterproceduralLocksetAnalysis{}.analyze(
      facts, {root("a"), root("z")});
  CHECK(forward.canonical_key() == reverse.canonical_key());
}
