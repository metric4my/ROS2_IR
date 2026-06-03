IR_VERSION = "ros2_race_ir_v1"


class RaceIRBuilder:
    """Assembles RaceIR JSON from plain adapter and extractor outputs."""

    def __init__(self, program, frontend, symbols, callbacks, lambdas, memory, locksets, call_graph, parallel_callbacks, diagnostics=None):
        self.program = program
        self.frontend = frontend
        self.symbols = symbols
        self.callbacks = callbacks
        self.lambdas = lambdas
        self.memory = memory
        self.locksets = locksets
        self.call_graph = call_graph
        self.parallel_callbacks = parallel_callbacks
        self.diagnostics = list(diagnostics or [])

    def build(self):
        return {
            "ir_version": IR_VERSION,
            "program": dict(self.program),
            "execution": self.frontend.get("execution", {}),
            "callbacks": self.callbacks.get("callbacks", {}),
            "callback_like_entries": self.callbacks.get("callback_like_entries", {}),
            "member_functions": self.callbacks.get("member_functions", {}),
            "contexts": self.memory.get("contexts", {}),
            "memory_bases": self.memory.get("memory_bases", {}),
            "memory_accesses": self.memory.get("memory_accesses", []),
            "locksets": self.locksets.get("locksets", {}),
            "parallel_callbacks": list(self.parallel_callbacks),
            "access_clusters": self.memory.get("access_clusters", {}),
            "function_symbol_table": self.symbols.get("function_symbol_table", {}),
            "class_symbol_table": self.symbols.get("class_symbol_table", {}),
            "lambda_symbol_table": self.lambdas.get("lambda_symbol_table", {}),
            "call_edges": self.call_graph.get("call_edges", []),
            "race_candidates": [],
            "diagnostics": self.diagnostics,
            "raw_roscallbax_graph": self.frontend.get("raw_graph", {"nodes": {}, "edges": []}),
        }
