# ROS2 Semantic Analyzer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build an independent project-level ROS2 C++ static analyzer that uses Clang for C++ semantics and emits only five deterministic ROS2 entity arrays.

**Architecture:** A dependency-free core owns models, semantic configuration, stable identity, cross-TU indexing, aggregation, and JSON contracts. A Clang LibTooling layer performs two project passes and emits serializable facts; all output is produced once, after project-level resolution.

**Tech Stack:** C++17, CMake 3.16+, LLVM/Clang 14+ LibTooling, llvm::json, GoogleTest when available, and a dependency-free built-in test runner fallback.

---

### Task 1: Repository, build graph, and model contract

**Files:** Create `CMakeLists.txt`, `cmake/FindClangTooling.cmake`, `include/ros2sa/model.hpp`, `tests/core/model_test.cpp`, and `tests/CMakeLists.txt`.

- [ ] Write `model_test.cpp` first, constructing all five entity records and asserting optional unresolved references and vector relationships.
- [ ] Compile the test directly when a compiler exists; otherwise record the expected RED result that no model header/build target exists.
- [ ] Add focused value types: `SourceLocation`, `Node`, `Callback`, `CallbackGroup`, `Executor`, `Spin`, and `ProjectModel` with `std::optional<std::string>` references.
- [ ] Add CMake targets `ros2sa_core`, `ros2sa_clang`, `ros2_semantic_analyzer`, `ros2sa_core_tests`, and opt-in integration tests.
- [ ] Run the core test and commit `build: establish project model and targets`.

### Task 2: Stable identity and global symbol index

**Files:** Create `include/ros2sa/stable_id.hpp`, `src/stable_id.cpp`, `include/ros2sa/global_symbol_index.hpp`, `src/global_symbol_index.cpp`, and `tests/core/identity_index_test.cpp`.

- [ ] Write failing tests proving identical semantic keys have identical IDs, different kinds do not collide, repeated header declarations merge, and a definition supersedes declaration-only location data.
- [ ] Implement deterministic FNV-1a IDs and `SymbolRecord { usr, qualified_name, canonical_type, declaration, definition }`.
- [ ] Implement `GlobalSymbolIndex::observe`, `find`, and stable ordered `symbols` keyed exclusively by USR.
- [ ] Run the focused tests and all core tests; commit `feat: add stable identity and cross-TU symbol index`.

### Task 3: Semantic catalog and compilation database discovery

**Files:** Create `config/ros2_semantics.json`, `include/ros2sa/semantic_catalog.hpp`, `src/semantic_catalog.cpp`, `include/ros2sa/compilation_database.hpp`, `src/compilation_database.cpp`, `tests/core/semantic_catalog_test.cpp`, and `tests/core/compilation_database_test.cpp`.

- [ ] Write failing tests for the shipped catalog, invalid/missing keys, resolved qualified-name lookups, explicit database selection, recursive colcon discovery, and duplicate database paths.
- [ ] Implement strict `llvm::json` catalog parsing into typed factory/executor/spin definitions and indexed lookup methods.
- [ ] Implement filesystem-only discovery that requires a real `compile_commands.json` and never scans source text.
- [ ] Run focused and full core suites; commit `feat: add ROS2 semantics and compilation database discovery`.

### Task 4: Project aggregation and minimal exporter

**Files:** Create `include/ros2sa/project_aggregator.hpp`, `src/project_aggregator.cpp`, `include/ros2sa/json_exporter.hpp`, `src/json_exporter.cpp`, `schema/result.schema.json`, `tests/core/project_aggregator_test.cpp`, and `tests/core/json_exporter_test.cpp`.

- [ ] Write failing tests for cross-TU entity merges, duplicate header facts, all five entity relations, implicit default groups, unresolved callback functions, stable sorting, relative paths, and exactly five root keys.
- [ ] Implement `ProjectFacts` and idempotent aggregator insertion keyed by full stable semantic identity.
- [ ] Resolve executor node/group arrays and spin references only after all facts arrive.
- [ ] Implement deterministic `llvm::json` output and a schema forbidding additional root properties.
- [ ] Run focused and full core suites; commit `feat: aggregate project facts and export minimal JSON`.

### Task 5: Clang pass 1 and callable resolver

**Files:** Create `include/ros2sa/clang_semantic_service.hpp`, `src/clang_semantic_service.cpp`, `include/ros2sa/callable_resolver.hpp`, and `src/callable_resolver.cpp`.

- [ ] Add compile-time integration tests that instantiate the frontend action and resolve direct functions, methods, lambdas, variables, assignments, function pointers, `std::function`, and `std::bind` fixture expressions.
- [ ] Implement per-TU serializable fact collection using `ASTContext`, `SourceManager`, `PPCallbacks`, canonical `QualType`, direct callee/method declarations, and `clang::index::generateUSRForDecl`.
- [ ] Implement recursive callable unwrapping with a visited-declaration set and explicit unresolved results; never match raw source names.
- [ ] Run the integration targets on Linux with `cmake -S . -B build -DROS2SA_BUILD_INTEGRATION_TESTS=ON`, then `cmake --build build` and `ctest --test-dir build --output-on-failure`.
- [ ] Commit `feat: collect Clang semantic facts and resolve callback callables`.

### Task 6: ROS2 extraction and two-pass project driver

**Files:** Create `include/ros2sa/ros2_extractor.hpp`, `src/ros2_extractor.cpp`, `include/ros2sa/project_driver.hpp`, and `src/project_driver.cpp`.

- [ ] Add failing integration assertions for resolved node inheritance, factory arguments, callback groups/options assignments, executor membership, free/member spins, and external-header filtering.
- [ ] Implement resolved declaration/type matching against `SemanticCatalog` and project-root ownership checks.
- [ ] Implement pass ordering: collect all symbol facts, finalize global index, extract all ROS2 facts, then aggregate once.
- [ ] Verify unsupported indirect calls stay unresolved and no per-TU JSON exists.
- [ ] Run Linux integration CTest and commit `feat: extract ROS2 semantics across translation units`.

### Task 7: CLI and atomic output

**Files:** Create `src/main.cpp` and `tests/core/cli_options_test.cpp`.

- [ ] Write failing option-parser tests for project root, build root or explicit database, semantics, output, missing database, and mutually exclusive inputs.
- [ ] Implement typed CLI parsing, path validation, project driver invocation, temporary sibling output, and atomic rename after successful analysis.
- [ ] Verify errors go to stderr and partial JSON is not published.
- [ ] Run core tests; commit `feat: add project analyzer command line interface`.

### Task 8: Cross-file and focused ROS2 fixtures

**Files:** Create all files below `tests/fixtures/cross_tu_node`, `callback_alias`, `callback_group`, `free_spin`, `duplicate_header`, and `external_headers`, plus expected JSON files and `tests/integration/run_fixture.cmake`.

- [ ] Start with `cross_tu_node/include/my_node.hpp`, `src/my_node.cpp`, and `src/main.cpp`; assert one project node, callback linkage across declaration/definition, executor membership, and executor spin.
- [ ] Add the other required fixtures one behavior at a time, first making the integration comparison fail and then adding only the necessary extractor behavior.
- [ ] Generate compilation databases through CMake/ament on Linux and compare analyzer output to checked-in expected JSON.
- [ ] Run all Linux integration tests; commit `test: add project-level ROS2 fixtures`.

### Task 9: Documentation and final verification

**Files:** Create `README.md`, `docs/output-contract.md`, and `.github/workflows/linux.yml`.

- [ ] Document prerequisites, LLVM version discovery, ROS2 environment sourcing, configure/build/test commands, CLI examples, architecture, supported callback patterns, and unresolved limitations.
- [ ] Configure CI for a supported Ubuntu/ROS2 distribution with Clang/LLVM packages and CTest.
- [ ] Run core tests available on the current host; record unavailable toolchain checks honestly.
- [ ] On Linux run configure, build, complete CTest, cross-TU fixture command, JSON schema validation, and sample output inspection.
- [ ] Recompute RaceIR Git status and the 149-file SHA-256 fingerprint; require exact equality with the recorded baseline.
- [ ] Commit `docs: document build, analysis, and verification`.
