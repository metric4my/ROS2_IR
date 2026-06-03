import os


IR_VERSION = "ros2_race_ir_v1"
UNKNOWN = "UNKNOWN"
DEFAULT_OUTPUT_DIR = os.path.abspath(
    os.path.join(os.path.dirname(__file__), "..", "..")
)


class RaceIRExporter:
    """Builds a lightweight RacerF-style JSON IR from an already-built ROSCallBaX graph."""

    def __init__(
        self,
        graph_helper,
        graph_collector,
        target,
        file_group_name="race_ir",
        source_files=None,
        dump_files=None,
        output_dir=None,
    ):
        self.gh = graph_helper
        self.gc = graph_collector
        self.target = target
        self.file_group_name = file_group_name or "race_ir"
        self.source_files = list(source_files or [])
        self.dump_files = list(dump_files or [])
        self.output_dir = output_dir or DEFAULT_OUTPUT_DIR

        self.callbacks = {}
        self.member_functions = {}
        self.contexts = {}
        self.memory_bases = {}
        self.memory_base_by_name = {}
        self.memory_accesses = []
        self.locksets = {}
        self._access_counter = 0
        self.function_symbol_table = {}
        self.class_symbol_table = {}
        self.function_index = {}
        self.lambda_symbol_table = {}
        self.lambda_function_index = {}
        self.callback_like_entries = {}
        self.call_edges = []
        self.diagnostics = []

    def export(self):
        if not self._is_cpp_ir():
            ir = self._empty_ir("non-C++ file group")
        else:
            from .roscallbax_adapter import RoscallbaxAdapter
            from .symbol_extractor import SymbolExtractor
            from .callback_extractor import CallbackExtractor
            from .lambda_extractor import LambdaExtractor
            from .callback_alias_normalizer import CallbackAliasNormalizer
            from .callback_alias_normalizer import canonicalize_memory_accesses
            from .memory_access_extractor import MemoryAccessExtractor
            from .lockset_extractor import LocksetExtractor
            from .call_graph_extractor import CallGraphExtractor
            from .thread_entry_extractor import ThreadEntryExtractor
            from .ir_builder import RaceIRBuilder

            adapter = RoscallbaxAdapter(
                self.gh,
                self.gc,
                self.target,
                source_files=self.source_files,
                dump_files=self.dump_files,
            )
            frontend = adapter.collect()
            symbols = SymbolExtractor(self).extract()
            self.class_symbol_table = symbols["class_symbol_table"]
            self.function_symbol_table = symbols["function_symbol_table"]
            self.function_index = symbols["function_index"]
            callbacks = CallbackExtractor(self, frontend).extract()
            self.callbacks = callbacks["callbacks"]
            self.callback_like_entries = callbacks["callback_like_entries"]
            self.member_functions = callbacks["member_functions"]
            self.diagnostics.extend(callbacks.get("diagnostics", []))
            lambdas = LambdaExtractor(self).extract()
            self.lambda_symbol_table = lambdas["lambda_symbol_table"]
            self.lambda_function_index = {
                lambda_id: lambdas["function_index"]["by_name"][lambda_id]
                for lambda_id in self.lambda_symbol_table
                if lambda_id in lambdas["function_index"]["by_name"]
            }
            self.function_index = lambdas["function_index"]
            self.callbacks.update(lambdas["callbacks"])
            self.callback_like_entries.update(lambdas["callback_like_entries"])
            alias_data = CallbackAliasNormalizer(
                frontend,
                self.callbacks,
                self.lambda_symbol_table,
            ).normalize()
            frontend = alias_data["frontend"]
            self.callbacks = alias_data["callbacks"]
            callbacks["callbacks"] = self.callbacks
            callbacks["callback_like_entries"] = self.callback_like_entries
            self.diagnostics.extend(alias_data["diagnostics"])
            alias_map = alias_data["alias_map"]

            thread_extractor = ThreadEntryExtractor(self)
            thread_lambdas = thread_extractor.extract_std_thread_lambdas(self.callback_like_entries)
            self.callback_like_entries = thread_lambdas["callback_like_entries"]
            callbacks["callback_like_entries"] = self.callback_like_entries
            self.diagnostics.extend(thread_lambdas["diagnostics"])

            MemoryAccessExtractor(self).prepare_captured_locals()
            thread_entries = thread_extractor.extract(
                self.callback_like_entries,
                self.member_functions,
            )
            self.callback_like_entries = thread_entries["callback_like_entries"]
            callbacks["callback_like_entries"] = self.callback_like_entries
            self.diagnostics.extend(thread_entries["diagnostics"])

            memory = MemoryAccessExtractor(self).extract()
            locksets = LocksetExtractor(self).extract()
            call_graph = CallGraphExtractor(self).extract()
            self.memory_accesses = canonicalize_memory_accesses(
                self.memory_accesses,
                alias_map,
                self.diagnostics,
            )
            memory["memory_accesses"] = self.memory_accesses
            memory["access_clusters"] = MemoryAccessExtractor(self).export_access_clusters()
            parallel_callbacks = adapter.parallel_callbacks(
                self.callbacks,
                self.callback_like_entries,
                alias_map,
            )

            ir = RaceIRBuilder(
                program=self._export_program(),
                frontend=frontend,
                symbols=symbols,
                callbacks=callbacks,
                lambdas=lambdas,
                memory=memory,
                locksets=locksets,
                call_graph=call_graph,
                parallel_callbacks=parallel_callbacks,
                diagnostics=self.diagnostics,
            ).build()

        from ..ir_exporter import RaceIRFileExporter

        out_path = RaceIRFileExporter(self.output_dir).export(ir, self.file_group_name)
        print("[RaceIR] %s" % out_path)
        print("[RaceIR] callbacks: %d" % len(ir.get("callbacks", {})))
        print("[RaceIR] memory_bases: %d" % len(ir.get("memory_bases", {})))
        print("[RaceIR] memory_accesses: %d" % len(ir.get("memory_accesses", [])))
        print("[RaceIR] parallel_pairs: %d" % len(ir.get("parallel_callbacks", [])))
        return out_path

    def _is_cpp_ir(self):
        if self.source_files:
            return any(self._is_cpp_file(path) for path in self.source_files)
        return self.gc.current_ros_version in (None, self.gh.Version.RCLCPP, self.gh.Version.ROSCPP)

    def _is_cpp_file(self, path):
        return str(path).lower().endswith((".cpp", ".cc", ".cxx", ".hpp", ".hh", ".hxx", ".h"))

    def _empty_ir(self, reason):
        return {
            "ir_version": IR_VERSION,
            "program": dict(self._export_program(), skipped_reason=reason),
            "execution": {"nodes": {}, "callback_groups": {}, "executors": {}, "spins": {}, "futures": {}, "edges": []},
            "callbacks": {},
            "callback_like_entries": {},
            "member_functions": {},
            "contexts": {},
            "memory_bases": {},
            "memory_accesses": [],
            "locksets": {},
            "parallel_callbacks": [],
            "access_clusters": {},
            "function_symbol_table": {},
            "class_symbol_table": {},
            "lambda_symbol_table": {},
            "call_edges": [],
            "raw_roscallbax_graph": {"nodes": {}, "edges": []},
            "race_candidates": [],
            "diagnostics": [],
        }

    def _export_program(self):
        project = os.path.basename(os.path.abspath(self.target)) if self.target else "UNKNOWN"
        ros_version = "ROS2" if self.gc.current_ros_version == self.gh.Version.RCLCPP else "UNKNOWN"
        return {
            "project": project or "UNKNOWN",
            "language": "C++",
            "ros_version": ros_version,
            "file_group": self.file_group_name or "UNKNOWN",
            "source_files": self.source_files,
            "dump_files": self.dump_files,
            "analysis_entry": self.file_group_name or "UNKNOWN",
        }

    def _new_callback_extractor(self, frontend_data=None):
        from .callback_extractor import CallbackExtractor

        return CallbackExtractor(self, frontend_data or {"callbacks": self.callbacks})

    def _new_lambda_extractor(self):
        from .lambda_extractor import LambdaExtractor

        return LambdaExtractor(self)

    def _new_symbol_extractor(self):
        from .symbol_extractor import SymbolExtractor

        return SymbolExtractor(
            graph_collector=self.gc,
            graph_helper=self.gh,
            target=self.target,
            source_files=self.source_files,
            lambda_function_index=self.lambda_function_index,
        )

    def _new_memory_access_extractor(self):
        from .memory_access_extractor import MemoryAccessExtractor

        return MemoryAccessExtractor(self)

    def _new_call_graph_extractor(self):
        from .call_graph_extractor import CallGraphExtractor

        return CallGraphExtractor(self)

    def _new_lockset_extractor(self):
        from .lockset_extractor import LocksetExtractor

        return LocksetExtractor(self)

    def _analysis_entries(self):
        return self._new_callback_extractor().analysis_entries(
            self.callbacks,
            self.callback_like_entries,
            self.member_functions,
        )

    def _extract_symbol_data(self):
        symbol_data = self._new_symbol_extractor().extract()
        self.class_symbol_table = symbol_data["class_symbol_table"]
        self.function_symbol_table = symbol_data["function_symbol_table"]
        self.function_index = symbol_data["function_index"]
        return symbol_data

    def _build_cpp_symbol_tables(self):
        self._extract_symbol_data()

    def _build_function_index(self):
        self.function_index = self._new_symbol_extractor().build_function_index()
        return self.function_index

    def _export_lambda_entries(self):
        lambda_data = self._new_lambda_extractor().extract()
        self.lambda_symbol_table = lambda_data["lambda_symbol_table"]
        self.function_index = lambda_data["function_index"]
        self.lambda_function_index = {
            lambda_id: self.function_index["by_name"][lambda_id]
            for lambda_id in self.lambda_symbol_table
            if lambda_id in self.function_index["by_name"]
        }
        self.callbacks.update(lambda_data["callbacks"])
        self.callback_like_entries.update(lambda_data["callback_like_entries"])
        return lambda_data

    def _export_function_level_entries(self):
        callback_data = self._new_callback_extractor().extract()
        self.callbacks = callback_data["callbacks"]
        self.callback_like_entries = callback_data["callback_like_entries"]
        self.member_functions = callback_data["member_functions"]
        return callback_data

    def _export_contexts(self):
        self.contexts = self._new_memory_access_extractor().export_contexts()
        return self.contexts

    def _export_memory_and_locks(self):
        self._new_memory_access_extractor().export_memory_and_locks()

    def _export_access_clusters(self):
        return self._new_memory_access_extractor().export_access_clusters()

    def __getattr__(self, name):
        extractor_maps = (
            (self._new_symbol_extractor, {
                "_find_function_dict": "find_function_dict",
                "_function_ir": "function_ir",
                "_is_mutex_type": "is_mutex_type",
                "_qualified_function_name": "qualified_function_name",
                "_class_name_for_function": "class_name_for_function",
                "_class_name_from_qualified": "class_name_from_qualified",
                "_variable_type": "variable_type",
                "_source_file_for_token": "source_file_for_token",
                "_is_user_source_token": "is_user_source_token",
                "_unknown_source": "unknown_source",
            }),
            (self._new_lambda_extractor, {
                "_build_lambda_index": "build_lambda_index",
                "_find_scope_root_tokens": "find_scope_root_tokens",
                "_parent_function_scope": "parent_function_scope",
                "_parent_class_name": "parent_class_name",
                "_scope_function_qname": "scope_function_qname",
                "_lambda_captures": "lambda_captures",
                "_lambda_parameters": "lambda_parameters",
                "_find_lambda_registration": "find_lambda_registration",
                "_subtree_contains_token": "subtree_contains_token",
                "_registration_api": "registration_api",
                "_lambda_callback_type": "lambda_callback_type",
                "_extract_topic_string": "extract_topic_string",
                "_offset_for_token": "offset_for_token",
            }),
            (self._new_callback_extractor, {
                "_discover_callback_like_functions": "discover_callback_like_functions",
                "_extract_member_function_refs": "extract_member_function_refs",
                "_callback_like_api": "callback_like_api",
                "_is_user_member_function": "is_user_member_function",
                "_function_has_shared_relevant_access": "function_has_shared_relevant_access",
            }),
            (self._new_memory_access_extractor, {
                "_root_belongs_to_entry": "root_belongs_to_entry",
                "_scope_nested_in_lambda": "scope_nested_in_lambda",
                "_collect_access_tokens": "collect_access_tokens",
                "_variable_tokens": "variable_tokens",
                "_mutating_call_receiver": "mutating_call_receiver",
                "_called_method_name": "called_method_name",
                "_dedupe_token_accesses": "dedupe_token_accesses",
                "_add_memory_access": "add_memory_access",
                "_expression_token_for_access": "expression_token_for_access",
                "_get_or_create_base": "get_or_create_base",
                "_normalize_base": "normalize_base",
                "_variable_scope_id": "variable_scope_id",
                "_is_member_variable": "is_member_variable",
            }),
            (self._new_call_graph_extractor, {
                "_propagate_call_accesses": "propagate_call_accesses",
                "_member_function_call_qname": "member_function_call_qname",
                "_entry_parent_class": "entry_parent_class",
                "_add_call_edge": "add_call_edge",
            }),
            (self._new_lockset_extractor, {
                "_update_locks_before_access": "update_locks_before_access",
                "_update_unlocks_after_access": "update_unlocks_after_access",
                "_expire_scope_locks": "expire_scope_locks",
                "_scope_end_line": "scope_end_line",
                "_is_cppcheck_scoped_lock_expr": "is_cppcheck_scoped_lock_expr",
                "_nearest_enclosing_block_end_line": "nearest_enclosing_block_end_line",
                "_extract_lock_argument": "extract_lock_argument",
                "_normalize_lock_name": "normalize_lock_name",
            }),
        )
        for factory, mapping in extractor_maps:
            target = mapping.get(name)
            if target:
                return getattr(factory(), target)
        raise AttributeError("%s object has no attribute %s" % (type(self).__name__, name))
