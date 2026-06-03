import cpp_walker_utils as cwu


CONTAINER_MUTATING_METHODS = {
    "clear",
    "push_back",
    "push_front",
    "pop_back",
    "pop_front",
    "erase",
    "insert",
    "emplace",
    "emplace_back",
    "emplace_front",
    "resize",
    "reserve",
    "assign",
    "swap",
    "reset",
    "release",
}


class CallGraphExtractor:
    """Builds call edges and performs one-level call_stack memory propagation."""

    def __init__(self, legacy_core):
        self.core = legacy_core

    def extract(self):
        return {
            "call_edges": self.core.call_edges,
            "memory_accesses": self.core.memory_accesses,
        }

    def propagate_call_accesses(self, entry_id, ctx_id, root, lock_state, caller_function_dict, function_index):
        callee_qname = self.member_function_call_qname(root, caller_function_dict, function_index)
        if not callee_qname:
            return
        self.add_call_edge(entry_id, callee_qname, root)
        callee_dict = function_index["by_name"].get(callee_qname)
        if not callee_dict or callee_dict is caller_function_dict:
            return
        call_stack = [entry_id, callee_qname]
        roots = sorted(
            callee_dict.get("root_tokens", []),
            key=lambda t: (getattr(t, "linenr", 0), getattr(t, "column", 0)),
        )
        for callee_root in roots:
            for token, access_type in self.core._collect_access_tokens(callee_root):
                self.core._add_memory_access(entry_id, ctx_id, token, access_type, lock_state, callee_dict, call_stack)

    def member_function_call_qname(self, root, caller_function_dict, function_index):
        if not root or getattr(root, "str", None) != "(":
            return None
        callee = getattr(root, "astOperand1", None)
        if not callee:
            return None
        parent_class = self.entry_parent_class(caller_function_dict)
        method = None
        if getattr(callee, "str", None) in (".", "->"):
            method = getattr(getattr(callee, "astOperand2", None), "str", None)
        else:
            method = getattr(callee, "str", None)
        if not method or method in CONTAINER_MUTATING_METHODS:
            return None
        if method in ("if", "for", "while", "switch", "return"):
            return None
        qname = "%s::%s" % (parent_class, method) if parent_class else method
        return qname if qname in function_index["by_name"] else None

    def entry_parent_class(self, function_dict):
        if function_dict.get("is_lambda"):
            return function_dict.get("lambda_info", {}).get("parent_class")
        return self.core._class_name_for_function(function_dict.get("function"))

    def add_call_edge(self, caller, callee, token):
        edge = {
            "caller": caller,
            "callee": callee,
            "source_file": self.core._source_file_for_token(token),
            "line": getattr(token, "linenr", 0),
            "expression": cwu.recursively_visit(token),
        }
        key = (edge["caller"], edge["callee"], edge["line"], edge["expression"])
        existing = {
            (e.get("caller"), e.get("callee"), e.get("line"), e.get("expression"))
            for e in self.core.call_edges
        }
        if key not in existing:
            self.core.call_edges.append(edge)
