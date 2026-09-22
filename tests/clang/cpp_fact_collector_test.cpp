#include "test.hpp"
#include "ros2sa/cpp_fact_collector.hpp"

#include <clang/Tooling/Tooling.h>
#include <clang/Tooling/CompilationDatabase.h>

#include <memory>
#include <type_traits>
#include <filesystem>
#include <set>

using namespace ros2sa;

namespace {
CppProjectFacts collect(const char* code, GlobalSymbolIndex& symbols) {
  auto ast = clang::tooling::buildASTFromCodeWithArgs(code, {"-std=c++17"}, "test.cpp");
  CHECK(ast != nullptr);
  CppProjectFacts facts;
  CppFactCollector{}.collect(ast->getASTContext(), symbols, facts);
  return facts;
}

const CppFunctionFact* named(const CppProjectFacts& facts, const char* name) {
  for (const auto& function : facts.functions)
    if (function.qualified_name == name) return &function;
  return nullptr;
}
}

static_assert(!std::is_pointer_v<decltype(CppFunctionFact::usr)>);
static_assert(!std::is_pointer_v<decltype(CppMemoryAccessFact::object)>);
static_assert(!std::is_pointer_v<decltype(CppLockEventFact::object)>);

TEST_CASE("C++ collector records canonical definitions and direct calls") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("void callee(int &v) { ++v; } "
                             "void caller() { int a = 0; callee(a); }", symbols);
  const auto* callee = named(facts, "callee");
  const auto* caller = named(facts, "caller");
  CHECK(callee != nullptr);
  CHECK(caller != nullptr);
  CHECK(callee->is_definition);
  CHECK(caller->is_definition);
  CHECK(!callee->usr.empty());
  CHECK(symbols.find(callee->usr) != nullptr);
  bool found = false;
  for (const auto& call : facts.call_sites)
    if (call.caller_usr == caller->usr && call.callee_usr == callee->usr) {
      found = true;
      CHECK(!call.location.file.empty());
      CHECK_EQ(call.arguments.size(), 1u);
    }
  CHECK(found);
  for (const auto& address : facts.address_taken)
    CHECK(address.target_usr != callee->usr);
}

TEST_CASE("C++ collector preserves formal parameter fields until call binding") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("struct Node { int counter_; }; "
                             "void foo(Node &n) { n.counter_++; } "
                             "void bar() { Node a, b; foo(a); foo(b); }", symbols);
  const auto* foo = named(facts, "foo");
  const auto* bar = named(facts, "bar");
  CHECK(foo != nullptr);
  CHECK(bar != nullptr);
  bool formal_access = false;
  for (const auto& access : facts.memory_accesses)
    if (access.function_usr == foo->usr && !access.object.fields.empty()) {
      formal_access = true;
      CHECK_EQ(access.object.base.kind, FormalBaseKind::parameter);
      CHECK_EQ(access.object.base.parameter_index, 0u);
      CHECK_EQ(access.kind, CppAccessKind::read_write);
      CHECK(!access.object.fields[0].declaration_usr.empty());
    }
  CHECK(formal_access);
  std::vector<std::string> actual_bases;
  for (const auto& call : facts.call_sites)
    if (call.caller_usr == bar->usr && call.callee_usr == foo->usr) {
      CHECK_EQ(call.arguments.size(), 1u);
      CHECK_EQ(call.arguments[0].base.kind, FormalBaseKind::concrete);
      actual_bases.push_back(call.arguments[0].base.concrete_base.symbol_id);
    }
  CHECK_EQ(actual_bases.size(), 2u);
  CHECK(actual_bases[0] != actual_bases[1]);
}

TEST_CASE("C++ collector distinguishes this global local allocation and unresolved bases") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("struct Node; Node* make(); int global; "
                             "struct Node { int x; void hit() { x++; global++; "
                             "Node local; local.x++; (new Node)->x++; make()->x++; } };", symbols);
  const auto* hit = named(facts, "Node::hit");
  CHECK(hit != nullptr);
  bool has_this = false, has_global = false, has_local = false;
  bool has_allocation = false, has_unresolved = false;
  for (const auto& access : facts.memory_accesses) {
    if (access.function_usr != hit->usr) continue;
    CHECK(!access.location.file.empty());
    if (access.object.base.kind == FormalBaseKind::this_object) has_this = true;
    if (access.object.base.kind == FormalBaseKind::concrete) {
      if (access.object.base.concrete_base.kind == BaseObjectKind::global_static) has_global = true;
      if (access.object.base.concrete_base.kind == BaseObjectKind::instance) has_local = true;
      if (access.object.base.concrete_base.kind == BaseObjectKind::allocation_site) has_allocation = true;
      if (access.object.base.concrete_base.kind == BaseObjectKind::unresolved) has_unresolved = true;
    }
  }
  CHECK(has_this);
  CHECK(has_global);
  CHECK(has_local);
  CHECK(has_allocation);
  CHECK(has_unresolved);
}

TEST_CASE("C++ collector records lock events and address-taken functions") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "int shared; std::mutex mu; void callback() { ++shared; } "
                             "void register_cb(void(*)()); void setup() { "
                             "mu.lock(); { std::lock_guard<std::mutex> guard(mu); ++shared; } "
                             "mu.unlock(); register_cb(&callback); }", symbols);
  const auto* setup = named(facts, "setup");
  const auto* callback = named(facts, "callback");
  CHECK(setup != nullptr);
  CHECK(callback != nullptr);
  bool acquire = false, release = false, scoped = false, address_taken = false;
  for (const auto& event : facts.lock_events)
    if (event.function_usr == setup->usr) {
      CHECK(!event.location.file.empty());
      if (event.operation.kind == AbstractLockOperationKind::acquire) acquire = true;
      if (event.operation.kind == AbstractLockOperationKind::release) release = true;
      if (event.operation.kind == AbstractLockOperationKind::scoped_acquire) scoped = true;
    }
  for (const auto& address : facts.address_taken)
    if (address.function_usr == setup->usr && address.target_usr == callback->usr) address_taken = true;
  CHECK(acquire);
  CHECK(release);
  CHECK(scoped);
  CHECK(address_taken);
}

TEST_CASE("C++ collector classifies Clang assignment and read sites") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("int shared; void f() { shared = 2; int copy = shared; "
                             "shared += copy; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  bool write = false, read = false, read_write = false;
  for (const auto& access : facts.memory_accesses)
    if (access.function_usr == f->usr &&
        access.object.base.kind == FormalBaseKind::concrete &&
        access.object.base.concrete_base.kind == BaseObjectKind::global_static) {
      if (access.kind == CppAccessKind::write) write = true;
      if (access.kind == CppAccessKind::read) read = true;
      if (access.kind == CppAccessKind::read_write) read_write = true;
      CHECK(!access.program_point_key.empty());
    }
  CHECK(write);
  CHECK(read);
  CHECK(read_write);
}

TEST_CASE("project collection binds header declarations and deduplicates across TUs") {
  const auto fixture = std::filesystem::path(ROS2SA_SOURCE_ROOT) /
                       "tests/fixtures/cpp_fact_collector";
  clang::tooling::FixedCompilationDatabase database(fixture.string(),
      {"-std=c++17", "-I" + fixture.string()});
  GlobalSymbolIndex symbols;
  CppProjectFacts facts;
  const auto result = ClangSemanticService{}.collect(database,
      {(fixture / "update.cpp").string(), (fixture / "entry.cpp").string()},
      fixture.string(), symbols, facts);
  CHECK_EQ(result, 0);
  const auto* update = named(facts, "update");
  const auto* entry = named(facts, "entry");
  CHECK(update != nullptr);
  CHECK(entry != nullptr);
  CHECK(symbols.find(update->usr) != nullptr);
  unsigned definitions = 0;
  unsigned declarations = 0;
  for (const auto& function : facts.functions)
    if (function.usr == update->usr) {
      if (function.is_definition) ++definitions;
      else ++declarations;
    }
  CHECK_EQ(definitions, 1u);
  CHECK_EQ(declarations, 1u);
  unsigned bound_calls = 0;
  std::vector<std::string> bases;
  for (const auto& call : facts.call_sites)
    if (call.caller_usr == entry->usr && call.callee_usr == update->usr) {
      ++bound_calls;
      bases.push_back(call.arguments.at(0).base.concrete_base.symbol_id);
    }
  CHECK_EQ(bound_calls, 2u);
  CHECK(bases[0] != bases[1]);
}

TEST_CASE("C++ collector binds RAII release and unique-lock owner to mutex") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "void f() { std::mutex mu; "
                             "{ std::lock_guard<std::mutex> guard(mu); } "
                             "{ std::unique_lock<std::mutex> owner(mu, std::defer_lock); "
                             "owner.lock(); owner.unlock(); } "
                             "{ std::scoped_lock guard2(mu); } }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  bool guard_release = false, deferred = false, owner_lock = false;
  bool owner_unlock = false, scoped_acquire = false;
  std::string mutex_id;
  for (const auto& event : facts.lock_events) {
    if (event.function_usr != f->usr) continue;
    if (event.object.base.kind != FormalBaseKind::concrete) continue;
    const auto& base = event.object.base.concrete_base;
    if (base.display_name != "mu") continue;
    if (mutex_id.empty()) mutex_id = base.symbol_id;
    CHECK_EQ(base.symbol_id, mutex_id);
    if (event.operation.kind == AbstractLockOperationKind::scoped_release &&
        !event.owner_id.empty()) guard_release = true;
    if (event.operation.kind == AbstractLockOperationKind::deferred_owner) deferred = true;
    if (event.operation.kind == AbstractLockOperationKind::acquire &&
        !event.owner_id.empty()) owner_lock = true;
    if (event.operation.kind == AbstractLockOperationKind::release &&
        !event.owner_id.empty()) owner_unlock = true;
    if (event.operation.kind == AbstractLockOperationKind::scoped_acquire) scoped_acquire = true;
  }
  CHECK(!mutex_id.empty());
  CHECK(guard_release);
  CHECK(deferred);
  CHECK(owner_lock);
  CHECK(owner_unlock);
  CHECK(scoped_acquire);
}

TEST_CASE("C++ collector serializes CFG topology for later transfer") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("int x; void f(bool b) { if (b) ++x; else --x; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  const CppControlFlowFact* cfg = nullptr;
  for (const auto& candidate : facts.control_flows)
    if (candidate.function_usr == f->usr) cfg = &candidate;
  CHECK(cfg != nullptr);
  CHECK(!cfg->entry_key.empty());
  CHECK(!cfg->exit_key.empty());
  CHECK(!cfg->program_points.empty());
  CHECK(cfg->edges.size() > cfg->program_points.size());
}

TEST_CASE("C++ collector retains every scoped-lock mutex and temporary release") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "void f() { std::mutex a, b; "
                             "{ std::scoped_lock both(a, b); } "
                             "std::lock_guard<std::mutex>{a}; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  std::set<std::string> scoped_mutexes;
  bool temporary_release = false;
  for (const auto& event : facts.lock_events) {
    if (event.function_usr != f->usr ||
        event.object.base.kind != FormalBaseKind::concrete) continue;
    if (event.operation.kind == AbstractLockOperationKind::scoped_acquire)
      scoped_mutexes.insert(event.object.base.concrete_base.symbol_id);
    if (event.operation.kind == AbstractLockOperationKind::scoped_release &&
        event.owner_id.find("temporary@") == 0) temporary_release = true;
  }
  CHECK_EQ(scoped_mutexes.size(), 2u);
  CHECK(temporary_release);
}

TEST_CASE("unresolved object occurrences retain distinct may-alias identities") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("struct Node { int x; }; Node* make(); "
                             "void f() { make()->x++; make()->x++; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  std::set<std::string> bases;
  for (const auto& access : facts.memory_accesses)
    if (access.function_usr == f->usr &&
        access.object.base.kind == FormalBaseKind::concrete &&
        access.object.base.concrete_base.kind == BaseObjectKind::unresolved) {
      CHECK_EQ(access.object.base.concrete_base.resolution, ObjectResolution::may_alias);
      bases.insert(access.object.base.concrete_base.symbol_id);
    }
  CHECK_EQ(bases.size(), 2u);
}

TEST_CASE("C++ collector transfers unique-lock ownership through move and release") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n#include <utility>\n"
                             "void f() { std::mutex mu; std::unique_lock<std::mutex> a(mu); "
                             "std::unique_lock<std::mutex> b(std::move(a)); "
                             "std::unique_lock<std::mutex> c; c = std::move(b); c.release(); }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  unsigned transfers = 0;
  unsigned assignments = 0;
  bool abandon = false;
  std::string mutex_id;
  for (const auto& event : facts.lock_events) {
    if (event.function_usr != f->usr ||
        event.object.base.kind != FormalBaseKind::concrete ||
        event.object.base.concrete_base.display_name != "mu") continue;
    if (mutex_id.empty()) mutex_id = event.object.base.concrete_base.symbol_id;
    CHECK_EQ(event.object.base.concrete_base.symbol_id, mutex_id);
    if (event.operation.kind == AbstractLockOperationKind::transfer_ownership) {
      ++transfers;
      if (event.move_assignment) ++assignments;
      CHECK(!event.source_owner_id.empty());
      CHECK(!event.target_owner_id.empty());
      CHECK(event.source_owner_id != event.target_owner_id);
    }
    if (event.operation.kind == AbstractLockOperationKind::abandon_ownership) abandon = true;
  }
  CHECK_EQ(transfers, 2u);
  CHECK_EQ(assignments, 1u);
  CHECK(abandon);
}

TEST_CASE("unsupported timed unique-lock constructor emits unknown lock fact") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n#include <chrono>\n"
                             "void f() { std::timed_mutex mu; "
                             "std::unique_lock<std::timed_mutex> u(mu, std::chrono::milliseconds(1)); }",
                             symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  bool unknown = false;
  for (const auto& event : facts.lock_events)
    if (event.function_usr == f->usr &&
        event.operation.kind == AbstractLockOperationKind::unknown_effect &&
        event.object.base.kind == FormalBaseKind::concrete &&
        event.object.base.concrete_base.display_name == "mu") unknown = true;
  CHECK(unknown);
}

TEST_CASE("ordinary calls and non-mutating lock queries do not emit unknown locks") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "struct Plain { void call() {} }; "
                             "void f() { Plain p; p.call(); std::mutex mu; "
                             "std::unique_lock<std::mutex> u(mu); (void)u.owns_lock(); }",
                             symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  for (const auto& event : facts.lock_events)
    if (event.function_usr == f->usr)
      CHECK(event.operation.kind != AbstractLockOperationKind::unknown_effect);
}

TEST_CASE("C++ collector retains member RAII binding through destructor CFG") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "struct Holder { std::mutex mu; std::lock_guard<std::mutex> guard; "
                             "Holder() : guard(mu) {} ~Holder() {} };", symbols);
  const auto* destructor = named(facts, "Holder::~Holder");
  CHECK(destructor != nullptr);
  bool released = false;
  for (const auto& event : facts.lock_events)
    if (event.function_usr == destructor->usr &&
        event.operation.kind == AbstractLockOperationKind::scoped_release &&
        event.object.base.kind == FormalBaseKind::this_object &&
        !event.object.fields.empty() &&
        event.object.fields.back().qualified_name == "Holder::mu") released = true;
  CHECK(released);
}

TEST_CASE("unique-lock destructor follows moved owner bindings") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n#include <utility>\n"
                             "void f() { std::mutex mu; std::unique_lock<std::mutex> a(mu); "
                             "std::unique_lock<std::mutex> b(std::move(a)); "
                             "std::unique_lock<std::mutex> c; c = std::move(b); }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  std::set<std::string> release_owners;
  for (const auto& event : facts.lock_events)
    if (event.function_usr == f->usr &&
        event.operation.kind == AbstractLockOperationKind::scoped_release &&
        event.object.base.kind == FormalBaseKind::concrete &&
        event.object.base.concrete_base.display_name == "mu")
      release_owners.insert(event.owner_id);
  CHECK_EQ(release_owners.size(), 3u);
}

TEST_CASE("local pointer and reference aliases use Clang initializer semantics") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("struct Node { int x; }; Node* unknown(); "
                             "void f() { Node a; Node& r = a; Node* p = &a; "
                             "r.x++; p->x++; unknown()->x++; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  std::set<std::string> resolved;
  bool may_alias = false;
  for (const auto& access : facts.memory_accesses) {
    if (access.function_usr != f->usr || access.object.fields.empty()) continue;
    if (access.object.base.kind != FormalBaseKind::concrete) continue;
    const auto& base = access.object.base.concrete_base;
    if (base.kind == BaseObjectKind::instance) resolved.insert(base.symbol_id);
    if (base.kind == BaseObjectKind::unresolved &&
        base.resolution == ObjectResolution::may_alias) may_alias = true;
  }
  CHECK_EQ(resolved.size(), 1u);
  CHECK(may_alias);
}

TEST_CASE("constructors and implicit destructors are ordinary call-site facts") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("struct Worker { Worker(); ~Worker(); void touch(); }; "
                             "void f() { Worker w; Worker{}; }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  bool constructor = false, destructor = false, temporary_bound = false;
  for (const auto& call : facts.call_sites) {
    if (call.caller_usr != f->usr) continue;
    for (const auto& function : facts.functions) {
      if (function.usr != call.callee_usr) continue;
      if (function.qualified_name == "Worker::Worker") constructor = true;
      if (function.qualified_name == "Worker::~Worker") {
        destructor = true;
        if (call.receiver && call.receiver->base.kind == FormalBaseKind::concrete &&
            call.receiver->base.concrete_base.display_name.find("temporary@") == 0)
          temporary_bound = true;
      }
    }
  }
  CHECK(constructor);
  CHECK(destructor);
  CHECK(temporary_bound);
}

TEST_CASE("member RAII binding unions alternatives from every constructor") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "struct Holder { std::mutex a, b; std::lock_guard<std::mutex> guard; "
                             "Holder() : guard(a) {} Holder(int) : guard(b) {} ~Holder() {} };", symbols);
  const auto* destructor = named(facts, "Holder::~Holder");
  CHECK(destructor != nullptr);
  std::set<std::string> mutexes;
  bool alternatives_marked = true;
  for (const auto& event : facts.lock_events)
    if (event.function_usr == destructor->usr &&
        event.operation.kind == AbstractLockOperationKind::scoped_release &&
        event.object.base.kind == FormalBaseKind::this_object &&
        !event.object.fields.empty())
    {
      mutexes.insert(event.object.fields.back().declaration_usr);
      alternatives_marked = alternatives_marked && event.alternative_binding;
    }
  CHECK_EQ(mutexes.size(), 2u);
  CHECK(alternatives_marked);
}

TEST_CASE("recursive mutex identity survives RAII and unique-lock release facts") {
  GlobalSymbolIndex symbols;
  const auto facts = collect("#include <mutex>\n"
                             "void f() { std::recursive_mutex mu; "
                             "{ std::lock_guard<std::recursive_mutex> g(mu); } "
                             "{ std::unique_lock<std::recursive_mutex> u(mu); "
                             "u.unlock(); u.lock(); } }", symbols);
  const auto* f = named(facts, "f");
  CHECK(f != nullptr);
  unsigned releases = 0;
  for (const auto& event : facts.lock_events) {
    if (event.function_usr != f->usr ||
        event.object.base.kind != FormalBaseKind::concrete ||
        event.object.base.concrete_base.display_name != "mu") continue;
    if (event.operation.kind == AbstractLockOperationKind::release ||
        event.operation.kind == AbstractLockOperationKind::scoped_release) {
      ++releases;
      CHECK(event.recursive);
    }
  }
  CHECK(releases >= 3u);
}
