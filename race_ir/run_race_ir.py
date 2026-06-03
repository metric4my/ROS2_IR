#!/usr/bin/env python
"""External runner for ROSCallBaX + Race IR export.

Keep this file outside the ROSCallBaX paper artifact. It invokes the original
ROSCallBaX entry point and lets graph_collector load the exporter from this
external race_ir directory.
"""

import argparse
import os
import subprocess
import sys


THIS_DIR = os.path.dirname(os.path.abspath(__file__))
OUTPUT_ROOT = os.path.abspath(os.path.join(THIS_DIR, ".."))
DEFAULT_ROSCALLBAX_ROOT = os.path.join(THIS_DIR, "vendor_roscallbax")
DEFAULT_NO_DISPLAY_GRAPH = True


def remove_dump_for_target(target):
    if os.path.isfile(target):
        dump_path = target + ".dump"
        if os.path.exists(dump_path):
            os.remove(dump_path)
            print("[RaceIR runner] removed stale dump: %s" % dump_path)
        return

    if os.path.isdir(target):
        removed = 0
        for root, _, files in os.walk(target):
            for name in files:
                if name.endswith(".dump"):
                    os.remove(os.path.join(root, name))
                    removed += 1
        print("[RaceIR runner] removed %d dump files under %s" % (removed, target))


def main():
    parser = argparse.ArgumentParser(
        description="Run ROSCallBaX and export Race-Oriented ROS2 IR JSON files."
    )
    parser.add_argument("target", help="C++ source file or ROS project directory to analyze")
    parser.add_argument(
        "--roscallbax-root",
        default=DEFAULT_ROSCALLBAX_ROOT,
        help="Path to vendored ROSCallBaX src modules or ROSCallBaX_Tool_FSE2025",
    )
    parser.add_argument(
        "--force-dump",
        action="store_true",
        help="Delete existing .dump files before running, useful after editing C++ code",
    )
    parser.add_argument(
        "--no-display-graph",
        action="store_true",
        default=DEFAULT_NO_DISPLAY_GRAPH,
        help="Pass --display_graph false to ROSCallBaX. This is the default.",
    )
    parser.add_argument(
        "--display-graph",
        action="store_true",
        help="Enable ROSCallBaX graph image generation for debugging.",
    )
    args = parser.parse_args()

    target = os.path.abspath(args.target)
    roscallbax_root = os.path.abspath(args.roscallbax_root)
    entry = os.path.join(roscallbax_root, "roscbexec.py")
    if not os.path.exists(entry):
        entry = os.path.join(roscallbax_root, "src", "roscbexec.py")

    if not os.path.exists(entry):
        raise SystemExit("Cannot find ROSCallBaX entry point: %s" % entry)
    if not os.path.exists(target):
        raise SystemExit("Target does not exist: %s" % target)

    if args.force_dump:
        remove_dump_for_target(target)

    os.makedirs(OUTPUT_ROOT, exist_ok=True)
    cmd = [sys.executable, entry, target]
    if args.no_display_graph and not args.display_graph:
        cmd.extend(["--display_graph", "false"])

    print("[RaceIR runner] ROSCallBaX root: %s" % roscallbax_root)
    print("[RaceIR runner] target: %s" % target)
    print("[RaceIR runner] IR output: %s" % OUTPUT_ROOT)
    return subprocess.call(cmd, cwd=roscallbax_root)


if __name__ == "__main__":
    raise SystemExit(main())
