# RaceIR 项目说明

本项目的目标是把 ROS2 C++ 代码转换成一个面向数据竞争分析的 JSON 中间表示（RaceIR）。当前阶段重点是把源码中的 callback、线程入口、共享变量访问、锁信息和可能并行关系提取出来；目前不负责最终报告 race，因此 `race_candidates` 仍保持为空。

## 1. 代码整体是怎么运行的

整体流程可以理解为：

```text
C++ 源码
  ↓
cppcheck 生成 .dump 文件
  ↓
ROSCallBaX 读取 dump，提取 ROS2 执行图信息
  ↓
RaceIR 各模块继续提取 callback、共享对象、读写访问、锁、并行关系
  ↓
导出 JSON 格式的 RaceIR 文件
```

通常运行入口是 `run_race_ir.py`。它会调用项目中的 ROSCallBaX 相关代码处理输入文件，然后由 `RaceIRExporter` 负责组织各个提取模块，最终生成 JSON。

简化后的运行逻辑是：

```text
run_race_ir.py
  -> vendor_roscallbax/roscbexec.py
  -> vendor_roscallbax/graph_collector.py
  -> race_ir_exporter.py
  -> ir_builder.py
  -> ir_exporter.py
  -> 输出 race_ir_xxx.json
```

其中，`race_ir_exporter.py` 是当前 RaceIR 转换的总调度模块，它会调用 callback、lambda、thread entry、memory access、lockset、call graph 等提取器，然后把结果交给 `ir_builder.py` 组装成 JSON。

## 2. 主要模块的作用

### `run_race_ir.py`

项目的外部运行入口。负责指定输入源码或 dump 文件（dump文件记录当前分析的源文件、命名空间、类、函数、lambda 等作用域结构）并启动整个 RaceIR 转换流程。

### `vendor_roscallbax/`

这是复用的 ROSCallBaX 前端部分，主要负责从 cppcheck dump 中恢复 ROS2 相关执行结构，例如 node、executor、callback group、spin 和部分 callback 信息。

### `vendor_roscallbax/graph_collector.py`

负责收集 ROSCallBaX 提取到的图结构，并调用 RaceIR 的导出逻辑。可以理解为 ROSCallBaX 和 RaceIR 之间的连接层。

### `race_ir_exporter.py`

RaceIR 转换的总调度模块。它不应该承担太多具体分析逻辑，而是负责调用各个 extractor，并把结果统一送入 IR builder。

### `race_frontend/symbol_extractor.py`

提取 C++ 类、成员变量、函数等符号信息。比如类有哪些字段，哪些字段是 mutex，函数的起止行号、所属类等。

### `race_frontend/lambda_extractor.py`

提取源码中的 lambda 信息，包括 lambda 所在函数、起止行号、捕获列表、参数列表等。后续 callback 识别和 captured local 分析会用到这些信息。

### `race_frontend/callback_extractor.py`

提取 ROS2 callback 和 callback-like entry。当前支持的主要类型包括：

```text
SUBSCRIPTION_LAMBDA
SUBSCRIPTION_MEMBER
SUBSCRIPTION_FUNCTION
TIMER_LAMBDA
TIMER_MEMBER
TIMER_FUNCTION
PARAMETER_SET_CALLBACK
PARAMETER_SET_LAMBDA
PARAMETER_EVENT_CALLBACK
PARAMETER_EVENT_LAMBDA
SERVICE_LAMBDA
SERVICE_MEMBER
SERVICE_FUNCTION
```

其中，标准 ROS callback 一般放在 `callbacks` 中；不是标准 executor callback、但具有异步或并发入口语义的内容会放在 `callback_like_entries` 中。

### `race_frontend/callback_alias_normalizer.py`

用于合并 ROSCallBaX 产生的非规范 callback 名称。例如 ROSCallBaX 可能生成 `{()[this]` 这样的 callback id，而 RaceIR 会把它合并到更稳定的 canonical lambda id 上。

### `race_analysis/thread_entry_extractor.py`

识别普通 C++ 线程入口，例如：

```cpp
std::thread spinner([&]() {
  executor.spin();
});
```

它会把 `std::thread` 的 lambda 标记为 `STD_THREAD_ENTRY`，并把线程启动后继续访问共享对象的 parent function 标记为 `NON_ROS_THREAD_ENTRY`。

### `race_analysis/memory_access_extractor.py`

提取内存访问，包括 READ、WRITE、READ_WRITE。它会判断访问对象是成员变量、普通局部变量、被异步捕获的局部变量等。

常见对象类型包括：

```text
FIELD              类成员变量，例如 this.callback_count_
LOCAL              普通局部变量
CAPTURED_LOCAL     被异步 callback 或 std::thread 捕获的局部变量
GLOBAL             全局变量
STATIC             静态变量
POINTER_FIELD      指针或智能指针字段相关访问
```

### `race_analysis/lockset_extractor.py`

提取锁信息，例如 `std::lock_guard<std::mutex>`、`std::unique_lock<std::mutex>` 等。它会给 memory access 附加 `must_lockset` 和 `may_lockset`，表示访问发生时可能或一定持有的锁。

### `race_analysis/call_graph_extractor.py`

提取函数调用关系，用于辅助分析 callback 内部调用了哪些函数，以及访问是否来自被调用函数。

### `ir_builder.py`

负责把各模块提取出的信息组装成统一 JSON 结构。

### `ir_exporter.py`

负责把最终 IR 写入 JSON 文件。

### `scripts/check_race_ir_json.py`

检查生成的 JSON 是否包含基本字段，以及结构是否符合预期。

### `scripts/check_core_regressions.py`

核心回归测试脚本。用于重新生成并检查当前选定的核心 case，防止后续修改破坏已有 IR 语义。

## 3. JSON 文件里包含哪些信息

最终导出的 JSON 文件大致包含以下字段。

### `program`

记录当前分析的程序信息，例如源文件名、dump 文件路径、项目名、语言等。

### `callbacks`

记录比较明确的 ROS2 callback，例如 subscription callback、timer callback。每个 callback 通常包含：

```text
callback_id       callback 的唯一 id
callback_type     callback 类型，例如 TIMER_LAMBDA、SUBSCRIPTION_MEMBER
registered_by     由哪个 API 注册，例如 create_subscription
registered_from   在哪个函数中注册
callback_group    所属 callback group
executor          所属 executor
function          对应函数或 lambda 信息
```

### `callback_like_entries`

记录不是标准 ROS callback、但具有异步或并发入口语义的函数。例如：

```text
STD_THREAD_ENTRY              std::thread 的线程函数
NON_ROS_THREAD_ENTRY          线程启动后继续运行并访问共享对象的普通函数
PARAMETER_SET_CALLBACK        参数设置回调
PARAMETER_EVENT_LAMBDA        参数事件回调
动态创建的 TIMER_MEMBER       运行过程中创建的 timer callback
```

这些入口不一定一定会触发，但在静态分析中应被视为可能参与并发的入口。

### `member_functions`

记录用户定义的普通成员函数。

### `execution`

记录 ROS2 执行结构，包括：

```text
nodes
executors
callback_groups
spins
edges
```

它描述 node、executor、callback group 和 spin 之间的关系。

### `lambda_symbol_table`

记录 lambda 的符号信息，例如 lambda 所在函数、起止行号、捕获列表和参数列表。由于 lambda 本身没有显式函数名，dump 中会结合其所在作用域和源码位置生成一个临时标识，用于后续 IR 转换阶段识别该 lambda 是否被注册为 ROS2 callback 或线程入口。

### `function_symbol_table`

记录普通函数和成员函数的符号信息，例如函数名、所属类、起止行号等。

### `class_symbol_table`

记录类的字段信息，包括成员变量、字段类型、是否为 mutex 等。

### `memory_bases`

记录被访问的内存对象。比如：

```text
this.callback_count_
captured_local.Case2TimerCompletedBuggy::run.timer_completed
this.timer_node_
local.xxx.start
```

每个 base 会记录对象类型、是否为共享候选、是否为局部变量、是否逃逸等。

### `memory_accesses`

记录具体读写访问。每条访问通常包含：

```text
access_id         访问 id
callback          访问发生在哪个 callback 或 entry 中
object            被访问对象
object_kind       对象类型，例如 FIELD、CAPTURED_LOCAL、LOCAL
access_type       READ / WRITE / READ_WRITE
line              源码行号
expression        对应源码表达式
must_lockset      访问时一定持有的锁
may_lockset       访问时可能持有的锁
```

### `access_clusters`

把访问同一个共享对象的 memory accesses 聚合到一起。它通常用于后续 race checker 判断：同一对象是否被多个入口访问、是否至少有一个写、是否可能并行。

普通 LOCAL 一般不会进入 `access_clusters`；FIELD、GLOBAL、STATIC、POINTER_FIELD、CAPTURED_LOCAL 等更可能进入。

### `parallel_callbacks`

记录两个入口是否可能并行，例如：

```text
subscription lambda vs run()
timer lambda vs run()
std::thread lambda vs parent function
```

每条记录包含两个入口、是否 may_parallel、原因和证据。

### `locksets`

记录每个 context 中的锁集信息。主要用于判断共享变量访问是否受到同一把锁保护。

### `call_edges`

记录函数调用边，用于辅助分析 callback 间接调用其他函数时产生的访问。

### `diagnostics`

记录分析中无法确定或不支持的情况，例如 callback 参数无法解析、某类 API 暂不支持等。

### `race_candidates`

当前阶段不实现最终 race checker，因此该字段一般保持为空数组 `[]`。

运行前需安装Cppcheck
