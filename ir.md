# Lowered IR

Working plan; update as the implementation progresses.

- **Lower Lua semantics once.** Add explicit values, bindings, control flow, calls, table reads/writes and iterator calls. Preserve evaluation order and multiple-result behavior. Different syntax with the same behavior should use the same operations.
- **Move escape analysis onto those operations.** Keep allocation identity separate from expression identity, model retained keys and values, and verify every object assigned to a storage cell. Add regressions for the five reported escapes before replacing the AST walker.
- **Stop recovering facts from generated C.** Track operand provenance, declarations, local storage and coroutine-frame fields structurally. Remove the regex-based declaration recognition, identifier rewriting and expression-string inspection.
- **Make parsing boundaries explicit.** Replace ad hoc API-metadata matching with a small structured parser; keep actual source-language lexing distinct from inspecting compiler output.
- **Validate and extend.** Run the compiler/runtime suite, real-cart tests and ESP checks. Track remaining AST consumers so types, effects and code generation can progressively share the lowered representation.

Current state: escape analysis consumes the lowered operations and control-flow blocks. The reported escapes have regressions. C locals/frame fields and operand provenance are explicit; the compiler's generated-C parsing and API-metadata regexes are gone. Validation passes: the full suite, console API checks, sanitized real-cart runs, ESP builds and hardware smoke test, profiler tests, and comparison against the pre-refactor binaries.

Remaining migration: types, effects and the C backend's semantic traversal still consume the source AST. The separate ESP profiler still instruments C text; replacing that with a compiler instrumentation interface remains follow-up work.
