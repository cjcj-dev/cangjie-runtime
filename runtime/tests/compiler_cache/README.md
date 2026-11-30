# Native compiler cache regression

Run `node native.mjs <runtime-source> <private-work> [representative|relative|all]`
inside an allocated Linux x64 build slot, with core dumps disabled. Node 20+,
zx, CMake 3.19+, Ninja and native clang are required. The source tree must
contain its fixed bounds-checking dependency. Install zx in a private ancestor
directory of both the runner and work directory; no shared SDK is required.

The runner configures the normal runtime graph, including the configure-time
CJThread build/install, and compiles real boundscheck C and cangjie-runtime C++
objects through that graph. It preserves native configure checks and object
dependencies. It does not link/publish the entire runtime or run GC/language
gates. The test-owned launcher records each actual compiler result and never
substitutes fabricated output. Each assertion prints `ASSERT_RAN`, including
successful assertions. Child commands, raw logs, compiler calls and object
hashes are retained under the work directory; `result.json` distinguishes
configure, compile and expected configure rejection.

The input matrix covers auto discovery and repeated configuration, bare names,
absolute/relative paths, paths containing spaces, legacy FILEPATH/NOTFOUND
entries, missing names/paths, non-executable files, directories, false-like
names, lists, disable and independently supplied launchers, replacement inputs
and a stale previously valid path. Relative paths are evaluated against the
directory from which CMake is invoked when supplied, even when source and build
directories are elsewhere. The requested path is then retained as an absolute
input and revalidated on subsequent configurations, including the native
`rebuild_cache` target's invocation from the build directory. Empty input
requests automatic discovery. Disabling this
feature leaves independently supplied CMake launchers in effect.

Fault injection belongs in the product CMake resolver/launcher assignment or
CJThread launcher forwarding, followed by the same runner. A successful
configure and actual compilation are prerequisites for launcher assertions;
an earlier error is reported separately and cannot count as a target red arm.
Set `CJ_CACHE_TEST_FAULT=1` only for an authorized product cut: assertions keep
their original predicates and remain failed, while unrelated cases continue
to expose the cut's scope. Ordinary assertion failures stop dependent cases.

The extended matrix also checks a bare name with relative PATH directories,
source-directory competition, directory order and leading/middle/trailing empty
PATH entries (the invocation directory), sccache-only/no-cache automatic
discovery and an existing executable named OFF. `path` and `path-competition`
select the authorized A1 reproduction/early compilation inputs. The source-bin
competition fixture is temporary and removed on completion.
