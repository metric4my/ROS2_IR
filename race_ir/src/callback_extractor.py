import re

import cpp_walker_utils as cwu


UNKNOWN = "UNKNOWN"


class CallbackExtractor:
    """Extracts graph callbacks, callback-like entries, and member functions."""

    def __init__(self, legacy_core, frontend_data):
        self.core = legacy_core
        self.frontend_data = frontend_data

    def extract(self):
        callbacks = dict(self.frontend_data.get("callbacks", {}))
        callback_like_entries = {}
        member_functions = {}
        diagnostics = []
        function_index = self.core._build_function_index()
        registrations = self.discover_registered_callbacks(function_index, diagnostics)
        for callback_id, callback in callbacks.items():
            function_dict = self.core._find_function_dict(callback_id, function_index)
            callback["function"] = self.core._function_ir(callback_id, function_dict)
            registration = registrations.get(callback_id)
            if registration:
                callback.update({
                    "callback_type": registration["callback_type"],
                    "registered_by": registration["registered_by"],
                    "registered_from": registration["registered_from"],
                    "entry_origin": callback.get("entry_origin") or "CALLBACK_REGISTRATION_EXTRACTOR",
                    "discovery": registration,
                })

        callback_like = self.discover_callback_like_functions(function_index, registrations)
        for qname, function_dict in sorted(function_index["by_name"].items()):
            function = function_dict.get("function")
            if not function or qname != self.core._qualified_function_name(function):
                continue
            if qname in callbacks:
                continue
            discovery = callback_like.get(qname)
            if discovery:
                callback_like_entries[qname] = {
                    "callback_id": qname,
                    "name": qname,
                    "callback_type": discovery.get("callback_type", "CALLBACK_LIKE"),
                    "node": UNKNOWN,
                    "callback_group": UNKNOWN,
                    "executor": UNKNOWN,
                    "function": self.core._function_ir(qname, function_dict),
                    "precision": "PRECISE",
                    "entry_origin": "CALLBACK_REGISTRATION_EXTRACTOR",
                    "registered_by": discovery.get("registered_by", discovery.get("api", UNKNOWN)),
                    "registered_from": discovery.get("registered_from", UNKNOWN),
                    "discovery": discovery,
                }
                continue

            if not self.is_user_member_function(function_dict):
                continue

            has_shared_relevant_access = self.function_has_shared_relevant_access(function_dict)

            if not has_shared_relevant_access:
                continue

            member_functions[qname] = {
                "callback_id": qname,
                "name": qname,
                "entry_type": "MEMBER_FUNCTION",
                "node": UNKNOWN,
                "callback_group": UNKNOWN,
                "executor": UNKNOWN,
                "function": self.core._function_ir(qname, function_dict),
                "precision": "PRECISE",
                "entry_origin": "HEADER_LEVEL_EXTRACTOR",
                "discovery": {
                    "kind": "USER_DEFINED_MEMBER_FUNCTION",
                    "evidence": "member/global/static/pointer-field access in user-defined member function",
                },
            }

        return {
            "callbacks": callbacks,
            "callback_like_entries": callback_like_entries,
            "member_functions": member_functions,
            "diagnostics": diagnostics,
        }

    def analysis_entries(self, callbacks, callback_like_entries, member_functions):
        entries = {}
        entries.update(member_functions)
        entries.update(callback_like_entries)
        entries.update(callbacks)
        return entries

    def discover_callback_like_functions(self, function_index, registrations=None):
        discovered = dict(registrations or {})
        patterns = ("registerCallback", "waitForTransform", "async_send_request")
        for function_dict in function_index["by_id"].values():
            for root in function_dict.get("root_tokens", []):
                expr = cwu.recursively_visit(root)
                if not any(pattern in expr for pattern in patterns):
                    continue
                for qname in self.extract_member_function_refs(expr, function_index):
                    discovered.setdefault(qname, {
                        "kind": "CALLBACK_LIKE",
                        "api": self.callback_like_api(expr),
                        "registered_from": self.core._qualified_function_name(function_dict.get("function")),
                        "source_file": self.core._source_file_for_token(root),
                        "line": getattr(root, "linenr", 0),
                        "expression": expr,
                        "registered_by": self.callback_like_api(expr),
                        "callback_type": "CALLBACK_LIKE",
                    })
        return discovered

    def discover_registered_callbacks(self, function_index, diagnostics):
        discovered = {}
        for function_dict in function_index["by_id"].values():
            registered_from = self.core._qualified_function_name(function_dict.get("function"))
            for root in function_dict.get("root_tokens", []):
                expr = cwu.recursively_visit(root)
                api = self.registration_api(expr)
                if not api:
                    continue
                refs = self.resolve_callback_refs(expr, api, function_index)
                if not refs:
                    if "{()[" in expr or "{()[" in expr.replace(" ", ""):
                        continue
                    diagnostics.append({
                        "kind": "callback_registration_unresolved",
                        "registered_by": api,
                        "registered_from": registered_from,
                        "reason": "callback argument could not be resolved",
                        "source_file": self.core._source_file_for_token(root),
                        "line": getattr(root, "linenr", 0),
                        "expression": expr,
                    })
                    continue
                for callback_id, ref_kind in refs:
                    discovered.setdefault(callback_id, {
                        "kind": "CALLBACK_REGISTRATION",
                        "api": api,
                        "registered_by": api,
                        "registered_from": registered_from,
                        "callback_type": self.callback_type_for(api, ref_kind),
                        "callback_ref_kind": ref_kind,
                        "source_file": self.core._source_file_for_token(root),
                        "line": getattr(root, "linenr", 0),
                        "expression": expr,
                    })
        return discovered

    def registration_api(self, expr):
        if "add_on_set_parameters_callback" in expr:
            return "add_on_set_parameters_callback"
        if "AsyncParametersClient" in expr and "on_parameter_event" in expr:
            return "AsyncParametersClient::on_parameter_event"
        for api in ("create_subscription", "create_wall_timer", "create_service"):
            if api in expr:
                return api
        return None

    def resolve_callback_refs(self, expr, api, function_index):
        bind_refs = self.extract_member_function_refs(expr, function_index)
        if bind_refs:
            return [(ref, "MEMBER") for ref in bind_refs]
        free_refs = self.extract_free_function_refs(expr, api, function_index)
        return [(ref, "FUNCTION") for ref in free_refs]

    def extract_free_function_refs(self, expr, api, function_index):
        refs = []
        for candidate in self.callback_argument_candidates(expr):
            if candidate in function_index["by_name"] and "::" not in candidate:
                refs.append(candidate)
        return refs

    def callback_argument_candidates(self, expr):
        cleaned = re.sub(r'"[^"]*"', "", expr)
        names = re.findall(r"\b([A-Za-z_][A-Za-z0-9_]*)\b", cleaned)
        ignored = {
            "this", "std", "bind", "placeholders", "_1", "_2", "_3",
            "create_subscription", "create_wall_timer", "create_service",
            "add_on_set_parameters_callback", "on_parameter_event",
            "rclcpp", "AsyncParametersClient",
        }
        return [name for name in reversed(names) if name not in ignored and not name.startswith("_")]

    def callback_type_for(self, api, ref_kind):
        table = {
            ("create_subscription", "MEMBER"): "SUBSCRIPTION_MEMBER",
            ("create_subscription", "FUNCTION"): "SUBSCRIPTION_FUNCTION",
            ("create_wall_timer", "MEMBER"): "TIMER_MEMBER",
            ("create_wall_timer", "FUNCTION"): "TIMER_FUNCTION",
            ("create_service", "MEMBER"): "SERVICE_MEMBER",
            ("create_service", "FUNCTION"): "SERVICE_FUNCTION",
            ("add_on_set_parameters_callback", "MEMBER"): "PARAMETER_SET_CALLBACK",
            ("add_on_set_parameters_callback", "FUNCTION"): "PARAMETER_SET_CALLBACK",
            ("AsyncParametersClient::on_parameter_event", "MEMBER"): "PARAMETER_EVENT_CALLBACK",
            ("AsyncParametersClient::on_parameter_event", "FUNCTION"): "PARAMETER_EVENT_CALLBACK",
        }
        return table.get((api, ref_kind), "CALLBACK_LIKE")

    def extract_member_function_refs(self, expr, function_index):
        refs = []
        for cls, method in re.findall(r"&?\s*([A-Za-z_][A-Za-z0-9_:]*)::([A-Za-z_][A-Za-z0-9_]*)", expr):
            cls = cls.split("::")[-1]
            qname = "%s::%s" % (cls, method)
            if qname in function_index["by_name"]:
                refs.append(qname)
        return refs

    def callback_like_api(self, expr):
        if "waitForTransform" in expr:
            return "waitForTransform"
        if "registerCallback" in expr:
            return "registerCallback"
        if "async_send_request" in expr:
            return "async_send_request"
        if "std::bind" in expr or "bind(" in expr:
            return "std::bind"
        return UNKNOWN

    def is_user_member_function(self, function_dict):
        function = function_dict.get("function")
        if not bool(self.core._class_name_for_function(function)) or not self.core._is_user_source_token(function_dict.get("tokenStart")):
            return False
        cls = self.core._class_name_for_function(function)
        name = getattr(function, "name", "")
        return name not in (cls, "~%s" % cls)

    def function_has_shared_relevant_access(self, function_dict):
        for root in function_dict.get("root_tokens", []):
            if not self.core._root_belongs_to_entry(root, function_dict):
                continue
            for token, _access_type in self.core._collect_access_tokens(root):
                var = getattr(token, "variable", None)
                if not var:
                    continue
                _name, kind, _precision = self.core._normalize_base(token, var)
                if kind != "LOCAL":
                    return True
        return False
