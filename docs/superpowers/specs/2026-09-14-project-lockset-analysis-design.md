# Project-Wide C++ Lockset Analysis Design

## Objective

Extend `ros2_semantic_analyzer` with a general project-wide C++ lockset analysis. The analysis consumes the same compilation databases and global Clang identities as the existing ROS2 semantic analysis, but it is not callback-specific and it does not change the main `ProjectModel` or main JSON exporter.

The new output is a compact sidecar:

```text
analysis.json
analysis.lockset.json
```

The existing `ProjectModel` and main JSON schema remain completely unchanged. The sidecar answers which functions access which memory objects and which locks may or must be held at each access point.

`D:\program\ROS2_IR_upload` is a read-only protected project. No deleted RaceIR extractor, builder, data model, or implementation is restored, copied, imported, linked, or used as the basis of this work.

## Architectural boundaries

The project pipeline becomes:

```text
compile_commands.json
        |
        v
all project translation units
        |
        v
ClangSemanticService -----> GlobalSymbolIndex
        |                         |
        |              +----------+----------+
        |              |                     |
        v              v                     v
generic C++ facts  Ros2Extractor      InterproceduralLocksetAnalysis
        |              |                     |
        |              v                     v
        |         ProjectModel          LocksetSidecarModel
        |              |                     |
        |              v                     v
        +--------> analysis.json    analysis.lockset.json
```

ROS2 code contributes only ROS2-specific semantics and the stable `callback_id -> function_id` association. Lockset analysis operates on every analyzable ordinary C++ function, including functions unrelated to ROS2.

The existing `ProjectModel`, `JsonExporter`, and main JSON schema are unchanged.

## Clang and LLVM capability assessment

### Public APIs used directly

- `clang::tooling::CompilationDatabase` and `clang::tooling::ClangTool` enumerate and parse every translation unit with its real compile command.
- Clang AST declarations, canonical declarations, canonical types, USRs, `SourceManager`, `CallExpr::getDirectCallee`, lambdas, constructors, destructors, and expression nodes provide declarations, definitions, types, calls, and locations.
- `clang::CFG::buildCFG` provides per-function control flow.
- CFG elements for automatic and temporary destructors model RAII exits.
- Clang's public FlowSensitive Dataflow framework performs intraprocedural transfer, joins, worklist iteration, and fixed-point computation when the installed LLVM version exposes the required supported interface.
- LLVM graph algorithms provide call-graph strongly connected components.

### APIs used only as semantic references

- Clang Thread Safety Analysis is annotation-oriented and intraprocedural. Its capability model is useful guidance, but it cannot provide the required project-wide, context-sensitive, per-access result by itself.
- Clang Static Analyzer lock checkers are useful references for library semantics, but their internal `ProgramState` and checker implementation are not a stable exported fact interface.
- Private implementation classes in `ThreadSafety.cpp` or other Clang library source files are not dependencies.

### Project-owned capabilities

The project implements only the layers not supplied as a suitable public Clang API:

- stable serializable facts that survive translation-unit teardown;
- abstract memory-object and lock identities;
- configurable library lock semantics;
- the lock-state lattice and transfer semantics;
- parameterized function summaries;
- project-wide call-graph SCC scheduling and context propagation;
- conservative unresolved-call policies;
- stable callback bindings and sidecar serialization.

The project does not implement a C++ parser, declaration resolver, CFG builder, generic worklist engine, or spelling-based alias resolver.

## Version isolation: `ClangDataflowAdapter`

Core lockset code depends on a narrow project interface rather than LLVM-version-specific FlowSensitive classes:

```text
ClangDataflowAdapter
  build(function, cfg_options) -> FunctionControlFlow
  run(function, initial_lock_state, transfer) -> ProgramPointStates
```

All LLVM 14-to-current compatibility code is confined to adapter implementation files selected by CMake feature checks and version checks. Lockset lattices, semantic models, summaries, sidecar models, and tests do not include version-specific FlowSensitive headers.

If a supported Clang release lacks a required public FlowSensitive operation, the adapter may use the public Clang CFG with a narrowly scoped lock-lattice solver behind the same interface. This fallback is an implementation detail of the adapter, not a second analysis architecture, and must preserve identical join and transfer semantics.

## CFG construction contract

The adapter explicitly configures the CFG used for lock analysis. It must enable and test:

- `AddImplicitDtors`;
- `AddTemporaryDtors`;
- `AddInitializers`.

`AddEHEdges` is enabled when the selected Clang version can represent the relevant exceptional cleanup paths without making the analysis unusably incomplete. The adapter exposes whether EH edges were modeled. If exception cleanup cannot be represented reliably, affected observations are retained with degraded precision rather than claiming an exact must-lockset.

Tests verify ordinary scope exit, nested scope exit, early return, temporary RAII objects, constructor initialization, and exceptional cleanup behavior supported by the configured Clang version.

## Serializable generic C++ facts

`ClangSemanticService` is extended to collect project-wide facts without retaining AST pointers:

- function declarations and definitions keyed by canonical USR;
- direct calls and resolved callable targets;
- function entry, exit, and program-point source locations;
- CFG statement and automatic-destruction events;
- memory reads, writes, and read-writes;
- lock-object constructions, calls, moves, releases, and destruction events;
- abstract object paths and resolution status.

Facts from headers observed in multiple translation units are deduplicated through `GlobalSymbolIndex` and stable semantic keys. Analysis results do not depend on translation-unit or filesystem traversal order.

## Declaration identity and abstract object identity

A declaration USR identifies a declaration, not a runtime object. Memory and lock identities therefore use an abstract object path:

```text
AbstractObjectIdentity {
  base_object
  access_path[]
  declaration_usr
  resolution
  alias_class
}
```

Examples:

- `a.counter_` is modeled as the abstract base object for `a` plus the `FieldDecl` identity for `counter_`.
- `b.counter_` uses the same field declaration but a different base object, so it is a distinct abstract object.
- `this->counter_` uses the receiver abstract object plus the field identity.
- a global variable can use its canonical declaration as both declaration and singleton base identity.

Base identities are derived from proven Clang semantic relationships: canonical variable declaration, receiver object, allocation site, parameter binding, or a resolved alias class. If the base cannot be established, the result is `unresolved` or `may_alias`; it is never merged solely because two expressions share a `FieldDecl` or source spelling.

### Relative object paths in function summaries

Function-local facts do not prematurely bind receiver and parameter accesses to one project object. A summary represents them as relative abstract paths such as:

```text
this->x
param0->x
param1.field
```

At a resolved call site, formal bases are substituted with the caller's proven actual-object identities. Therefore `foo(a)` and `foo(b)` instantiate distinct access and lock objects even when the callee uses the same field declaration. The summary cache and instantiation key include the canonicalized formal-to-actual object binding in addition to the entry lock state. If an actual argument's base or alias relation cannot be proved, the instantiated object remains unresolved or may-alias; it is not collapsed by field USR or spelling.

`LockIdentity` follows the same rule and adds a mode:

```text
LockIdentity {
  abstract_object
  mode: exclusive | shared
}
```

The first version emits exclusive locks but reserves shared mode without changing the core lattice.

## Memory-access classification

Memory accesses are collected from Clang expression semantics and classified as:

- `read`;
- `write`;
- `read_write`.

Classification accounts for lvalue-to-rvalue conversions, assignments and compound assignments, increments/decrements, member access, dereference, reference arguments, and supported library operations. Object identity is resolved separately from access kind.

Unknown pointer aliases, unresolved references, or unsupported call effects are retained with `resolution: "unresolved"` or `resolution: "may_alias"`. The analyzer does not infer identity from variable names.

## Lock semantic model

Library-specific behavior is isolated in `LockSemanticModel`. The dataflow engine consumes only abstract operations:

```text
Acquire(lock, mode)
Release(lock, mode)
TryAcquire(lock, mode)
ScopedAcquire(owner, locks)
ScopedRelease(owner, locks)
TransferOwnership(from, to)
AbandonOwnership(owner)
UnknownLockEffect
```

Mappings are based on resolved canonical declarations, constructor overloads, types, and arguments rather than spelling searches in source text.

### First-version standard-library support

- `std::mutex` and `std::recursive_mutex` member `lock()` and `unlock()`;
- `std::lock_guard` normal and `adopt_lock` construction, followed by destructor release;
- `std::scoped_lock` construction for one or multiple locks, followed by destructor release;
- `std::unique_lock`:
  - normal locking constructor;
  - `defer_lock` constructor with no initial acquisition;
  - `adopt_lock` constructor with adopted ownership;
  - `try_to_lock` constructor as a may-acquire unless the condition is proven;
  - member `lock()` and `unlock()`;
  - move construction and move assignment as ownership transfer;
  - `release()` as ownership abandonment without mutex unlock;
  - destructor releases only when the abstract owner may or must own the mutex.

Unsupported overloads or unresolved ownership transitions produce `UnknownLockEffect` and degrade precision conservatively. `unique_lock` is not represented as a fixed acquire-at-construction/release-at-scope-exit pair.

### Recursive-lock depth

Each `std::recursive_mutex` identity carries a finite abstract hold count in both the may and must components:

```text
0 | 1 | 2+
```

Acquisition increments with saturation at `2+`; release decrements `1` to `0`, while releasing `2+` yields a conservative `1-or-2+` abstract state whose must-held status remains held and whose exact depth precision is degraded. This ensures that two acquisitions followed by one release do not incorrectly remove the mutex from the lockset. Joins use the corresponding finite count lattice and preserve the invariant that must information is no stronger than may information.

### RAII owner state

The lock lattice also tracks ownership for each resolved `std::unique_lock` object:

```text
UniqueLockOwnerState {
  mutex: resolved LockIdentity | unresolved
  may_own: bool
  must_own: bool
  precision
}
```

Normal, defer, adopt, and try constructors initialize this state differently. Member `lock()` and `unlock()` update both owner state and mutex state. Move operations transfer owner state and empty the source owner. `release()` clears ownership without releasing the mutex. A destructor releases the associated mutex only according to its may/must ownership state. Owner-state merges use may union and must intersection semantics.

The model is extensible to `std::shared_mutex`, `std::shared_lock`, pthread mutexes, Boost mutexes, and annotated user wrappers without modifying the core transfer algorithm.

## Intraprocedural lock-state analysis

The lattice at each program point is:

```text
LockState {
  may_held_locks
  must_held_locks
  recursive_hold_counts
  unique_lock_owners
  precision
}
```

At a CFG merge:

```text
may  = union(predecessor.may)
must = intersection(predecessor.must)
```

`must_held_locks` is always a subset of `may_held_locks`. Transfer functions are monotone. An acquire adds the lock to both sets; a definite release removes it from both; a possible acquire adds it to `may`; and an uncertain release removes it from `must` while retaining conservative `may` information as appropriate.

Every memory-access event records the state immediately before that access. RAII destructor CFG elements change the state at the actual scope-exit program point, including early exits represented by the CFG.

## Project-wide interprocedural analysis

Each function is analyzed as a parameterized summary:

```text
Summary(function_id, canonical_entry_lock_state, canonical_object_bindings)
  -> exit_lock_state
   + memory_access_observations
   + precision
```

At a resolved call, the caller's current abstract lock state becomes the callee entry state, and actual receiver/argument objects bind the callee's relative `this`/parameter object paths. Callee exit effects are rebound and transferred back to the caller. This naturally supports both:

- locks acquired inside a callee protecting callee accesses;
- locks acquired by a caller protecting accesses in a callee.

The context cache key is exactly:

```text
function_id
+ canonicalized abstract entry LockState
+ canonicalized formal-to-actual object bindings
```

`context_id` identifies that abstract entry-and-object-binding context. It does not claim to identify a complete call path. Full call paths are not exported. Limited call-site sensitivity may be added later without changing the first-version meaning.

### Context distinction and boundedness

The same function can have distinct contexts for locked and unlocked entries. Results are never permanently attached to the function independent of entry state.

The resolved project call graph is decomposed into SCCs. Summaries inside each SCC are iterated to a fixed point. The lock universe and abstract-state operations are finite for the analyzed project. A configurable per-function context limit prevents pathological growth; when exceeded, entry contexts are conservatively merged with `may` union and `must` intersection and all affected observations are marked `precision: "degraded"`.

This provides deterministic termination for recursion and mutual recursion and removes dependence on TU or function traversal order.

### Project-wide entry policy

The analyzer does not assign an empty-lock entry to every function.

- Functions with resolved project callers are reached only from propagated caller contexts unless they also qualify as roots.
- `main`, resolved ROS2 callback functions, recognized thread entries, and configured external entry points receive initial contexts according to the selected root policy. Their default initial lock state is empty unless a configured contract supplies another state.
- A function with no resolved caller that still requires standalone coverage receives an explicit `external_unknown` entry context. This context is marked degraded and reflects that external callers may provide unknown lock and object bindings; it is not silently treated as an ordinary empty-lock call.
- Address-taken or externally visible functions whose callers cannot be enumerated are treated according to the unresolved-entry policy rather than assumed unreachable.

This policy preserves whole-project coverage without contaminating caller-derived must-locksets with artificial empty entries.

## Unresolved indirect-call policy

The analyzer exposes two modes:

### `practical` (default)

- Preserve the caller's known lock state across an unresolved call.
- Mark subsequent affected observations as degraded.
- Record that an unresolved call effect contributed to the degradation.
- Do not erase all lock information merely because one target is unresolved.

### `conservative`

- Preserve may-held locks that could remain held.
- Remove affected locks from must-held when the unknown call could release them.
- Add an abstract unknown-lock effect when the call could acquire an unresolved lock.
- Mark affected observations as conservative/degraded.

Neither mode guesses a call target, mutex, or memory object from spelling. The mode is included in sidecar analysis metadata only if metadata can be added without changing the required three top-level collections; otherwise it is a CLI/configuration input and its effect is visible through each observation's `precision`.

## Sidecar JSON contract

The sidecar root contains exactly these three arrays in this order:

```json
{
  "functions": [],
  "locks": [],
  "callback_bindings": []
}
```

No AST, CFG, complete call graph, alias-fact dump, or race candidates are exported.

Conceptual shape:

```json
{
  "functions": [
    {
      "id": "function_001",
      "name": "MyNode::foo",
      "location": {
        "file": "src/my_node.cpp",
        "line": 50
      },
      "memory_accesses": [
        {
          "id": "access_001",
          "object": {
            "id": "object_001",
            "name": "MyNode::counter_",
            "resolution": "resolved"
          },
          "kind": "read_write",
          "location": {
            "file": "src/my_node.cpp",
            "line": 55,
            "column": 3
          },
          "observations": [
            {
              "context_id": "context_001",
              "may_lockset": ["lock_001"],
              "must_lockset": ["lock_001"],
              "precision": "precise"
            },
            {
              "context_id": "context_002",
              "may_lockset": [],
              "must_lockset": [],
              "precision": "precise"
            }
          ]
        }
      ]
    }
  ],
  "locks": [
    {
      "id": "lock_001",
      "name": "MyNode::mutex_",
      "mode": "exclusive",
      "resolution": "resolved"
    }
  ],
  "callback_bindings": [
    {
      "callback_id": "callback_001",
      "function_id": "function_001"
    }
  ]
}
```

`function_id`, lock IDs, object IDs, access IDs, and context IDs are deterministic. Paths are project-relative with forward slashes. Arrays and nested locksets are sorted deterministically.

`callback_bindings.callback_id` directly reuses the callback ID produced by the existing ROS2 analysis. The sidecar never re-identifies callbacks. `function_id` comes from the same canonical function identity used by `GlobalSymbolIndex` and generic analysis.

## Driver and publication behavior

`ProjectDriver` orchestrates both products from the same project transaction:

1. load all compilation databases;
2. collect project-wide C++ facts and build `GlobalSymbolIndex`;
3. extract and aggregate ROS2 semantics;
4. run generic project-wide lockset analysis;
5. validate callback bindings against both completed models;
6. write the main JSON and sidecar through separate exporters.

Both files are written to temporary paths and atomically published only after their respective validation succeeds. A lockset-analysis failure must not silently publish a partial sidecar. The main JSON schema and serialization remain unchanged.

## Precision and error handling

Resolution and precision are explicit analysis outcomes, not guessed data:

- unresolved call targets remain unresolved;
- unresolved base objects remain distinct unresolved/may-alias identities;
- uncertain lock transitions degrade may/must precision;
- context merging is marked degraded;
- unsupported exception cleanup is marked degraded;
- malformed compilation databases, failed Clang actions, invalid sidecar references, or output-write failures return nonzero with actionable diagnostics.

The sidecar validator checks stable unique IDs, valid callback/function/lock references, `must` subset of `may`, deterministic ordering, project-relative paths, and exactly three top-level arrays.

## TDD test matrix

Development proceeds in semantic layers, with each production step preceded by a failing test.

### Identity and facts

1. canonical function identity across header declaration and source definition;
2. duplicate header observations across TUs;
3. distinct base objects sharing one `FieldDecl`;
4. resolved receiver field, global, parameter, allocation-site, unresolved, and may-alias objects;
5. deterministic facts independent of TU order.

### Memory access

6. `read`, `write`, and `read_write` classification;
7. member, global, pointer, reference, compound assignment, and increment access;
8. unresolved alias remains unresolved rather than spelling-merged;
9. ordinary non-callback function access.

### Lock semantics and CFG

10. explicit `mutex.lock()` and `mutex.unlock()`;
11. `recursive_mutex`;
12. `lock_guard` normal and adopt-lock semantics;
13. `unique_lock` normal, defer, adopt, try, member lock/unlock, move, release, and unsupported degradation;
14. multi-lock `scoped_lock`;
15. multiple independent mutex objects sharing one field declaration;
16. CFG branch merge with may union and must intersection;
17. RAII nested-scope exit;
18. early return and temporary destructor;
19. initializer handling;
20. supported exceptional cleanup and degraded fallback;
21. explicit verification of CFG build options.

### Interprocedural analysis

22. caller-held lock reaches callee memory access;
23. callee-local lock protects its access;
24. the same callee receives locked and unlocked entry contexts;
25. multi-level `f -> g -> h -> access` propagation;
26. cross-header/source call;
27. cross-translation-unit call;
28. recursion fixed point and termination;
29. mutual-recursion fixed point and termination;
30. multiple mutex combinations;
31. context-limit conservative merge;
32. traversal-order independence;
33. unresolved indirect call in practical mode;
34. unresolved indirect call in conservative mode;
35. `foo(a)` and `foo(b)` instantiate distinct relative field/object paths;
36. receiver `this` and parameter paths rebind across multiple call levels;
37. recursive-mutex abstract counts for `0`, `1`, and `2+`;
38. `unique_lock` owner-state construction, merge, move, release, and destruction;
39. root policy for `main`, callback, thread, configured external, resolved callee, and external-unknown entry;

### ROS2 binding and outputs

40. existing callback ID binds to canonical function ID;
41. ordinary functions appear without callback bindings;
42. callback aliases resolved by the existing Clang-backed callable layer;
43. sidecar has exactly `functions`, `locks`, and `callback_bindings`;
44. observations distinguish entry/object contexts without claiming full call paths;
45. deterministic IDs, paths, arrays, and JSON bytes;
46. no AST, CFG, full call graph, alias dump, or race candidates in output;
47. main `ProjectModel` and main JSON remain byte-for-byte or normalized-structure identical.

### Integration and protection

48. a real compilation database covering multiple TUs;
49. a complete project fixture containing callbacks and unrelated worker functions;
50. malformed TU prevents partial sidecar publication;
51. LLVM-version adapter build/tests for each supported CI version;
52. old RaceIR Git status and non-`.git` file fingerprint are identical before and after development.

Tests validate general semantics. Production code must not add fixture-specific name checks or code-shape special cases.

## Non-goals

- Race detection or `race_candidates`;
- complete points-to analysis;
- path feasibility beyond the selected Clang dataflow abstraction;
- exporting AST, CFG, full call graph, or all internal facts;
- replacing Clang parsing, type checking, symbol resolution, or CFG construction;
- restoring or modifying deleted RaceIR analysis code;
- changing the main ROS2 JSON schema or callback identity.

## Acceptance criteria

The feature is accepted when:

- the main `ProjectModel` and main exporter are unchanged;
- the sidecar contains exactly the three specified top-level arrays;
- all project functions with analyzable definitions can contribute memory accesses;
- access observations carry program-point may/must locksets;
- caller-held locks propagate into callees;
- one function can retain distinct locked/unlocked and formal-to-actual object-binding contexts;
- recursion and mutual recursion terminate through SCC fixed points;
- standard lock APIs and the documented `unique_lock` subset behave correctly;
- recursive mutex hold depth and `unique_lock` owner state are represented by finite abstractions;
- root contexts follow the explicit project-wide entry policy rather than assigning every function an empty entry;
- declaration identity is not confused with abstract object identity;
- unresolved facts are conservative and explicitly degraded;
- outputs are deterministic across TU order;
- the full semantic test matrix passes;
- the protected RaceIR status and fingerprint remain unchanged.
