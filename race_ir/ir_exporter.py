import json
import os
import re
from enum import Enum


def json_safe_value(value):
    if isinstance(value, Enum):
        return value.name
    if isinstance(value, dict):
        return {str(k): json_safe_value(v) for k, v in value.items()}
    if isinstance(value, (list, tuple, set)):
        return [json_safe_value(v) for v in value]
    if isinstance(value, (str, int, float, bool)) or value is None:
        return value
    return str(value)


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


class RaceIRFileExporter:
    """Writes RaceIR JSON to disk."""

    def __init__(self, output_dir):
        self.output_dir = output_dir

    def export(self, ir, file_group_name):
        os.makedirs(self.output_dir, exist_ok=True)
        out_path = os.path.join(self.output_dir, "race_ir_%s.json" % safe_name(file_group_name))
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(json_safe_value(ir), fp, indent=2, sort_keys=True)
        return out_path
