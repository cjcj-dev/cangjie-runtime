# Segmented native fixture ownership

Fresh segmented language execution consumes a native fixture in the gate's
current `GC_UNIT_OUT`, including when only the C++ completion stamp was cached.
`run_standalone.sh` with `GC_UNIT_BUILD_ONLY=1` produces the existing native
target and performs its binding/registration checks; it does not run the C++
suite. Fresh `all` reuses its native build. `defer` and complete language-cache
paths do not execute the language/native-window consumers again.

The standalone entry records both `test-artifacts.sha256` and
`main-build-recipe.json` for regular and build-only invocations. These contain
the just-linked artifacts and actual compiler arguments, not SDK admission
policy. Before a native window starts, the segmented runner checks the ELF,
selected product pair and effective macro shape against those facts. A new
invocation refuses unexpected fixture inputs instead of overwriting them.
`construct` does not require the native fixture.

Full and young windows retain their real native tests and OTHER_VM assertions.
Each has its own completion tally so its filtered count cannot replace the
gate's C++-suite tally. Their success does not certify a managed-stack
initialization window.

`test_segmented_fixture_gate.mjs` executes the real gate and segmented scripts
with explicit controlled dependencies. Its small native ELF reads a value
written by the controlled producer in the current OUT; it performs no GC and
its language stand-in is not a Cangjie compilation. It executes the candidate
standalone recipe-emission command through that controlled target boundary.
Run it only in the authorized private kkk2 lane, with `HARNESS_SOURCE` pointing
to the candidate source and `HARNESS_EVIDENCE_ROOT` to retained evidence.
Passing this apparatus does not qualify a runtime SO, language SDK or platform.
