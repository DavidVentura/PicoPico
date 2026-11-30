# Lowered IR

Working plan; update as the implementation progresses.

- **Lower Lua semantics once.** Add explicit values, bindings, control flow, calls, table reads/writes and iterator calls. Preserve evaluation order and multiple-result behavior. Different syntax with the same behavior should use the same operations.
- **Move escape analysis onto those operations.** Keep allocation identity separate from expression identity, model retained keys and values, and verify every object assigned to a storage cell. Add regressions for the five reported escapes before replacing the AST walker.
- **Stop recovering facts from generated C.** Track operand provenance, declarations, local storage and coroutine-frame fields structurally. Remove the regex-based declaration recognition, identifier rewriting and expression-string inspection.
- **Make parsing boundaries explicit.** Replace ad hoc API-metadata matching with a small structured parser; keep actual source-language lexing distinct from inspecting compiler output.
- **Share facts across passes.** Move scalar types, branch narrowing and call/global/field summaries onto the lowered representation. Extend the existing type lattice to table shapes and field types, then migrate effects and C generation.

Current state: escape analysis and scalar type inference consume the same lowered operations and control-flow blocks. Type inference tracks individual values, branch guards, assignment lifetimes, argument/result bundles, global initialization and existing field summaries. C locals/frame fields and operand provenance are explicit; the compiler's generated-C parsing and API-metadata regexes are gone. Regression coverage includes the reported escapes, stale guards and mixed numeric/reference multiple results. Validation passes: the full compiler suite, sanitized real-cart runs, console API checks, profiler tests and LX6 cart compilation/linking with a comparison against the previous binaries.

Remaining migration: effects, result-count discovery, function escape discovery and the C backend's semantic traversal still consume the source AST. Expression effect queries also remain on that path. Table shapes and field types have not yet been added to the type lattice. The separate ESP profiler still instruments C text; replacing that with a compiler instrumentation interface remains follow-up work.
