# Output contract

The analyzer writes one UTF-8 JSON object after a successful project analysis. Publication uses a sibling temporary file, so a failed Clang pass does not create a partial result.

The root keys are exactly `nodes`, `callbacks`, `callbackgroups`, `executors`, and `spins`. Each source path is relative to `--project-root` when the source is owned by the project and uses forward slashes. Entities are sorted by file, line, and ID; reference arrays are sorted and unique.

IDs are opaque and deterministic. They are derived from the semantic entity kind, an internal stable key such as a Clang USR, and source location. Full USRs, translation-unit identities, include edges, AST nodes, ordinary call edges, aliases, and control-flow facts never appear in the output.

Nullable scalar references use JSON `null`. An unresolved callback target therefore has `"function": null`. A free spin has `"executor": null`; it is associated directly with a node and never causes a virtual executor to be created. Collection references use empty arrays when there are no resolved targets.

The machine-readable contract is `schema/result.schema.json`, which forbids additional root and entity properties.
