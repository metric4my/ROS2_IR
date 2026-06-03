import cpp_walker_utils as cwu


UNKNOWN = "UNKNOWN"
SHARED_KINDS = {"FIELD", "GLOBAL", "STATIC", "POINTER_FIELD", "CAPTURED_LOCAL", "LOCAL_ESCAPED"}


class ThreadEntryExtractor:
    """Finds non-ROS thread-like entries caused by std::thread running spin."""

    def __init__(self, legacy_core):
        self.core = legacy_core
        self.diagnostics = []

    def extract(self, callback_like_entries, member_functions):
        callback_like_entries = dict(callback_like_entries or {})
        function_index = self.core._build_function_index()
        candidates = dict(member_functions or {})
        for qname, function_dict in function_index["by_name"].items():
            if qname in candidates:
                continue
            function = function_dict.get("function")
            if function and qname != self.core._qualified_function_name(function):
                continue
            if not self.is_user_member_function(function_dict):
                continue
            candidates[qname] = {
                "function": self.core._function_ir(qname, function_dict),
            }

        for qname, member_entry in sorted(candidates.items()):
            function_dict = function_index["by_name"].get(qname)
            if not function_dict:
                continue
            discovery = self.discover_thread_entry(qname, function_dict)
            if not discovery:
                continue
            if discovery.get("uncertain"):
                self.diagnostics.append({
                    "kind": "thread_entry_uncertain",
                    "function": qname,
                    "line": discovery.get("thread_start_line", 0),
                    "reason": discovery.get("reason", "std::thread found but spin body could not be resolved"),
                })
                continue
            callback_like_entries[qname] = {
                "callback_id": qname,
                "name": qname,
                "callback_type": "NON_ROS_THREAD_ENTRY",
                "entry_type": "NON_ROS_THREAD_ENTRY",
                "entry_origin": "THREAD_ENTRY_EXTRACTOR",
                "node": UNKNOWN,
                "callback_group": UNKNOWN,
                "executor": UNKNOWN,
                "function": member_entry.get("function") or self.core._function_ir(qname, function_dict),
                "precision": "HEURISTIC",
                "reason": discovery.get("reason", "parent function continues while std::thread lambda may run"),
                "discovery": discovery,
            }
        return {
            "callback_like_entries": callback_like_entries,
            "diagnostics": list(self.diagnostics),
        }

    def extract_std_thread_lambdas(self, callback_like_entries):
        callback_like_entries = dict(callback_like_entries or {})
        function_index = self.core._build_function_index()
        for lambda_id in sorted(getattr(self.core, "lambda_symbol_table", {})):
            if lambda_id in callback_like_entries:
                continue
            lambda_dict = function_index["by_name"].get(lambda_id)
            if not lambda_dict or not lambda_dict.get("is_lambda"):
                continue
            registration = self.find_std_thread_lambda_registration(lambda_id, lambda_dict, function_index)
            if not registration:
                continue
            callback_like_entries[lambda_id] = {
                "callback_id": lambda_id,
                "name": lambda_id,
                "callback_type": "STD_THREAD_ENTRY",
                "entry_type": "STD_THREAD_ENTRY",
                "entry_origin": "THREAD_ENTRY_EXTRACTOR",
                "node": UNKNOWN,
                "callback_group": UNKNOWN,
                "executor": UNKNOWN,
                "function": self.core._function_ir(lambda_id, lambda_dict),
                "precision": "HEURISTIC",
                "registered_by": "std::thread",
                "registered_from": registration.get("registered_from", UNKNOWN),
                "reason": "std::thread lambda may run concurrently with parent function",
                "discovery": registration,
            }
        return {
            "callback_like_entries": callback_like_entries,
            "diagnostics": list(self.diagnostics),
        }

    def is_user_member_function(self, function_dict):
        function = function_dict.get("function")
        if not function or not self.core._class_name_for_function(function):
            return False
        if not self.core._is_user_source_token(function_dict.get("tokenStart")):
            return False
        cls = self.core._class_name_for_function(function)
        name = getattr(function, "name", "")
        return name not in (cls, "~%s" % cls)

    def discover_thread_entry(self, qname, function_dict):
        thread_roots = []
        for root in function_dict.get("root_tokens", []):
            line = getattr(root, "linenr", 0)
            expr = cwu.recursively_visit(root)
            if self.is_thread_creation(root, expr):
                thread_roots.append((root, expr, line))

        if not thread_roots:
            return None

        for root, expr, line in thread_roots:
            has_thread_lambda = self.thread_creation_has_lambda(root, function_dict)
            if not self.thread_body_has_spin(root, expr, line) and not has_thread_lambda:
                return {
                    "uncertain": True,
                    "thread_start_line": line,
                    "reason": "std::thread found but spin body could not be resolved",
                }
            join_line = self.find_join_line(function_dict, line)
            accesses = self.shared_accesses_after_thread(function_dict, line, join_line)
            if not accesses:
                continue
            return {
                "kind": "NON_ROS_THREAD_ENTRY",
                "thread_start_line": line,
                "join_line": join_line or 0,
                "reason": "parent function continues while std::thread lambda may run",
                "evidence": accesses,
            }
        return None

    def find_std_thread_lambda_registration(self, lambda_id, lambda_dict, function_index):
        info = lambda_dict.get("lambda_info", {})
        parent_name = info.get("parent_function")
        parent_dict = function_index["by_name"].get(parent_name)
        token = getattr(lambda_dict.get("function"), "tokenDef", None)
        if not parent_dict or not token:
            return None
        for root in parent_dict.get("root_tokens", []):
            expr = cwu.recursively_visit(root)
            line = getattr(root, "linenr", 0)
            if not self.is_thread_creation(root, expr):
                continue
            if not self.core._subtree_contains_token(root, token):
                continue
            return {
                "kind": "STD_THREAD_LAMBDA",
                "registered_from": parent_name,
                "source_file": self.core._source_file_for_token(root),
                "thread_start_line": line,
                "line": line,
                "expression": expr,
                "spin_like_calls": self.spin_like_calls(lambda_dict),
            }
        return None

    def thread_creation_has_lambda(self, root, function_dict):
        for lambda_id in getattr(self.core, "lambda_symbol_table", {}):
            lambda_dict = self.core.function_index.get("by_name", {}).get(lambda_id)
            if not lambda_dict:
                continue
            parent = lambda_dict.get("lambda_info", {}).get("parent_function")
            if parent != self.core._qualified_function_name(function_dict.get("function")):
                continue
            token = getattr(lambda_dict.get("function"), "tokenDef", None)
            if token and self.core._subtree_contains_token(root, token):
                return True
        return False

    def is_thread_creation(self, root, expr):
        line = self.source_line(root)
        text = "%s %s" % (expr, line)
        return "std::thread" in text or "std :: thread" in text

    def thread_body_has_spin(self, root, expr, line):
        text = "%s %s" % (expr, self.source_window(root, line, 8))
        return self.contains_spin_like(text)

    def spin_like_calls(self, function_dict):
        calls = []
        for root in function_dict.get("root_tokens", []):
            expr = cwu.recursively_visit(root)
            if not self.contains_spin_like(expr):
                continue
            calls.append({
                "kind": "SPIN_LIKE_CALL",
                "expression": expr,
                "line": getattr(root, "linenr", 0),
            })
        return calls

    def contains_spin_like(self, text):
        return any(pattern in text for pattern in (
            ".spin(",
            ".spin_some(",
            ".spin_once(",
            ".spin_until_future_complete(",
            "rclcpp::spin(",
            "rclcpp :: spin(",
            "rclcpp::spin_some(",
            "rclcpp :: spin_some(",
            "rclcpp::spin_until_future_complete(",
            "rclcpp :: spin_until_future_complete(",
        ))

    def find_join_line(self, function_dict, start_line):
        for root in sorted(function_dict.get("root_tokens", []), key=lambda t: getattr(t, "linenr", 0)):
            line = getattr(root, "linenr", 0)
            if line <= start_line:
                continue
            expr = cwu.recursively_visit(root)
            source = self.source_line(root)
            text = "%s %s" % (expr, source)
            if ".join(" in text or ".cancel(" in text or "join()" in text or "cancel()" in text:
                return line
        return 0

    def shared_accesses_after_thread(self, function_dict, start_line, join_line):
        accesses = []
        for root in sorted(function_dict.get("root_tokens", []), key=lambda t: getattr(t, "linenr", 0)):
            line = getattr(root, "linenr", 0)
            if line <= start_line:
                continue
            if join_line and line >= join_line:
                continue
            if self.core._scope_nested_in_lambda(getattr(root, "scope", None)):
                continue
            for token, access_type in self.core._collect_access_tokens(root):
                var = getattr(token, "variable", None)
                if not var:
                    continue
                object_name, object_kind, _precision = self.core._normalize_base(token, var)
                if object_kind not in SHARED_KINDS:
                    continue
                evidence = {
                    "object": object_name,
                    "object_kind": object_kind,
                    "access_type": access_type,
                    "line": line,
                    "expression": cwu.recursively_visit(root),
                }
                if evidence not in accesses:
                    accesses.append(evidence)
        return accesses

    def source_line(self, token):
        line_no = getattr(token, "linenr", 0)
        lines = self.source_lines(token)
        if not lines or line_no <= 0 or line_no > len(lines):
            return ""
        return lines[line_no - 1].strip()

    def source_window(self, token, start_line, length):
        lines = self.source_lines(token)
        if not lines or start_line <= 0:
            return ""
        start = max(0, start_line - 1)
        end = min(len(lines), start + length)
        return " ".join(line.strip() for line in lines[start:end])

    def source_lines(self, token):
        source_file = self.core._source_file_for_token(token)
        if not source_file or source_file == UNKNOWN:
            return []
        try:
            with open(source_file, "r", encoding="utf-8", errors="ignore") as handle:
                return handle.readlines()
        except OSError:
            return []
