import re

import cpp_walker_utils as cwu


UNKNOWN = "UNKNOWN"


class LocksetExtractor:
    """Tracks lock/unlock events and RAII lock scopes without changing old semantics."""

    def __init__(self, legacy_core):
        self.core = legacy_core

    def extract(self):
        return {"locksets": self.core.locksets}

    def expire_scope_locks(self, root, lock_state, scoped_lock_ends):
        line = getattr(root, "linenr", 0)
        expired = [lock for lock, end_line in scoped_lock_ends.items() if end_line and line > end_line]
        for lock in expired:
            if lock in lock_state:
                lock_state.remove(lock)
            scoped_lock_ends.pop(lock, None)

    def update_locks_before_access(self, root, lock_state, scoped_lock_ends=None):
        expr = cwu.recursively_visit(root)
        lock_name = None
        is_scoped_lock = "lock_guard" in expr or "unique_lock" in expr or self.is_cppcheck_scoped_lock_expr(expr)
        if is_scoped_lock:
            lock_name = self.extract_lock_argument(expr)
        elif ".lock()" in expr or "->lock()" in expr:
            lock_name = expr.split(".lock()")[0].split("->lock()")[0]
        if lock_name:
            lock_name = self.normalize_lock_name(lock_name)
            if lock_name not in lock_state:
                lock_state.append(lock_name)
            if scoped_lock_ends is not None and is_scoped_lock:
                end_line = self.scope_end_line(root)
                if end_line:
                    scoped_lock_ends[lock_name] = end_line

    def update_unlocks_after_access(self, root, lock_state):
        expr = cwu.recursively_visit(root)
        if ".unlock()" not in expr and "->unlock()" not in expr:
            return
        lock_name = expr.split(".unlock()")[0].split("->unlock()")[0]
        lock_name = self.normalize_lock_name(lock_name)
        if lock_name in lock_state:
            lock_state.remove(lock_name)

    def lockset_for_access(self, lock_state):
        locks = sorted(set(lock_state))
        return {"may_lockset": locks, "must_lockset": locks}

    def extract_lock_scopes(self, token):
        end_line = self.scope_end_line(token)
        return [{"end_line": end_line}] if end_line else []

    def scope_end_line(self, token):
        block_end = self.nearest_enclosing_block_end_line(token)
        if block_end:
            return block_end
        scope = getattr(token, "scope", None)
        end = getattr(scope, "bodyEnd", None)
        return getattr(end, "linenr", 0) if end else 0

    def is_cppcheck_scoped_lock_expr(self, expr):
        if expr.startswith("lock(") or expr.startswith("std::lock("):
            return True
        if not re.match(r"^std::[A-Za-z_][A-Za-z0-9_]*\(", expr):
            return False
        lock_arg = self.extract_lock_argument(expr) or ""
        return "mutex" in lock_arg or "lock" in lock_arg

    def nearest_enclosing_block_end_line(self, token):
        current = token
        token_line = getattr(token, "linenr", 0)
        while current:
            if getattr(current, "str", None) == "{":
                linked = getattr(current, "link", None)
                end_line = getattr(linked, "linenr", 0) if linked else 0
                if end_line and end_line >= token_line:
                    return end_line
            current = getattr(current, "previous", None)
        return 0

    def extract_lock_argument(self, expr):
        match = re.search(r"\(([^()]*)\)", expr)
        if not match:
            return None
        args = [arg.strip() for arg in match.group(1).split(",") if arg.strip()]
        return args[-1] if args else None

    def normalize_lock_name(self, name):
        name = name.strip().replace("->", ".")
        if name.startswith("this."):
            return name
        if name.endswith("_"):
            return "this.%s" % name
        return name or UNKNOWN
