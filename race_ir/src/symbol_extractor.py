import os

import cpp_walker_utils as cwu


UNKNOWN = "UNKNOWN"


class SymbolExtractor:
    """Builds plain C++ class/function symbol tables from cppcheck dump data."""

    def __init__(
        self,
        graph_collector,
        graph_helper=None,
        target=None,
        source_files=None,
        lambda_function_index=None,
    ):
        if graph_helper is None and hasattr(graph_collector, "gc"):
            legacy_core = graph_collector
            graph_collector = legacy_core.gc
            graph_helper = legacy_core.gh
            target = legacy_core.target
            source_files = legacy_core.source_files
            lambda_function_index = legacy_core.lambda_function_index

        self.gc = graph_collector
        self.gh = graph_helper
        self.target = target
        self.source_files = list(source_files or [])
        self.lambda_function_index = dict(lambda_function_index or {})

    def extract(self):
        class_symbol_table, function_symbol_table = self._build_cpp_symbol_tables()
        function_index = self.build_function_index()
        return {
            "class_symbol_table": class_symbol_table,
            "function_symbol_table": function_symbol_table,
            "function_index": function_index,
        }

    def _build_cpp_symbol_tables(self):
        classes = {}
        functions = {}
        for config in getattr(self.gc, "configurations", []):
            for var in getattr(config, "variables", []):
                scope = getattr(var, "scope", None)
                if not scope or getattr(scope, "type", None) != "Class":
                    continue
                access = getattr(var, "access", "")
                if access not in ("Private", "Protected", "Public"):
                    continue
                class_name = getattr(scope, "className", None) or UNKNOWN
                name_token = getattr(var, "nameToken", None)
                field_name = getattr(name_token, "str", UNKNOWN)
                field_type = self.variable_type(var)
                classes.setdefault(class_name, {"fields": {}, "mutexes": []})
                classes[class_name]["fields"][field_name] = {
                    "name": field_name,
                    "type": field_type,
                    "access": access,
                    "is_mutex": self.is_mutex_type(field_type),
                    "scope_id": getattr(scope, "Id", UNKNOWN),
                }
                if self.is_mutex_type(field_type) and field_name not in classes[class_name]["mutexes"]:
                    classes[class_name]["mutexes"].append(field_name)

        for analysis_dict in getattr(self.gc, "all_sorted_analysis_dicts", []):
            for function_dict in analysis_dict.values():
                function = function_dict.get("function")
                if not function:
                    continue
                qname = self.qualified_function_name(function)
                cls = self.class_name_for_function(function)
                functions[qname] = {
                    "qualified_name": qname,
                    "class_name": cls or UNKNOWN,
                    "function_name": function.name,
                    "source_file": self.source_file_for_token(function_dict.get("tokenStart")),
                    "start_line": getattr(function_dict.get("tokenStart"), "linenr", 0),
                    "end_line": getattr(function_dict.get("tokenEnd"), "linenr", 0),
                    "scope_id": function_dict.get("scopeObject").Id if function_dict.get("scopeObject") else UNKNOWN,
                    "is_member_function": bool(cls),
                    "is_user_defined": self.is_user_source_token(function_dict.get("tokenStart")),
                }

        return classes, functions

    def build_function_index(self):
        index = {"by_id": {}, "by_name": {}}
        for analysis_dict in getattr(self.gc, "all_sorted_analysis_dicts", []):
            for function_dict in analysis_dict.values():
                function = function_dict.get("function")
                if not function:
                    continue
                qname = self.qualified_function_name(function)
                index["by_id"][function.Id] = function_dict
                index["by_name"].setdefault(qname, function_dict)
                index["by_name"].setdefault(function.name, function_dict)
        for lambda_id, function_dict in self.lambda_function_index.items():
            function = function_dict.get("function")
            if function:
                index["by_id"][function.Id] = function_dict
            index["by_name"][lambda_id] = function_dict
        return index

    def find_function_dict(self, cb_id, function_index):
        for cb_dict in getattr(self.gh, "cb_dict_list", []):
            cb = cb_dict.get(cb_id)
            if cb and cb[0] and cb[0].Id in function_index["by_id"]:
                return function_index["by_id"][cb[0].Id]
            if cb and cb[1] in function_index["by_name"]:
                return function_index["by_name"][cb[1]]
        return function_index["by_name"].get(cb_id) or function_index["by_name"].get(cb_id.split("::")[-1])

    def function_ir(self, cb_id, function_dict):
        if not function_dict:
            return {
                "qualified_name": cb_id,
                "class_name": self.class_name_from_qualified(cb_id),
                "function_name": cb_id.split("::")[-1],
                "source_file": self._first(self.source_files) or UNKNOWN,
                "start_line": 0,
                "end_line": 0,
                "root_token_id": UNKNOWN,
                "scope_id": UNKNOWN,
                "is_method": "::" in cb_id,
                "is_lambda": "<lambda>" in cb_id.lower(),
            }

        if function_dict.get("is_lambda"):
            info = function_dict.get("lambda_info", {})
            return {
                "qualified_name": info.get("lambda_id", cb_id),
                "class_name": info.get("parent_class", UNKNOWN),
                "function_name": "<lambda@%s>" % info.get("start_line", 0),
                "source_file": info.get("source_file", UNKNOWN),
                "start_line": info.get("start_line", 0),
                "end_line": info.get("end_line", 0),
                "root_token_id": getattr(function_dict.get("tokenStart"), "Id", UNKNOWN),
                "scope_id": info.get("scope_id", UNKNOWN),
                "is_method": False,
                "is_lambda": True,
                "parent_function": info.get("parent_function", UNKNOWN),
                "capture_list": info.get("capture_list", []),
                "parameters": info.get("parameters", []),
            }

        function = function_dict.get("function")
        token_start = function_dict.get("tokenStart")
        token_end = function_dict.get("tokenEnd")
        qname = self.qualified_function_name(function) if function else function_dict.get("name", cb_id)
        return {
            "qualified_name": qname,
            "class_name": self.class_name_for_function(function),
            "function_name": function.name if function else function_dict.get("name", cb_id),
            "source_file": self.source_file_for_token(token_start),
            "start_line": getattr(token_start, "linenr", 0) or function_dict.get("linenr", 0),
            "end_line": getattr(token_end, "linenr", 0),
            "root_token_id": getattr(token_start, "Id", UNKNOWN),
            "scope_id": function_dict.get("scopeObject").Id if function_dict.get("scopeObject") else UNKNOWN,
            "is_method": bool(self.class_name_for_function(function)),
            "is_lambda": bool(getattr(function, "type", None) == "Lambda" or function_dict.get("is_lambda")),
        }

    def is_mutex_type(self, type_name):
        text = str(type_name or "")
        return "mutex" in text or "Lock" in text

    def qualified_function_name(self, function):
        if not function:
            return UNKNOWN
        cls = self.class_name_for_function(function)
        return ("%s::%s" % (cls, function.name)) if cls else function.name

    def class_name_for_function(self, function):
        if not function or not getattr(function, "tokenDef", None):
            return None
        token = function.tokenDef
        if token.scope and token.scope.type == "Class":
            return token.scope.className
        if token.scope and token.scope.nestedIn and token.scope.nestedIn.type == "Class":
            return token.scope.nestedIn.className
        return None

    def class_name_from_qualified(self, name):
        return name.rsplit("::", 1)[0] if "::" in name else UNKNOWN

    def variable_type(self, var):
        try:
            return cwu.find_variable_type(var)
        except Exception:
            return UNKNOWN

    def source_file_for_token(self, token):
        if token and getattr(token, "file", None):
            return str(token.file)
        return self._first(self.source_files) or UNKNOWN

    def is_user_source_token(self, token):
        if not token:
            return False
        token_file = os.path.normcase(os.path.abspath(str(getattr(token, "file", ""))))
        if not token_file:
            return False
        source_files = [os.path.normcase(os.path.abspath(path)) for path in self.source_files]
        if source_files and token_file in source_files:
            return True
        if source_files:
            source_dirs = {os.path.dirname(path) for path in source_files}
            return any(token_file.startswith(source_dir + os.sep) for source_dir in source_dirs)
        target = os.path.normcase(os.path.abspath(self.target)) if self.target else ""
        if target and os.path.isdir(target):
            return token_file.startswith(target + os.sep)
        return bool(target and token_file == target)

    def unknown_source(self):
        return {"file": UNKNOWN, "line": 0}

    def _first(self, values):
        return values[0] if values else None
