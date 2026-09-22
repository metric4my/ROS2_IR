# ROS2 Semantic Analyzer Design

## Objective and boundaries

Build a new C++17 project-level static analyzer for Linux ROS2 workspaces. The analyzer consumes one explicit `compile_commands.json` or discovers multiple package compilation databases below a colcon build root. It delegates ordinary C++ parsing, declaration binding, type resolution, call resolution, preprocessing, and source locations to Clang/LLVM 14 or newer. Project code contains ROS2-specific semantic knowledge only.

The project lives at `D:\program\ros2_semantic_analyzer`. `D:\program\ROS2_IR_upload`, its `race_ir_case_json` directory, and every other pre-existing directory under `D:\program` are read-only inputs to neither build nor analysis. No RaceIR source, configuration, tests, data model, or output format is copied, imported, or linked.

## Architecture

Analysis is a project transaction rather than a collection of per-file JSON runs:

1. `CompilationDatabaseDiscovery` validates an explicit database or recursively discovers package databases below the build root and normalizes their source-file commands.
2. Pass 1 runs a Clang frontend action over every translation unit. `ClangSemanticService` records serializable declaration, definition, type, source, include, callable-binding, assignment, and ordinary-call facts. No AST pointer survives its translation unit.
3. `GlobalSymbolIndex` merges declarations and definitions by Clang USR, canonicalizes duplicate header observations, and exposes stable project-symbol lookups.
4. Pass 2 runs ROS2 matchers and visitors. `Ros2Extractor` matches resolved declarations and canonical types against `SemanticCatalog`, then emits project facts for nodes, callbacks, callback groups, executors, membership operations, and spins.
5. `CallableResolver` resolves only the bounded patterns required for callback factories: direct functions/methods, lambdas, simple variables and assignments, function pointers, `std::function`, and `std::bind`. Unproved targets remain unresolved.
6. `ProjectAggregator` consumes facts from all translation units, resolves references, constructs implicit default callback groups only when used, removes duplicates, derives stable IDs, relativizes paths, and sorts deterministically.
7. `JsonExporter` emits exactly `nodes`, `callbacks`, `callbackgroups`, `executors`, and `spins`.

## Component boundaries

- `model`: dependency-free value types and typed symbolic references.
- `stable_id`: deterministic FNV-1a-based short IDs from semantic kind, stable symbol key, and normalized source location.
- `semantic_catalog`: validates and indexes user-supplied ROS2 API/type definitions.
- `compilation_database`: project-level discovery and command deduplication.
- `global_symbol_index`: USR-based declaration/definition merging without AST ownership.
- `project_aggregator`: cross-TU entity merging and relationship normalization.
- `json_exporter`: minimal deterministic JSON serialization using `llvm::json`.
- `clang_semantic_service`: LibTooling driver and per-TU fact collector.
- `callable_resolver`: bounded AST-backed callable unwrapping.
- `ros2_extractor`: resolved declaration/type based ROS2 extraction.
- `main`: CLI validation and orchestration.

Dependency-free tests link only `ros2sa_core`; Clang-backed code lives in `ros2sa_clang`. This allows model, catalog, index, aggregation, discovery, and output tests to run without ROS2 headers. Clang integration fixtures are separate CTest targets enabled when LLVM/Clang packages are available.

## Initial end-to-end fixture

The first integration fixture is intentionally narrow and cross-file:

```text
tests/fixtures/cross_tu_node/
├── include/my_node.hpp
├── src/my_node.cpp
├── src/main.cpp
└── compile_commands.json.in
```

`MyNode` derives from `rclcpp::Node`; the callback is declared in the header and defined in `my_node.cpp`; subscription creation occurs in the constructor definition; executor construction, `add_node`, and `spin` occur in `main.cpp`. The expected output proves header/source declaration binding, cross-TU node references, executor membership, member spin association, and duplicate-header suppression.

Additional fixtures cover callback aliases, `SubscriptionOptions.callback_group`, free spin without a virtual executor, duplicate includes, and external-header filtering. Coverage grows only after the cross-file pipeline works.

## Data and identity

Internal facts use full Clang USRs where available. Lambdas and object instances use a stable key derived from owning symbol USR, semantic role, normalized project-relative path, line, and column. Entity IDs are stable lowercase 64-bit FNV-1a hashes prefixed by entity kind, while deduplication itself always uses the full internal key rather than the shortened public ID.

Every public reference is optional until final normalization. Missing callback targets serialize as JSON `null`; missing node/group/executor relationships remain `null` or empty arrays according to field cardinality. The analyzer never guesses by unqualified source spelling.

## Output contract

The root JSON object always contains exactly five arrays in this order: `nodes`, `callbacks`, `callbackgroups`, `executors`, and `spins`. Entity fields follow the task specification. Paths are forward-slash project-relative paths. Arrays and nested reference arrays are sorted deterministically. Internal diagnostics are written to stderr and never added to the JSON document.

## Error handling

CLI errors, missing compilation databases, unreadable semantics, invalid catalog shapes, and output write failures return nonzero status with actionable stderr messages. A Clang diagnostic can make one translation unit fail without manufacturing facts; the project command returns failure and does not publish a partially written output file. Unsupported indirect calls are valid analysis outcomes and produce unresolved references rather than errors.

## Testing and acceptance

Pure core tests cover the five entity kinds, strict root keys, stable IDs, duplicate USRs/header observations, cross-TU merges, semantic catalog validation, reference normalization, deterministic order, relative paths, and unresolved values. Linux integration tests build the fixtures with ROS2, generate compilation databases, execute the analyzer, and compare normalized JSON with checked-in expectations.

Acceptance requires a clean Linux CMake build with LLVM/Clang 14+, passing CTest suites, the cross-file fixture output, and an unchanged RaceIR baseline. The recorded initial RaceIR work-tree fingerprint is `15dcb6755c50f9dd1e46c9b74f9d1157b59a88c7910bb07439bd855146eef6d7` across 149 non-`.git` files.
