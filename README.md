# ROS2 Semantic Analyzer

`ros2_semantic_analyzer` is a project-wide static analyzer for ROS2 C++ code. It uses Clang's resolved AST, canonical declarations and types, direct call targets, and USRs to extract ROS2 execution-model entities and their relationships.

The current stable CLI produces one deterministic JSON document containing:

- ROS2 nodes;
- callbacks and their resolved C++ functions;
- explicit and implicit callback groups;
- executors and their node/callback-group membership;
- free and member `spin` operations.

This implementation replaces the former cppcheck/ROSCallBaX-based RaceIR converter. The old implementation remains available in this repository's Git history.

## Status and scope

The ROS2 semantic extraction pipeline is usable and covered by cross-translation-unit fixtures. It supports callback targets expressed as direct functions or methods, lambdas, `std::bind`, simple variable/assignment aliases, function pointers, and `std::function` construction.

Lockset analysis is under active development in the internal analysis libraries. It is not yet published by the stable CLI, so users should currently treat the five-array ROS2 semantic JSON as the supported output contract. Unsupported or cyclic indirect calls remain explicitly unresolved; the analyzer never guesses from source spelling.

## Supported environment

The recommended and CI-tested environment is:

- Ubuntu 22.04;
- ROS2 Humble;
- CMake 3.16 or newer;
- a C++17 compiler;
- LLVM and Clang development packages, version 14 or newer;
- Python 3 for integration-test assertions.

Install the non-ROS dependencies on Ubuntu 22.04:

```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build clang-14 llvm-14-dev libclang-14-dev python3
```

Then source ROS2 in every shell used to configure, test, or analyze a project:

```bash
source /opt/ros/humble/setup.bash
```

## Build

Clone and build the full analyzer:

```bash
git clone https://github.com/metric4my/ROS2_IR.git
cd ROS2_IR
source /opt/ros/humble/setup.bash

cmake -S . -B build -G Ninja \
  -DLLVM_DIR=/usr/lib/llvm-14/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/llvm-14/lib/cmake/clang
cmake --build build
ctest --test-dir build --output-on-failure
```

The executable is created at `build/ros2_semantic_analyzer`.

To build only the dependency-free data model and core analysis tests:

```bash
cmake -S . -B build-core \
  -DROS2SA_BUILD_CLANG=OFF \
  -DROS2SA_BUILD_TESTS=ON
cmake --build build-core
ctest --test-dir build-core --output-on-failure
```

## Prepare a ROS2 workspace

The analyzer deliberately requires a Clang compilation database. It does not fall back to regular-expression or source-text scanning.

Generate package compilation databases with colcon:

```bash
cd /work/my_ws
source /opt/ros/humble/setup.bash
colcon build --cmake-args -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

This normally produces `compile_commands.json` below each CMake package directory in `/work/my_ws/build`.

## Run the analyzer

Analyze all packages whose compilation databases can be discovered below a colcon build directory:

```bash
/path/to/ROS2_IR/build/ros2_semantic_analyzer \
  --project-root /work/my_ws/src \
  --build-root /work/my_ws/build \
  --semantics /path/to/ROS2_IR/config/ros2_semantics.json \
  --output /work/my_ws/ros2-model.json
```

Analyze one package with an explicit compilation database:

```bash
/path/to/ROS2_IR/build/ros2_semantic_analyzer \
  --project-root /work/my_ws/src/my_package \
  --compile-commands /work/my_ws/build/my_package/compile_commands.json \
  --semantics /path/to/ROS2_IR/config/ros2_semantics.json \
  --output /work/my_ws/my-package-model.json
```

All paths observed inside `--project-root` are normalized to project-relative forward-slash paths. Diagnostics go to stderr. The output is first written to a temporary file and is published atomically only after successful analysis.

## Output contract

The root object contains exactly five arrays:

```json
{
  "nodes": [],
  "callbacks": [],
  "callbackgroups": [],
  "executors": [],
  "spins": []
}
```

Entity IDs are opaque and deterministic. Nullable unresolved relationships are emitted as JSON `null`; collection relationships use sorted, duplicate-free arrays. See [`schema/result.schema.json`](schema/result.schema.json) and [`docs/output-contract.md`](docs/output-contract.md) for the complete contract.

## Analysis architecture

1. The first Clang pass records serializable declarations, definitions, callable bindings, source locations, and ordinary C++ facts for every translation unit.
2. A global symbol index merges declarations and definitions by USR and removes repeated header observations.
3. The ROS2 pass matches resolved declarations and canonical types against [`config/ros2_semantics.json`](config/ros2_semantics.json).
4. The project aggregator resolves cross-file references, creates only actually used implicit callback groups, normalizes paths, assigns stable IDs, and writes one project result.

No Clang AST pointer survives a translation unit, and no filename-specific fixture logic is used.

## Tests

Run the complete ROS2 fixture matrix:

```bash
source /opt/ros/humble/setup.bash
cmake -S . -B build-integration -G Ninja \
  -DROS2SA_BUILD_INTEGRATION_TESTS=ON \
  -DLLVM_DIR=/usr/lib/llvm-14/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/llvm-14/lib/cmake/clang
cmake --build build-integration
ctest --test-dir build-integration --output-on-failure
```

The fixtures cover:

- cross-file node and callback resolution;
- callback aliases;
- explicit callback-group options;
- executor membership and member spin;
- free spin without a synthetic executor;
- duplicate-header suppression;
- exclusion of entities originating only in external headers.

GitHub Actions runs this build and fixture suite in a ROS2 Humble container on every push and pull request.

## Common failures

- **Missing `compile_commands.json`:** rebuild the target workspace with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`.
- **ROS2 headers are not found:** source the ROS2 installation and the target workspace before configuring/running.
- **LLVM or Clang CMake package is not found:** pass the matching `LLVM_DIR` and `Clang_DIR` values shown above.
- **An indirect callback has `function: null`:** the callable form is outside the currently supported resolver subset; this is a valid conservative result.

## 中文快速说明

本项目已经从旧版 cppcheck/ROSCallBaX RaceIR 转换器升级为基于 Clang 语义信息的 ROS2 项目级分析器。当前稳定命令行工具输出 node、callback、callback group、executor 和 spin 五类信息，并支持跨源文件关系解析。

推荐在 Ubuntu 22.04 + ROS2 Humble + LLVM/Clang 14 环境运行。分析前需要通过：

```bash
colcon build --cmake-args -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```

生成 compilation database，然后按照上面的 `--build-root` 或 `--compile-commands` 示例运行。锁集分析代码仍在开发中，当前公开稳定输出仍是五个顶层数组的 ROS2 语义 JSON。

## License

No license has been selected for this repository. Until the repository owner adds one, normal copyright restrictions apply.
