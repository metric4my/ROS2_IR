import os


UNKNOWN = "UNKNOWN"


class CallbackAliasNormalizer:
    """Merges duplicate callback ids discovered by different frontends."""

    def __init__(self, frontend, callbacks, lambda_symbol_table=None):
        self.frontend = frontend
        self.callbacks = dict(callbacks or {})
        self.lambda_symbol_table = dict(lambda_symbol_table or {})
        self.alias_map = {}
        self.diagnostics = []

    def normalize(self):
        for alias in list(self.callbacks):
            if not self.is_roscallbax_alias(alias, self.callbacks[alias]):
                continue
            candidates = self.matching_lambda_callbacks(alias, self.callbacks[alias])
            if len(candidates) == 1:
                self.merge_callback(alias, candidates[0])
            elif len(candidates) > 1:
                self.diagnostics.append({
                    "kind": "callback_alias_unresolved",
                    "alias": alias,
                    "candidates": candidates,
                    "reason": "multiple matching lambda callbacks",
                })
            else:
                self.diagnostics.append({
                    "kind": "callback_alias_unresolved",
                    "alias": alias,
                    "candidates": [],
                    "reason": "no matching canonical lambda callback",
                })

        self.apply_aliases_to_execution()
        return {
            "callbacks": self.callbacks,
            "frontend": self.frontend,
            "alias_map": dict(self.alias_map),
            "diagnostics": list(self.diagnostics),
        }

    def is_roscallbax_alias(self, callback_id, callback):
        function = callback.get("function") or {}
        if callback.get("source") == "ROSCALLBAX_GRAPH" and (
            str(callback_id).startswith("{")
            or "[this]" in str(callback_id)
            or function.get("start_line", 0) == 0
            or function.get("scope_id") == UNKNOWN
            or function.get("root_token_id") == UNKNOWN
        ):
            return True
        return False

    def matching_lambda_callbacks(self, alias, alias_callback):
        alias_file = self.normalized_file((alias_callback.get("function") or {}).get("source_file"))
        alias_type = self.normalized_callback_type(alias_callback.get("callback_type"))
        alias_topic = alias_callback.get("topic")
        candidates = []
        for callback_id, callback in self.callbacks.items():
            if callback_id == alias:
                continue
            if not self.is_canonical_lambda(callback_id, callback):
                continue
            function = callback.get("function") or {}
            if alias_file and self.normalized_file(function.get("source_file")) != alias_file:
                continue
            if alias_type and self.normalized_callback_type(callback.get("callback_type")) != alias_type:
                continue
            candidate_topic = callback.get("topic")
            if self.known(alias_topic) and self.known(candidate_topic) and alias_topic != candidate_topic:
                continue
            candidates.append(callback_id)
        return candidates

    def is_canonical_lambda(self, callback_id, callback):
        function = callback.get("function") or {}
        return (
            callback_id in self.lambda_symbol_table
            or callback.get("entry_origin") == "LAMBDA_EXTRACTOR"
            or bool(function.get("is_lambda"))
            or "<lambda@" in str(callback_id)
        )

    def merge_callback(self, alias, canonical):
        alias_callback = self.callbacks.get(alias, {})
        canonical_callback = self.callbacks.get(canonical, {})
        merged = dict(canonical_callback)
        for field in ("node", "callback_group", "executor"):
            if not self.known(merged.get(field)) and self.known(alias_callback.get(field)):
                merged[field] = alias_callback.get(field)
        aliases = list(merged.get("aliases", []))
        if alias not in aliases:
            aliases.append(alias)
        merged["aliases"] = aliases
        sources = list(merged.get("sources", []))
        for source in (
            merged.get("entry_origin"),
            merged.get("source"),
            alias_callback.get("entry_origin"),
            alias_callback.get("source"),
        ):
            if self.known(source) and source not in sources:
                sources.append(source)
        merged["sources"] = sources
        merged["callback_id"] = canonical
        merged["name"] = canonical
        self.callbacks[canonical] = merged
        self.callbacks.pop(alias, None)
        self.alias_map[alias] = canonical

    def apply_aliases_to_execution(self):
        execution = self.frontend.get("execution", {})
        for group in execution.get("callback_groups", {}).values():
            group["callbacks"] = self.rewrite_id_list(group.get("callbacks", []))
        for edge in execution.get("edges", []):
            edge["from"] = self.canonical_id(edge.get("from"))
            edge["to"] = self.canonical_id(edge.get("to"))
        execution["edges"] = self.dedupe_edges(execution.get("edges", []))

    def rewrite_id_list(self, values):
        rewritten = []
        for value in values or []:
            canonical = self.canonical_id(value)
            if canonical not in rewritten:
                rewritten.append(canonical)
        return rewritten

    def dedupe_edges(self, edges):
        deduped = []
        seen = set()
        for edge in edges:
            key = tuple(sorted(edge.items()))
            if key in seen:
                continue
            seen.add(key)
            deduped.append(edge)
        return deduped

    def canonical_id(self, callback_id):
        return self.alias_map.get(callback_id, callback_id)

    def normalized_callback_type(self, value):
        text = str(value or "").upper()
        if "SUB" in text:
            return "SUBSCRIPTION"
        if "TIMER" in text:
            return "TIMER"
        if "SERVICE" in text:
            return "SERVICE"
        if "CLIENT" in text or "FUTURE" in text:
            return "CLIENT"
        if "PARAMETER" in text:
            return "PARAMETER"
        return text

    def normalized_file(self, path):
        if not self.known(path):
            return ""
        return os.path.normcase(os.path.abspath(str(path).replace("\\", os.sep).replace("/", os.sep)))

    def known(self, value):
        return value not in (None, "", UNKNOWN)


def canonicalize_memory_accesses(memory_accesses, alias_map, diagnostics=None):
    diagnostics = diagnostics if diagnostics is not None else []
    rewritten = []
    for access in memory_accesses:
        updated = dict(access)
        old_callback = updated.get("callback")
        updated["callback"] = alias_map.get(old_callback, old_callback)
        updated["call_stack"] = [alias_map.get(item, item) for item in updated.get("call_stack", [])]
        rewritten.append((access, updated))

    deduped = []
    seen = {}
    for original, access in rewritten:
        key = (
            access.get("callback"),
            normalized_path(access.get("source_file")),
            access.get("line"),
            access.get("column"),
            access.get("object"),
            access.get("access_type"),
            normalized_expr(access.get("expression")),
        )
        previous_index = seen.get(key)
        if previous_index is None:
            seen[key] = len(deduped)
            deduped.append(access)
            continue
        previous = deduped[previous_index]
        if original.get("callback") in alias_map:
            diagnostics.append({
                "kind": "duplicate_access_removed",
                "alias": original.get("callback"),
                "canonical": access.get("callback"),
                "line": access.get("line"),
                "object": access.get("object"),
            })
            continue
        if previous.get("callback") in alias_map:
            deduped[previous_index] = access
    return deduped


def normalized_path(path):
    if not path:
        return ""
    return os.path.normcase(os.path.abspath(str(path).replace("\\", os.sep).replace("/", os.sep)))


def normalized_expr(expr):
    return "".join(str(expr or "").split())
