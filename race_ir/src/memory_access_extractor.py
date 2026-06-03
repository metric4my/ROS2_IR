import re

import cpp_walker_utils as cwu

from .lockset_extractor import LocksetExtractor


READ = "READ"
WRITE = "WRITE"
READ_WRITE = "READ_WRITE"
UNKNOWN = "UNKNOWN"
CAPTURED_LOCAL = "CAPTURED_LOCAL"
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
CLUSTER_OBJECT_KINDS = {"FIELD", "GLOBAL", "STATIC", "POINTER_FIELD", CAPTURED_LOCAL, "LOCAL_ESCAPED"}


def safe_name(name):
    cleaned = (
        str(name or "race_ir")
        .replace("\\", "_")
        .replace("/", "_")
        .replace(":", "_")
        .replace(" ", "_")
        .replace(".", "_")
    )
    return re.sub(r"[^A-Za-z0-9_+-]+", "_", cleaned).strip("_") or "race_ir"


class MemoryAccessExtractor:
    """Extracts READ/WRITE memory accesses and access clusters."""

    def __init__(self, legacy_core):
        self.core = legacy_core
        self.lockset_extractor = LocksetExtractor(legacy_core)

    def extract(self):
        self.prepare_captured_locals()
        contexts = self.export_contexts()
        self.core.contexts = contexts
        self.export_memory_and_locks()
        return {
            "contexts": contexts,
            "memory_bases": self.core.memory_bases,
            "memory_accesses": self.core.memory_accesses,
            "access_clusters": self.export_access_clusters(),
        }

    def prepare_captured_locals(self):
        captured = {}
        function_index = self.core._build_function_index()
        entries = {}
        entries.update(getattr(self.core, "callbacks", {}))
        entries.update(getattr(self.core, "callback_like_entries", {}))

        for entry_id, entry in entries.items():
            function = entry.get("function") or {}
            if not function.get("is_lambda"):
                continue
            if not self.is_async_lambda_entry(entry):
                continue
            lambda_dict = self.core._find_function_dict(entry_id, function_index)
            if not lambda_dict or not lambda_dict.get("is_lambda"):
                continue
            captures = function.get("capture_list") or entry.get("lambda", {}).get("capture_list", [])
            if not captures:
                continue
            parent_name = function.get("parent_function") or entry.get("registered_from")
            parent_dict = function_index["by_name"].get(parent_name)
            if not parent_dict:
                continue

            start_line = (entry.get("discovery") or {}).get("thread_start_line", 0) if entry.get("entry_type") == "STD_THREAD_ENTRY" else 0
            join_line = self.find_join_line(parent_dict, start_line) if start_line else 0
            lambda_locals = self.local_tokens_in_roots(lambda_dict.get("root_tokens", []))
            parent_locals = self.local_tokens_in_roots(
                parent_dict.get("root_tokens", []),
                skip_nested_lambdas=True,
                start_line=start_line,
                end_line=join_line,
            )
            parent_var_ids = {self.variable_key(getattr(token, "variable", None)) for token in parent_locals}
            for token in lambda_locals:
                var = getattr(token, "variable", None)
                var_key = self.variable_key(var)
                name = getattr(getattr(var, "nameToken", None), "str", getattr(token, "str", ""))
                if not var_key or var_key not in parent_var_ids:
                    continue
                if not self.capture_matches(captures, name):
                    continue
                captured[var_key] = {
                    "name": name,
                    "object": "captured_local.%s.%s" % (parent_name, name),
                    "owner": parent_name,
                    "parent_function": parent_name,
                    "lambda_id": entry_id,
                    "capture_list": list(captures),
                }
        self.core.captured_local_vars = captured
        return captured

    def is_async_lambda_entry(self, entry):
        callback_type = str(entry.get("callback_type") or "")
        registered_by = str(entry.get("registered_by") or "")
        if entry.get("entry_type") == "STD_THREAD_ENTRY" or callback_type == "STD_THREAD_ENTRY":
            return True
        if "LAMBDA" not in callback_type:
            return False
        return registered_by in (
            "create_wall_timer",
            "create_subscription",
            "create_service",
            "add_on_set_parameters_callback",
            "async_send_request",
        )

    def local_tokens_in_roots(self, roots, skip_nested_lambdas=False, start_line=0, end_line=0):
        tokens = []
        for root in roots or []:
            line = getattr(root, "linenr", 0)
            if start_line and line <= start_line:
                continue
            if end_line and line >= end_line:
                continue
            if skip_nested_lambdas and self.scope_nested_in_lambda(getattr(root, "scope", None)):
                continue
            for token in self.variable_tokens(root):
                var = getattr(token, "variable", None)
                if var and self.is_plain_local_variable(var):
                    tokens.append(token)
        return tokens

    def is_plain_local_variable(self, var):
        access = getattr(var, "access", "")
        return (getattr(var, "isLocal", False) or access == "Local") and not getattr(var, "isArgument", False)

    def capture_matches(self, captures, name):
        capture_set = set(captures or [])
        return "&" in capture_set or name in capture_set or ("&%s" % name) in capture_set or ("=%s" % name) in capture_set

    def find_join_line(self, function_dict, start_line):
        for root in sorted(function_dict.get("root_tokens", []), key=lambda t: getattr(t, "linenr", 0)):
            line = getattr(root, "linenr", 0)
            if line <= start_line:
                continue
            expr = cwu.recursively_visit(root)
            if ".join(" in expr or "join()" in expr:
                return line
        return 0

    def variable_key(self, var):
        if not var:
            return ""
        return str(getattr(var, "Id", None) or id(var))

    def export_contexts(self):
        contexts = {}
        for cb_id, cb_ir in self.core._analysis_entries().items():
            func = cb_ir["function"]
            line = func.get("start_line") or 0
            ctx_id = "ctx_%s_entry" % safe_name(cb_id)
            contexts[ctx_id] = {
                "context_id": ctx_id,
                "callback": cb_id,
                "thread_like_entry": cb_id,
                "call_stack": [func.get("qualified_name") or cb_id],
                "statement_id": "stmt_%s" % line,
                "source_file": func.get("source_file", UNKNOWN),
                "line": line,
                "column": 0,
            }
            self.core.locksets[ctx_id] = {"may_lockset": [], "must_lockset": []}
        return contexts

    def export_memory_and_locks(self):
        function_index = self.core._build_function_index()
        for cb_id in self.core._analysis_entries():
            function_dict = self.core._find_function_dict(cb_id, function_index)
            if not function_dict:
                continue
            ctx_id = "ctx_%s_entry" % safe_name(cb_id)
            lock_state = []
            scoped_lock_ends = {}
            roots = sorted(
                function_dict.get("root_tokens", []),
                key=lambda t: (getattr(t, "linenr", 0), getattr(t, "column", 0)),
            )
            for root in roots:
                if not self.root_belongs_to_entry(root, function_dict):
                    continue
                self.lockset_extractor.expire_scope_locks(root, lock_state, scoped_lock_ends)
                self.lockset_extractor.update_locks_before_access(root, lock_state, scoped_lock_ends)
                for token, access_type in self.collect_access_tokens(root):
                    self.add_memory_access(cb_id, ctx_id, token, access_type, lock_state, function_dict, [cb_id])
                self.core._propagate_call_accesses(cb_id, ctx_id, root, lock_state, function_dict, function_index)
                self.lockset_extractor.update_unlocks_after_access(root, lock_state)
            self.core.locksets[ctx_id] = self.lockset_extractor.lockset_for_access(lock_state)

    def root_belongs_to_entry(self, root, function_dict):
        scope = getattr(root, "scope", None)
        is_lambda_root = self.scope_nested_in_lambda(scope)
        return bool(function_dict.get("is_lambda")) or not is_lambda_root

    def scope_nested_in_lambda(self, scope):
        current = scope
        while current:
            if getattr(current, "type", None) == "Lambda":
                return True
            current = getattr(current, "nestedIn", None)
        return False

    def export_access_clusters(self):
        clusters = {}
        for access in self.core.memory_accesses:
            if access.get("object_kind") not in CLUSTER_OBJECT_KINDS:
                continue
            base_id = access["base"]
            cluster = clusters.setdefault(base_id, {
                "base": base_id,
                "base_name": self.core.memory_bases[base_id]["name"],
                "accesses": [],
                "accessing_callbacks": [],
                "has_write": False,
                "state": "ReadOnly",
            })
            cluster["accesses"].append(access["access_id"])
            if access["callback"] not in cluster["accessing_callbacks"]:
                cluster["accessing_callbacks"].append(access["callback"])
            if access["access_type"] in (WRITE, READ_WRITE, UNKNOWN):
                cluster["has_write"] = True

        for cluster in clusters.values():
            cb_count = len(cluster["accessing_callbacks"])
            if cb_count <= 1:
                cluster["state"] = "Exclusive" if cluster["has_write"] else "ReadOnly"
            else:
                cluster["state"] = "SharedMod" if cluster["has_write"] else "Shared"
        return clusters

    def collect_access_tokens(self, root):
        accesses = []
        if not root:
            return accesses

        if root.str in ("++", "--"):
            for token in self.variable_tokens(root):
                accesses.append((token, READ_WRITE))
            return accesses

        if getattr(root, "isAssignmentOp", False):
            if root.astOperand1:
                left_type = READ_WRITE if root.str != "=" else WRITE
                for token in self.variable_tokens(root.astOperand1):
                    accesses.append((token, left_type))
            if root.astOperand2:
                for token in self.variable_tokens(root.astOperand2):
                    accesses.append((token, READ))
            return accesses

        if root.str == "(":
            receiver = self.mutating_call_receiver(root)
            receiver_tokens = set(self.variable_tokens(receiver)) if receiver else set()
            for token in receiver_tokens:
                accesses.append((token, WRITE))

            read_receiver = self.read_call_receiver(root)
            for token in self.field_tokens(read_receiver):
                if token not in receiver_tokens:
                    accesses.append((token, READ))

            func_tokens = set()
            if root.astOperand1:
                func_tokens.update(self.variable_tokens(root.astOperand1))
            for token in self.variable_tokens(root.astOperand2):
                if token not in func_tokens and token not in receiver_tokens:
                    accesses.append((token, READ))
            return accesses

        for token in self.variable_tokens(root):
            accesses.append((token, READ))
        return self.dedupe_token_accesses(accesses)

    def variable_tokens(self, token):
        if not token:
            return []
        if getattr(token, "variable", None):
            return [token]
        tokens = []
        if token.astOperand1:
            tokens.extend(self.variable_tokens(token.astOperand1))
        if token.astOperand2:
            tokens.extend(self.variable_tokens(token.astOperand2))
        return tokens

    def mutating_call_receiver(self, root):
        callee = getattr(root, "astOperand1", None)
        if not callee:
            return None
        method = self.called_method_name(callee)
        if method not in CONTAINER_MUTATING_METHODS:
            return None
        if getattr(callee, "str", None) in (".", "->"):
            return getattr(callee, "astOperand1", None)
        return None

    def read_call_receiver(self, root):
        callee = getattr(root, "astOperand1", None)
        if not callee or getattr(callee, "str", None) not in (".", "->"):
            return None
        method = self.called_method_name(callee)
        if not method or method in CONTAINER_MUTATING_METHODS:
            return None
        return getattr(callee, "astOperand1", None)

    def field_tokens(self, token):
        fields = []
        for candidate in self.variable_tokens(token):
            var = getattr(candidate, "variable", None)
            if not var:
                continue
            object_name, object_kind, _precision = self.normalize_base(candidate, var)
            if object_kind == "FIELD" and object_name.startswith("this."):
                fields.append(candidate)
        return fields

    def called_method_name(self, callee):
        if not callee:
            return ""
        if getattr(callee, "str", None) in (".", "->"):
            method = getattr(callee, "astOperand2", None)
            return getattr(method, "str", "")
        return getattr(callee, "str", "")

    def dedupe_token_accesses(self, accesses):
        deduped = []
        seen = set()
        for token, access_type in accesses:
            key = (getattr(token, "Id", id(token)), access_type)
            if key not in seen:
                seen.add(key)
                deduped.append((token, access_type))
        return deduped

    def add_memory_access(self, cb_id, ctx_id, token, access_type, lock_state, function_dict, call_stack=None):
        var = getattr(token, "variable", None)
        if not var:
            return
        object_name, object_kind, precision = self.normalize_base(token, var)
        base_id = self.get_or_create_base(object_name, object_kind, precision, var, function_dict)
        self.core._access_counter += 1
        expression = self.expression_for_access(token, access_type)
        locksets = self.lockset_extractor.lockset_for_access(lock_state)
        access = {
            "access_id": "acc_%d" % self.core._access_counter,
            "context": ctx_id,
            "callback": cb_id,
            "base": base_id,
            "object": object_name,
            "offset": self.core._offset_for_token(token),
            "size": UNKNOWN,
            "access_type": access_type,
            "object_kind": object_kind,
            "source_file": self.core._source_file_for_token(token),
            "line": getattr(token, "linenr", 0),
            "column": getattr(token, "column", 0),
            "expression": expression,
            "call_stack": list(call_stack or [cb_id]),
            "may_lockset": locksets["may_lockset"],
            "must_lockset": locksets["must_lockset"],
            "precision": precision,
        }
        self.core.memory_accesses.append(access)

    def expression_token_for_access(self, token, access_type):
        parent = getattr(token, "astParent", None)
        grandparent = getattr(parent, "astParent", None)
        if access_type in (WRITE, READ_WRITE) and parent and getattr(parent, "str", None) in (".", "->"):
            method = self.called_method_name(parent)
            if method in CONTAINER_MUTATING_METHODS and grandparent and getattr(grandparent, "str", None) == "(":
                return grandparent
        return parent if parent else token

    def expression_for_access(self, token, access_type):
        parent = getattr(token, "astParent", None)
        grandparent = getattr(parent, "astParent", None)
        if parent and getattr(parent, "str", None) == "!":
            return "!%s" % getattr(token, "str", "")
        if access_type == READ and parent and getattr(parent, "str", None) in (".", "->"):
            method = self.called_method_name(parent)
            if method and method not in CONTAINER_MUTATING_METHODS and grandparent and getattr(grandparent, "str", None) == "(":
                source_expr = self.source_receiver_call_expression(token, method)
                if source_expr:
                    return source_expr
                return "%s%s%s()" % (getattr(token, "str", ""), getattr(parent, "str", ""), method)
        expression_token = self.expression_token_for_access(token, access_type)
        return cwu.recursively_visit(expression_token) if expression_token else token.str

    def source_receiver_call_expression(self, token, method):
        source_file = self.core._source_file_for_token(token)
        line_no = getattr(token, "linenr", 0)
        receiver = getattr(token, "str", "")
        if not source_file or not line_no or not receiver or not method:
            return ""
        try:
            with open(source_file, "r", encoding="utf-8", errors="ignore") as handle:
                for index, line in enumerate(handle, 1):
                    if index == line_no:
                        text = line.strip()
                        break
                else:
                    return ""
        except OSError:
            return ""
        for operator in ("->", "."):
            needle = "%s%s%s" % (receiver, operator, method)
            position = text.find(needle)
            if position >= 0:
                end = text.find(")", position)
                if end >= 0:
                    return text[position : end + 1].rstrip(";")
                return needle + "()"
        return ""

    def get_or_create_base(self, name, kind, precision, var, function_dict):
        if name in self.core.memory_base_by_name:
            return self.core.memory_base_by_name[name]
        base_id = "base_%d" % (len(self.core.memory_bases) + 1)
        captured_info = getattr(self.core, "captured_local_vars", {}).get(self.variable_key(var), {})
        owner = captured_info.get("owner") or self.core._class_name_for_function(function_dict.get("function")) or UNKNOWN
        self.core.memory_bases[base_id] = {
            "base_id": base_id,
            "name": name,
            "kind": kind,
            "owner": owner,
            "type": self.core._variable_type(var),
            "is_shared_candidate": kind != "LOCAL" or kind == CAPTURED_LOCAL,
            "is_local": kind in ("LOCAL", CAPTURED_LOCAL),
            "is_global": kind == "GLOBAL",
            "is_static": kind == "STATIC",
            "is_dynamic": kind in ("DYNAMIC", "POINTER_FIELD"),
            "is_escaped": kind != "LOCAL" or kind == CAPTURED_LOCAL,
            "precision": precision,
        }
        self.core.memory_base_by_name[name] = base_id
        return base_id

    def normalize_base(self, token, var):
        raw = cwu.recursively_visit(token)
        raw = raw.replace("->", ".").replace("this.", "this.")
        name = getattr(getattr(var, "nameToken", None), "str", raw)
        precision = "PRECISE"
        access = getattr(var, "access", "")
        captured_info = getattr(self.core, "captured_local_vars", {}).get(self.variable_key(var))
        if captured_info:
            return captured_info["object"], CAPTURED_LOCAL, precision

        if getattr(var, "isGlobal", False):
            return "global.%s" % name, "GLOBAL", precision
        if getattr(var, "isStatic", False):
            if getattr(var, "isLocal", False):
                return "static.%s" % name, "STATIC", precision
            return "static.%s" % raw.replace("::", "."), "STATIC", precision
        if "->" in raw or (raw.startswith("*") and "." in raw):
            return raw.replace("->", "."), "POINTER_FIELD", "IMPRECISE"
        if raw.startswith("this.") or name.endswith("_") or self.is_member_variable(var):
            return "this.%s" % name if not raw.startswith("this.") else raw, "FIELD", precision
        if getattr(var, "isLocal", False) or access == "Local":
            return "local.%s.%s" % (self.variable_scope_id(var), name), "LOCAL", precision
        if getattr(var, "isArgument", False) or access == "Argument":
            return "arg.%s.%s" % (self.variable_scope_id(var), name), "LOCAL", precision
        if "." in raw:
            return raw, "POINTER_FIELD", "IMPRECISE"
        return "unknown.%s" % raw, "UNKNOWN", "IMPRECISE"

    def variable_scope_id(self, var):
        scope = getattr(var, "scope", None)
        scope_id = getattr(scope, "Id", None)
        if scope_id:
            return scope_id
        var_id = getattr(var, "Id", None)
        if var_id:
            return var_id
        return "unknown_scope"

    def is_member_variable(self, var):
        access = getattr(var, "access", "")
        scope = getattr(var, "scope", None)
        return access in ("Private", "Protected", "Public") and bool(scope and getattr(scope, "type", None) == "Class")
