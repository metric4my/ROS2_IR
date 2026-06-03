UNKNOWN = "UNKNOWN"


class RoscallbaxAdapter:
    """Converts ROSCallBaX graph objects into plain RaceIR frontend data."""

    def __init__(self, graph_helper, graph_collector, target, source_files=None, dump_files=None):
        self.gh = graph_helper
        self.gc = graph_collector
        self.target = target
        self.source_files = list(source_files or [])
        self.dump_files = list(dump_files or [])

    def collect(self):
        execution, raw_graph = self._export_graph()
        callbacks = self._export_callbacks()
        return {
            "target": self.target,
            "source_files": list(self.source_files),
            "dump_files": list(self.dump_files),
            "execution": execution,
            "raw_graph": raw_graph,
            "callbacks": callbacks,
        }

    def _export_graph(self):
        execution = {"nodes": {}, "callback_groups": {}, "executors": {}, "spins": {}, "futures": {}, "edges": []}
        raw_graph = {"nodes": {}, "edges": []}
        graph = getattr(self.gh, "cbexec_graph", None)
        if graph is None:
            return execution, raw_graph

        for node_id, attrs in graph.nodes(data=True):
            node_type = self._node_type_name(attrs.get("type"))
            raw_graph["nodes"][node_id] = dict(attrs, type=node_type)
            if attrs.get("type") == self.gh.NType.NODE:
                execution["nodes"][node_id] = {
                    "id": node_id,
                    "name": attrs.get("name", node_id),
                    "callback_groups": self.gh.get_callback_groups_of_node(node_id),
                }
            elif attrs.get("type") == self.gh.NType.CALLBACK_GROUP:
                execution["callback_groups"][node_id] = {
                    "id": node_id,
                    "group_type": self._callback_group_type(attrs),
                    "callbacks": self.gh.get_callbacks_of_callback_group(node_id),
                    "executors": self.gh.get_executor_of_callback_group(node_id),
                }
            elif attrs.get("type") == self.gh.NType.EXECUTOR:
                execution["executors"][node_id] = {
                    "id": node_id,
                    "executor_type": self._executor_type(attrs),
                    "callback_groups": self._successors_of_type(node_id, self.gh.NType.CALLBACK_GROUP),
                }
            elif attrs.get("type") == self.gh.NType.SPIN:
                execution["spins"][node_id] = {"id": node_id}
            elif attrs.get("type") == self.gh.NType.FUTURE:
                execution["futures"][node_id] = {"id": node_id}

        for u, v, attrs in graph.edges(data=True):
            edge = {"from": u, "to": v}
            edge.update(attrs)
            execution["edges"].append(dict(edge))
            raw_graph["edges"].append(dict(edge))
        return execution, raw_graph

    def _export_callbacks(self):
        callbacks = {}
        graph = getattr(self.gh, "cbexec_graph", None)
        if graph is None:
            return callbacks

        callback_nodes = [n for n, t in graph.nodes.data("type") if t == self.gh.NType.CALLBACK_FN]
        for cb_id in callback_nodes:
            attrs = graph.nodes[cb_id]
            cbg = self._first(self.gh.get_callback_group_of_callback(cb_id))
            executor = self._first(self.gh.get_executor_of_callback_group(cbg)) if cbg else UNKNOWN
            node = self._first(self.gh.get_node_of_callback(cb_id))
            callbacks[cb_id] = {
                "callback_id": cb_id,
                "name": cb_id,
                "callback_type": self._callback_type(attrs.get("cb_type")),
                "node": node or UNKNOWN,
                "callback_group": cbg or UNKNOWN,
                "executor": executor or UNKNOWN,
                "function": None,
                "source": "ROSCALLBAX_GRAPH",
            }
        return callbacks

    def parallel_callbacks(self, callbacks, callback_like_entries=None, alias_map=None):
        from itertools import combinations

        callback_like_entries = callback_like_entries or {}
        alias_map = alias_map or {}
        pairs = []
        graph = getattr(self.gh, "cbexec_graph", None)
        entries = {}
        entries.update(callbacks or {})
        entries.update(callback_like_entries)
        for cb1, cb2 in combinations(sorted(entries.keys()), 2):
            if alias_map.get(cb1, cb1) == alias_map.get(cb2, cb2):
                continue
            entry1 = entries[cb1]
            entry2 = entries[cb2]
            type1 = self._entry_type(entry1)
            type2 = self._entry_type(entry2)
            cbg1 = entry1.get("callback_group")
            cbg2 = entry2.get("callback_group")
            exec1 = entry1.get("executor")
            exec2 = entry2.get("executor")
            may_parallel = True
            reason = "unable to prove serialized callbacks"
            if "STD_THREAD_ENTRY" in (type1, type2) and "NON_ROS_THREAD_ENTRY" in (type1, type2):
                may_parallel = True
                reason = "std::thread lambda may run concurrently with parent function"
            elif type1 == "NON_ROS_THREAD_ENTRY" or type2 == "NON_ROS_THREAD_ENTRY":
                may_parallel = True
                reason = "executor.spin runs in std::thread while current function continues"
            elif cb1 in callbacks and cb2 in callbacks and graph is not None and cbg1 == cbg2 and cbg1 in graph:
                group_type = self._callback_group_type(graph.nodes[cbg1])
                if self._is_mutually_exclusive_group(group_type):
                    may_parallel = False
                    reason = "same MutuallyExclusive callback group"
                elif self._executor_is_multithreaded(exec1):
                    reason = "same Reentrant callback group under MultiThreadedExecutor"
                else:
                    may_parallel = False
                    reason = "same callback group under non-multithreaded executor"
            elif cb1 in callbacks and cb2 in callbacks and graph is not None and exec1 == exec2 and exec1 in graph:
                if self._executor_is_multithreaded(exec1):
                    reason = "different callback groups under MultiThreadedExecutor"
                else:
                    may_parallel = False
                    reason = "same non-multithreaded executor"
            elif cb1 not in callbacks or cb2 not in callbacks:
                reason = "thread-like callback-like entry may run asynchronously"
            pairs.append({
                "callback_1": cb1,
                "callback_2": cb2,
                "may_parallel": may_parallel,
                "reason": reason,
                "evidence": {
                    "executor": exec1 if exec1 == exec2 else UNKNOWN,
                    "executor_type": self._executor_type(graph.nodes[exec1]) if graph is not None and exec1 in graph else UNKNOWN,
                    "callback_group_1": cbg1,
                    "callback_group_2": cbg2,
                    "entry_type_1": type1,
                    "entry_type_2": type2,
                },
            })
        return pairs

    def _successors_of_type(self, node_id, n_type):
        graph = getattr(self.gh, "cbexec_graph", None)
        if graph is None or node_id not in graph:
            return []
        return [n for n in graph.successors(node_id) if self.gh.get_attrib_val(n, "type") == n_type]

    def _executor_is_multithreaded(self, exec_id):
        graph = getattr(self.gh, "cbexec_graph", None)
        if not exec_id or graph is None or exec_id not in graph:
            return False
        return "MultiThreaded" in self._executor_type(graph.nodes[exec_id])

    def _callback_group_type(self, attrs):
        group_type = attrs.get("group_type")
        text = getattr(group_type, "name", str(group_type or ""))
        return text or UNKNOWN

    def _is_mutually_exclusive_group(self, group_type):
        text = str(group_type or "")
        return text == "MutuallyExclusive" or text.upper().endswith("MUTUALLY_EXCLUSIVE")

    def _executor_type(self, attrs):
        text = str(attrs.get("exec_type") or attrs.get("executor_type") or attrs.get("type_name") or "")
        if "MultiThreaded" in text:
            return "MultiThreadedExecutor"
        if "SingleThreaded" in text:
            return "SingleThreadedExecutor"
        return text or UNKNOWN

    def _callback_type(self, cb_type):
        text = str(cb_type or "")
        for key, value in (
            ("SUBSCRIPTION", "SUBSCRIPTION"),
            ("TIMER", "TIMER"),
            ("SERVICE", "SERVICE"),
            ("CLIENT", "CLIENT"),
            ("ACTION", "ACTION"),
        ):
            if key in text.upper():
                return value
        return text or UNKNOWN

    def _entry_type(self, entry):
        return entry.get("entry_type") or entry.get("callback_type") or UNKNOWN

    def _node_type_name(self, value):
        return getattr(value, "name", str(value))

    def _first(self, values):
        return values[0] if values else None
