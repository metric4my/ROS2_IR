# Project-Wide C++ Lockset Analysis Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add deterministic project-wide, program-point-sensitive and context-sensitive C++ lockset analysis that writes `analysis.lockset.json` without changing the existing ROS2 `ProjectModel` or main JSON exporter.

**Architecture:** Extend the existing two-pass Clang transaction with serializable generic C++ facts, a version-isolated `ClangDataflowAdapter`, configurable lock semantics, and SCC-scheduled parameterized summaries. Sidecar values remain in `ros2sa_core`; AST/CFG collection and version adapters remain in `ros2sa_clang`.

**Tech Stack:** C++17, CMake 3.16+, LLVM/Clang 14+, LibTooling, Clang AST/CFG/FlowSensitive Dataflow, LLVM SCC utilities, CTest, Python integration assertions.

---

## Locked file structure

Create focused units:

- `lockset_model`: sidecar values and invariants.
- `abstract_object`: declaration IDs, base objects, relative paths, call-site substitution.
- `lock_state`: may/must lattice, recursive counts, unique-lock owners.
- `lock_semantic_model`: resolved standard-library API to abstract lock operations.
- `clang_dataflow_adapter`: the only LLVM-version-specific FlowSensitive/CFG boundary.
- `cpp_fact_collector`: serializable AST/CFG facts; no AST pointer survives a TU.
- `interprocedural_lockset`: root policy, contexts, object rebinding, SCC fixed points.
- `lockset_json_exporter`: exactly three top-level arrays.

Do not modify `include/ros2sa/model.hpp`, `include/ros2sa/json_exporter.hpp`, or `src/json_exporter.cpp`.

## Task 1: Sidecar model and exporter

**Files:**
- Create: `include/ros2sa/lockset_model.hpp`
- Create: `include/ros2sa/lockset_json_exporter.hpp`
- Create: `src/lockset_json_exporter.cpp`
- Create: `tests/core/lockset_json_exporter_test.cpp`
- Modify: `CMakeLists.txt`
- Modify: `tests/CMakeLists.txt`

- [ ] Write a failing test constructing one function, one access with two observations, one lock, and one callback binding. Assert exact root order `functions`, `locks`, `callback_bindings`; sorted IDs; valid references; unique IDs; and must-set subset of may-set.
- [ ] Run `cmake -S . -B build -DROS2SA_BUILD_CLANG=OFF -DROS2SA_BUILD_TESTS=ON && cmake --build build && ctest --test-dir build -R ros2sa_core_tests --output-on-failure`. Expect compilation failure because the model is absent.
- [ ] Implement `LockRecord`, `ObjectRecord`, `AccessObservation`, `MemoryAccessRecord`, `FunctionRecord`, `CallbackBinding`, `LocksetSidecar`, validation, sorting, and deterministic serialization. Keep objects nested so the root has exactly three arrays.
- [ ] Re-run the focused/core tests; expect PASS and unchanged existing main-exporter golden output.
- [ ] Commit: `git commit -m "feat: define compact lockset sidecar model"`.

## Task 2: Abstract object paths and call bindings

**Files:**
- Create: `include/ros2sa/abstract_object.hpp`
- Create: `src/abstract_object.cpp`
- Create: `tests/core/abstract_object_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing tests proving `a.counter_` and `b.counter_` differ despite one field USR; cover `this->x`, `param0->x`, nested paths, formal-to-actual substitution, unresolved bases, may-alias bases, and deterministic keys.
- [ ] Run core tests; expect missing abstract-object types.
- [ ] Implement `DeclarationIdentity`, `BaseObjectIdentity`, `RelativeObjectPath`, `AbstractObjectIdentity`, `ObjectBindingEnvironment`, and `bind`. Stable keys include base kind/key, field declaration path, resolution, and alias class. Never resolve from display spelling.
- [ ] Re-run core tests; expect PASS.
- [ ] Commit: `git commit -m "feat: model call-bound abstract objects"`.

## Task 3: Finite lock-state lattice

**Files:**
- Create: `include/ros2sa/lock_state.hpp`
- Create: `src/lock_state.cpp`
- Create: `tests/core/lock_state_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing tests for may union/must intersection, must-subset invariant, recursive depths `0/1/2+`, saturated acquire, conservative release from `2+`, unique-lock owner joins, ownership transfer, and canonicalization.
- [ ] Run core tests; expect missing lock-state types.
- [ ] Implement ordered full `LockIdentity` maps, finite recursive may/must count bounds, and `UniqueLockOwnerState {mutex, may_own, must_own, precision}`.
- [ ] Re-run core tests; expect PASS.
- [ ] Commit: `git commit -m "feat: add finite lock-state lattice"`.

## Task 4: Lock semantic model

**Files:**
- Create: `include/ros2sa/lock_semantic_model.hpp`
- Create: `src/lock_semantic_model.cpp`
- Create: `tests/core/lock_semantic_model_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing resolved-declaration/type tests for mutex/recursive-mutex lock/unlock, lock-guard normal/adopt, multi-lock scoped-lock, and unique-lock normal/defer/adopt/try/lock/unlock/move/release/destructor. Assert an unrelated method spelled `lock` does not match.
- [ ] Run core tests; expect missing semantic model.
- [ ] Implement `classify(ResolvedOperation)` returning only `Acquire`, `Release`, `TryAcquire`, `ScopedAcquire`, `ScopedRelease`, `TransferOwnership`, `AbandonOwnership`, or `UnknownLockEffect`. Match canonical owners/callees/overloads/tag types.
- [ ] Re-run core tests; expect PASS.
- [ ] Commit: `git commit -m "feat: model standard C++ lock operations"`.

## Task 5: ClangDataflowAdapter and CFG contract

**Files:**
- Create: `include/ros2sa/clang_dataflow_adapter.hpp`
- Create: `src/clang_dataflow_adapter.cpp`
- Create: `tests/clang/clang_dataflow_adapter_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing Clang-backed tests for nested RAII, early return, temporary destructor, initializer, and throw. Assert `AddImplicitDtors`, `AddTemporaryDtors`, and `AddInitializers` are enabled and EH capability is explicit.
- [ ] Configure/build with `cmake -S . -B build-clang -DROS2SA_BUILD_CLANG=ON -DROS2SA_BUILD_TESTS=ON`; run `ctest --test-dir build-clang -R clang_dataflow_adapter --output-on-failure`; expect missing adapter.
- [ ] Implement project-owned `FunctionControlFlow`, `ProgramPoint`, `TransferCallback`, and `ProgramPointStates`. Confine FlowSensitive headers/version checks to the implementation. Add CMake feature checks and the narrow public-CFG fallback behind the same interface.
- [ ] Rebuild and rerun; expect destructor/option tests PASS.
- [ ] Commit: `git commit -m "feat: isolate Clang lockset dataflow APIs"`.

## Task 6: Project-wide C++ fact collector

**Files:**
- Create: `include/ros2sa/cpp_fact_collector.hpp`
- Create: `src/cpp_fact_collector.cpp`
- Create: `tests/clang/cpp_fact_collector_test.cpp`
- Modify: `include/ros2sa/clang_semantic_service.hpp`, `src/clang_semantic_service.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing AST tests for canonical function USRs/definitions, direct calls, header binding, receiver/parameter/local/global/allocation/unresolved bases, field paths, READ/WRITE/READ_WRITE, RAII events, unique-lock ownership events, address-taken functions, and locations. Assert fact types contain no AST pointers.
- [ ] Run `ctest --test-dir build-clang -R cpp_fact_collector --output-on-failure`; expect missing collector.
- [ ] Implement collection using canonical declarations, USR generation, expression value categories, implicit casts, assignments, unary increments, member expressions, construction/temporary/destructor CFG elements, and resolved callees. Emit relative object paths inside functions and actual-object facts at calls.
- [ ] Extend `CppProjectFacts` with serializable functions, calls, accesses, lock events, CFG references, and entry facts; deduplicate full keys across TUs.
- [ ] Rebuild and run collector plus core tests; expect PASS.
- [ ] Commit: `git commit -m "feat: collect project-wide C++ lockset facts"`.

## Task 7: Intraprocedural program-point transfer

**Files:**
- Create: `include/ros2sa/lockset_analysis.hpp`
- Create: `src/lockset_analysis.cpp`
- Create: `tests/core/intraprocedural_lockset_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing synthetic-CFG tests for explicit lock/unlock, RAII acquire/destruct, branches, may/must merge, access-before-event state, scoped-lock multi-lock, recursive counts, unique-lock full supported subset, early/nested exits, and unknown-effect degradation.
- [ ] Run core tests; expect missing analysis.
- [ ] Implement monotone transfer using `LockSemanticModel` and `LockState`; record each access's state immediately before the access. Production scheduling goes through `ClangDataflowAdapter`.
- [ ] Run core and adapter tests; expect PASS.
- [ ] Commit: `git commit -m "feat: analyze program-point locksets"`.

## Task 8: Context-sensitive summaries and SCC fixed points

**Files:**
- Create: `include/ros2sa/interprocedural_lockset.hpp`
- Create: `src/interprocedural_lockset.cpp`
- Create: `tests/core/interprocedural_lockset_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing tests for caller-held lock to callee access, callee-local lock, locked/unlocked calls to one callee, `f->g->h`, `foo(a)` versus `foo(b)`, receiver/parameter rebinding, exit effects, recursion, mutual recursion, context cap, and traversal-order independence.
- [ ] Run core tests; expect missing interprocedural engine.
- [ ] Implement cache keys as full function ID + canonical entry `LockState` + canonical formal-to-actual bindings. Instantiate relative objects at calls and rebind callee exit effects.
- [ ] Build the resolved call graph, sort full identities, compute SCCs, iterate summaries to stability, and conservatively merge contexts at the configured cap.
- [ ] Run focused/core tests; expect PASS and deterministic results under reversed input order.
- [ ] Commit: `git commit -m "feat: propagate locksets across project calls"`.

## Task 9: Root policy and unresolved calls

**Files:**
- Create: `include/ros2sa/analysis_policy.hpp`
- Create: `src/analysis_policy.cpp`
- Create: `tests/core/analysis_policy_test.cpp`
- Modify: `include/ros2sa/interprocedural_lockset.hpp`, `src/interprocedural_lockset.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing root tests: main/callback/thread/configured external get configured roots; resolved callees get only caller contexts; no-caller analyzable functions get degraded `external_unknown`; address-taken functions are not assumed unreachable; ordinary callees get no artificial empty context.
- [ ] Write failing mode tests: practical preserves known locks and degrades precision; conservative weakens must, retains conservative may, adds unknown effect, and never invents a target.
- [ ] Run core tests; expect policy behavior missing.
- [ ] Implement `RootPolicy`, `RootKind`, and `UnresolvedCallMode`; make practical the default.
- [ ] Re-run tests; expect PASS.
- [ ] Commit: `git commit -m "feat: define lockset roots and unresolved calls"`.

## Task 10: Callback bindings

**Files:**
- Create: `include/ros2sa/callback_binding.hpp`
- Create: `src/callback_binding.cpp`
- Create: `tests/core/callback_binding_test.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] Write failing tests asserting callback IDs are reused verbatim, function IDs come from canonical identities, existing callable aliases bind correctly, unresolved callback functions produce no guessed binding, and ordinary functions remain without callback bindings.
- [ ] Run core tests; expect missing component.
- [ ] Implement a pure join between completed `ProjectModel.callbacks[].function` and the canonical function/public-ID map. Do not inspect source or re-recognize callbacks.
- [ ] Re-run tests; expect PASS.
- [ ] Commit: `git commit -m "feat: bind ROS2 callbacks to C++ functions"`.

## Task 11: Project transaction and atomic publication

**Files:**
- Modify: `include/ros2sa/project_driver.hpp`, `src/project_driver.cpp`, `src/main.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`
- Create: `tests/core/project_analysis_result_test.cpp`

- [ ] Write failing tests for `ProjectAnalysisResult {ProjectModel project; LocksetSidecar locksets;}`, deriving `analysis.lockset.json`, invalid sidecar rejection, temporary cleanup, and byte-identical existing main JSON.
- [ ] Run tests; expect result API missing.
- [ ] Orchestrate one project-wide fact collection, ROS2 aggregation, lockset analysis, and callback binding. Add `--unresolved-calls practical|conservative`.
- [ ] Write both temporary files, validate, then atomically publish. Never publish a partial sidecar. Do not edit the protected main-model/exporter files.
- [ ] Run all tests and `git diff --exit-code HEAD -- include/ros2sa/model.hpp include/ros2sa/json_exporter.hpp src/json_exporter.cpp`; expect PASS/no diff.
- [ ] Commit: `git commit -m "feat: publish project lockset sidecar"`.

## Task 12: Integration semantic matrix

**Files:**
- Create: `tests/fixtures/lockset_project/**`
- Create: `tests/fixtures/lockset_recursion/**`
- Create: `tests/integration/assert_lockset_shape.py`
- Modify: `tests/integration/run_fixture.cmake`, `tests/CMakeLists.txt`

- [ ] Add failing multi-TU fixtures covering header/source binding, caller/callee locking, locked/unlocked contexts, multi-level calls, ordinary worker functions, distinct actual objects, branch merge, multiple mutexes, scoped-lock, unique-lock states, RAII exits, explicit lock/unlock, callback binding, unresolved calls, recursion, and mutual recursion.
- [ ] Configure with `cmake -S . -B build-integration -DROS2SA_BUILD_CLANG=ON -DROS2SA_BUILD_TESTS=ON -DROS2SA_BUILD_INTEGRATION_TESTS=ON`; build and run `ctest --test-dir build-integration -R "lockset_project|lockset_recursion" --output-on-failure`; expect RED before final wiring.
- [ ] Complete only general collector/adapter/analysis wiring exposed by fixtures; prohibit source-name or fixture-name special cases.
- [ ] Run all CTest tests and repeat the two fixtures three times. Reverse compilation-database command order and byte-compare sidecars; expect identical bytes.
- [ ] Commit: `git commit -m "test: verify project-wide lockset semantics"`.

## Task 13: Documentation and protected-project audit

**Files:**
- Modify: `README.md`
- Create: `docs/lockset-sidecar.md`
- Create: `tests/integration/verify_raceir_protection.ps1`
- Modify: `tests/CMakeLists.txt`

- [ ] Add a read-only audit comparing the exact protected RaceIR Git status and sorted-path/content fingerprint recorded before implementation.
- [ ] Document the CLI, exact three sidecar arrays, observation contexts, object resolution, recursive depth, unique-lock ownership, root policy, practical/conservative modes, and absence of race detection.
- [ ] Run full core/Clang/integration/determinism tests, `git diff --check`, and protected-file no-diff checks.
- [ ] Verify the RaceIR fingerprint remains `02003d7e5c47d16bfddcbdd829c5c220c1f1692722598051bdbfb936767c3c0d` with 149 non-`.git` files and unchanged status.
- [ ] Commit: `git commit -m "docs: document lockset sidecar analysis"`.

## Final gates

- [ ] Map every design requirement to Tasks 1-13.
- [ ] Confirm sidecar root is exactly `functions`, `locks`, `callback_bindings`.
- [ ] Confirm the existing `ProjectModel` and main exporter files have no diff.
- [ ] Confirm no deleted RaceIR code was restored, copied, imported, or linked.
- [ ] Run complete core, Clang, integration, determinism, recursion, and protection suites.
- [ ] Request independent specification and quality reviews; fix every Critical/Important finding.
