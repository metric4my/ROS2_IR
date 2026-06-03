import re

import cpp_walker_utils as cwu


UNKNOWN = "UNKNOWN"


class LambdaExtractor:
    """Extracts lambda symbols and lambda callback entries."""

    def __init__(self, legacy_core):
        self.core = legacy_core
        self.gc = legacy_core.gc
        self.source_files = list(legacy_core.source_files or [])

    def extract(self):
        function_index = self.core._build_function_index()
        lambda_index = self.build_lambda_index(function_index)
        lambda_symbol_table = {}
        lambda_callbacks = {}
        lambda_callback_like_entries = {}

        for lambda_id, lambda_dict in sorted(lambda_index.items()):
            info = lambda_dict["lambda_info"]
            lambda_symbol_table[lambda_id] = info
            registration = self.find_lambda_registration(lambda_dict)
            if not registration:
                continue

            entry = {
                "callback_id": lambda_id,
                "name": lambda_id,
                "callback_type": registration["callback_type"],
                "node": UNKNOWN,
                "callback_group": UNKNOWN,
                "executor": UNKNOWN,
                "function": self.core._function_ir(lambda_id, lambda_dict),
                "precision": "PRECISE",
                "entry_origin": "LAMBDA_EXTRACTOR",
                "registered_by": registration["registered_by"],
                "registered_from": info["parent_function"],
                "topic": registration.get("topic", UNKNOWN),
                "lambda": info,
            }
            if registration.get("is_ros_callback", False):
                lambda_callbacks[lambda_id] = entry
            else:
                lambda_callback_like_entries[lambda_id] = entry

        return {
            "lambda_symbol_table": lambda_symbol_table,
            "callbacks": lambda_callbacks,
            "callback_like_entries": lambda_callback_like_entries,
            "function_index": function_index,
        }

    def build_lambda_index(self, function_index):
        lambda_index = {}
        for config in getattr(self.gc, "configurations", []):
            for scope in getattr(config, "scopes", []):
                if getattr(scope, "type", None) != "Lambda":
                    continue
                function = getattr(scope, "function", None)
                token = getattr(function, "tokenDef", None) if function else getattr(scope, "bodyStart", None)
                parent_function = self.parent_function_scope(scope)
                parent_function_name = self.scope_function_qname(parent_function)
                parent_class = self.parent_class_name(parent_function)
                line = getattr(token, "linenr", 0) or getattr(getattr(scope, "bodyStart", None), "linenr", 0)
                lambda_id = "%s::%s::<lambda@%s>" % (
                    parent_class or UNKNOWN,
                    getattr(parent_function, "className", UNKNOWN) if parent_function else UNKNOWN,
                    line,
                )
                function_dict = {
                    "name": lambda_id,
                    "function": function,
                    "tokenStart": getattr(scope, "bodyStart", None),
                    "tokenEnd": getattr(scope, "bodyEnd", None),
                    "scopeObject": scope,
                    "root_tokens": self.find_scope_root_tokens(scope),
                    "is_lambda": True,
                    "lambda_id": lambda_id,
                    "lambda_info": {
                        "lambda_id": lambda_id,
                        "source_file": self.core._source_file_for_token(token),
                        "start_line": line,
                        "end_line": getattr(getattr(scope, "bodyEnd", None), "linenr", 0),
                        "parent_function": parent_function_name,
                        "parent_class": parent_class or UNKNOWN,
                        "capture_list": self.lambda_captures(token),
                        "parameters": self.lambda_parameters(token),
                        "scope_id": getattr(scope, "Id", UNKNOWN),
                    },
                }
                lambda_index[lambda_id] = function_dict
                function_index["by_id"][getattr(function, "Id", lambda_id)] = function_dict
                function_index["by_name"][lambda_id] = function_dict
        return lambda_index

    def find_scope_root_tokens(self, scope):
        roots = set()
        start = getattr(scope, "bodyStart", None)
        end = getattr(scope, "bodyEnd", None)
        if not start or not end:
            return []
        start_line = getattr(start, "linenr", 0)
        current = start
        while current and current != end:
            if getattr(current, "astParent", None):
                parent = current.astParent
                while getattr(parent, "astParent", None):
                    parent = parent.astParent
                if getattr(parent, "linenr", 0) >= start_line:
                    roots.add(parent)
            current = current.next
        return sorted(roots, key=lambda t: (getattr(t, "linenr", 0), getattr(t, "column", 0)))

    def parent_function_scope(self, scope):
        parent = getattr(scope, "nestedIn", None)
        while parent:
            if getattr(parent, "type", None) == "Function":
                return parent
            parent = getattr(parent, "nestedIn", None)
        return None

    def parent_class_name(self, function_scope):
        parent = getattr(function_scope, "nestedIn", None) if function_scope else None
        while parent:
            if getattr(parent, "type", None) == "Class":
                return getattr(parent, "className", None)
            parent = getattr(parent, "nestedIn", None)
        return None

    def scope_function_qname(self, function_scope):
        if not function_scope:
            return UNKNOWN
        cls = self.parent_class_name(function_scope)
        name = getattr(function_scope, "className", UNKNOWN)
        return "%s::%s" % (cls, name) if cls else name

    def lambda_captures(self, token):
        captures = []
        if not token or getattr(token, "str", None) != "[":
            return captures
        current = token.next
        while current and current.str != "]":
            if current.str != ",":
                capture = current.str
                if capture not in captures:
                    captures.append(capture)
            current = current.next
        return captures

    def lambda_parameters(self, token):
        if not token:
            return []
        current = token
        while current and current.str != "(":
            current = current.next
        if not current:
            return []
        depth = 0
        chunks = []
        current = current.next
        while current:
            if current.str == "(":
                depth += 1
            elif current.str == ")":
                if depth == 0:
                    break
                depth -= 1
            chunks.append(current.str)
            current = current.next
        text = " ".join(chunks).strip()
        if not text:
            return []
        return [part.strip() for part in text.split(",") if part.strip()]

    def find_lambda_registration(self, lambda_dict):
        token = getattr(lambda_dict.get("function"), "tokenDef", None)
        if not token:
            return None
        parent_scope = self.parent_function_scope(lambda_dict["scopeObject"])
        if not parent_scope:
            return None
        for root in self.find_scope_root_tokens(parent_scope):
            if not self.subtree_contains_token(root, token):
                continue
            expr = cwu.recursively_visit(root)
            api = self.registration_api(expr)
            if not api:
                continue
            return {
                "registered_by": api,
                "callback_type": self.lambda_callback_type(api),
                "topic": self.extract_topic_string(expr) if api == "create_subscription" else UNKNOWN,
                "expression": expr,
                "source_file": self.core._source_file_for_token(root),
                "line": getattr(root, "linenr", 0),
                "is_ros_callback": api in ("create_subscription", "create_wall_timer", "create_service"),
            }
        return None

    def subtree_contains_token(self, root, target):
        if not root or not target:
            return False
        if root is target or getattr(root, "Id", None) == getattr(target, "Id", None):
            return True
        return self.subtree_contains_token(getattr(root, "astOperand1", None), target) or self.subtree_contains_token(getattr(root, "astOperand2", None), target)

    def registration_api(self, expr):
        for api in (
            "create_subscription",
            "create_wall_timer",
            "create_service",
            "add_on_set_parameters_callback",
            "on_parameter_event",
            "async_send_request",
        ):
            if api in expr:
                if api == "on_parameter_event":
                    return "AsyncParametersClient::on_parameter_event"
                return api
        return None

    def lambda_callback_type(self, api):
        return {
            "create_subscription": "SUBSCRIPTION_LAMBDA",
            "create_wall_timer": "TIMER_LAMBDA",
            "create_service": "SERVICE_LAMBDA",
            "add_on_set_parameters_callback": "PARAMETER_SET_LAMBDA",
            "AsyncParametersClient::on_parameter_event": "PARAMETER_EVENT_LAMBDA",
            "async_send_request": "CLIENT_RESPONSE_LAMBDA",
        }.get(api, "CALLBACK_LIKE_LAMBDA")

    def extract_topic_string(self, expr):
        strings = re.findall(r'"([^"]*)"', expr)
        return strings[0] if strings else UNKNOWN

    def offset_for_token(self, token):
        parent = getattr(token, "astParent", None)
        if parent and parent.str == "[" and parent.astOperand2:
            return cwu.recursively_visit(parent.astOperand2)
        return "0"
