#!/usr/bin/env python3
import json
import sys

actual = json.load(open(sys.argv[1], encoding="utf-8"))
expected = json.load(open(sys.argv[2], encoding="utf-8"))
assert list(actual) == ["nodes", "callbacks", "callbackgroups", "executors", "spins"]
nodes_by_id = {item["id"]: item for item in actual["nodes"]}
groups_by_id = {item["id"]: item for item in actual["callbackgroups"]}
executors_by_id = {item["id"]: item for item in actual["executors"]}
for key, count in expected.get("exact_counts", {}).items():
    assert len(actual[key]) == count, (key, len(actual[key]), count)

for wanted in expected["nodes"]:
    assert any(all(node.get(k) == v for k, v in wanted.items()) for node in actual["nodes"]), wanted
for wanted in expected["callbacks"]:
    matches = [item for item in actual["callbacks"] if item["kind"] == wanted["kind"]]
    assert matches and (not wanted.get("function_resolved") or matches[0]["function"] is not None)
    if "node_name" in wanted:
        assert nodes_by_id[matches[0]["node"]]["name"] == wanted["node_name"]
for wanted in expected["callbackgroups"]:
    matches = [item for item in actual["callbackgroups"] if item["type"] == wanted["type"] and item["implicit"] == wanted["implicit"]]
    assert matches
    if "node_name" in wanted:
        assert nodes_by_id[matches[0]["node"]]["name"] == wanted["node_name"]
for wanted in expected["executors"]:
    matches = [item for item in actual["executors"] if item["type"] == wanted["type"]]
    assert matches
    assert [nodes_by_id[node]["name"] for node in matches[0]["nodes"]] == wanted["node_names"]
for wanted in expected["spins"]:
    matches = [item for item in actual["spins"] if item["kind"] == wanted["kind"]]
    assert matches
    if "executor_type" in wanted:
        assert executors_by_id[matches[0]["executor"]]["type"] == wanted["executor_type"]
    if wanted.get("executor_null"):
        assert matches[0]["executor"] is None
    if "node_name" in wanted:
        assert nodes_by_id[matches[0]["node"]]["name"] == wanted["node_name"]
