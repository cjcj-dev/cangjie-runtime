# v0.0.9 stdlib backport and Wave 3 measurements

The review used `feat/009` at `050fa7bf70` and the fetched `upstream/main` at `268d60fe66`. The requested path-filtered range contains **209 first-parent merges** from November 13 through December 26, 2026. Of these, 39 fall on December 21–28. The table covers the full range. It records **14 ported, 190 already present and 5 skipped with reasons**. The last upstream merge, !2480, is listed separately because both of its files are outside stdlib.

Both Linux release builds succeeded. The main Cangjie run passed all 49 launches and Python passed 40 tests. **Full verification remains incomplete.** The explicit local file-read fixture failed, the original queue failure injector did not trigger, and a separate thread snapshot probe crashed. The platform coverage and reproductions below distinguish these results from the passing runs. No Wave 3 performance experiment met the zero-regression threshold.

## Backport decisions

- Earlier integrations include `d28acbcb1b` through `b69685362b` and `d8cfce8f7b` through `fa17971dfd`. The review compared each merge against its first parent and checked the resulting behavior against this branch, including later fixes that replaced earlier implementations. An already-present entry can use a different ABI or implementation.
- ArrayList sorting copies the logical range before calling user code. The original list is updated only after a successful sort with an unchanged version. A callback’s own mutation remains visible. This deliberately costs temporary storage proportional to the list size. The existing raw-array and primitive sort optimizations remain in place. The iteration change in !2449 applies to ConcurrentLinkedQueue. Its iterator now checks the refreshed reservation before reading the slot. The new tests exercise ArrayList iterator invalidation separately.
- The concurrent map elects a publisher after migration. A failed migration can still freeze capacity and retain the predecessor table. The upstream change avoids an indefinite wait and preserves the existing class layout.
- The file copy implementation already transferred source permissions. Upstream !2212 describes clearing set-ID bits during the copy but uses the full mode before writing. This port explicitly masks both bits for creation and pre-truncate chmod. It restores the source bits after successful transfer, retaining umask restrictions on newly created files. A failing write leaves both bits clear.
- The Windows process launch path fails closed if the handle list cannot be established. The existing launch serialization and direct Cangjie calls remain. POSIX descriptors use atomic close-on-exec creation where available. A separate fcntl step on fallback platforms cannot make creation and flag setting atomic. New Windows heap dumps request a protected owner-only DACL. Existing files keep their ACL when truncated.
- The single-rune split change in !2338 was documentation only. The local bound also protects a truncated final rune in an unchecked byte string. Console scanning validates only the bytes actually received and preserves invalid bytes.
- No changes to the SwissTable HashMap, Map interface, TreeMap, ArrayDeque, StringBuilder, regex implementation, bundled PCRE2 build or checked-buffer header. The String diff is limited to the split bound and comment. ArrayList changes are limited to version visibility, removeIf and the two sortBy overloads. The dependency-name scan of the diff was empty. No file under the top-level runtime directory changed.

## Verification

All temporary compilers, installs, instrumented packages and benchmark binaries used `/tmp/v009_bp_stdlib`. The Linux x86-64 self-hosted compiler identified itself as `1.2.0-alpha.20260721165458`. The scratch SDK used a complete matching CHIR AttributeInfo header from the sibling compiler tree for the AST native build. The source SDKs were left untouched.

| Check | Result | Coverage |
| --- | --- | --- |
| Release compile and install | Passed twice | CMake/Ninja, local-mode API off and on, LTO bitcode off, official PCRE2 build. Rebuilt both after the permission correction. |
| Python unit tests | 40/40 passed | Build options, Apple cross configuration and other discovered stdlib Python tests. |
| Build graph | Passed | Six compiler-pool configurations including four required rejections. LTO archive dependency passed candidate and restore and rejected the cut. Three shared-entry graphs and the Windows runner self-test passed. |
| Linux shared objects | 47/47 per build | Exact SONAME, selected dependency closure and RPATH. Updated the test for the documented Linux regex search path `$ORIGIN/pcre2:$ORIGIN` and flat OHOS layout. |
| Main Cangjie run | 49/49 launches passed | Includes repeated controls, both console readers, static and dynamic backport probes, plain and local AST constructors and local string search. The three unit runners inside this count passed regex 19/19, hot paths 18/18 and string compare 6/6. |
| Collection and string controls | Passed | SwissTable 15 checks, tree and deque models, bulk operations, local string search 36,096 checks. Updated the closed-range expectation for !2214. |
| New Cangjie regressions | Passed | Stable and unstable NaN ordering in both directions, mutation through five callback routes, exception rollback, iterator invalidation, queue consumption, sliced and truncated UTF-8, reflection suffix rejection, four concurrent thread-name writers with 500 updates each. |
| Console bytes | Passed twice | `console_backport_1228.cj` with the documented input, with and without `legacy`. Includes leading continuation, CRLF, blank line, overlong, surrogate, above-limit and truncated input plus EOF. |
| Native tests | Passed | Checked buffer, float parsing boundary and PCRE2 JIT/interpreter tests including 16 worker cleanups. Descriptor test checked pipe and temporary descriptor flags, standard input redirection, unrelated descriptor exclusion and failed exec. |
| Copy mode regression | Failed before fix, passed after | Linux linker wrappers examine permissions at truncation and write. Both creation and replacement restore the expected mode. Injected I/O failure leaves no set-ID bits. |
| Additional package probes | Passed | Injected concurrent map migration failure and competing publisher, AST receiver macro symbol, ordinary parse and file reads, garbage collection during a blocked FIFO read in both modes. |
| Network probes | Passed with configuration below | TCP wait and partial writes, datagram single send and GC cases. The direct ABI wrapper observes one receive call before waiting. A syscall trace with injected EINTR confirmed EINTR followed by EAGAIN. |
| Heap output | Passed on Linux | New dump mode 0600. Overwriting a file enlarged to 1 MiB produced a 128-byte dump again. This checks file behavior only. |
| WebAssembly | Passed for available targets | Six filesystem cases after rebuilding the WASI native object and correcting the test’s FsError pointer ABI. Environment tests passed 6 WASI and 7 JS cases with two expected negative controls. The Cangjie smoke program passed under Node WASI using the scratch SDK’s existing WASI modules. |
| Windows | Cross-checks passed | MinGW compiled the filesystem, process and runtime C objects and linked the latter two as DLLs. The producer source compiled on Linux. No Windows execution. |
| Scope and whitespace | Passed | `git diff --check -- stdlib/`, changed-path review, dependency scan, separate checks of new files. No commit or push. |

### Limitations and failed probes

- The historical `rt_stdlib_backport_1129` runner assumes a clean historical checkout and a pinned 1.3 compiler. Its package builds and test cases were exercised separately against the scratch SDK. With local mode enabled, `local_read.cj` failed with “file is not opened”. The generated code calls `CJ_MCC_RemoveLocalFinalizer` immediately after construction and before read. The debugger showed the File destructor closing that descriptor. A minimal class with a Boolean field reproduced early finalization with no filesystem code. Two additional self-hosted compiler copies also failed the file case. The original test remains intact.
- The original queue probe expected an oversized array request to throw. It returned normally on this SDK. In scratch only, a targeted print failure induced OutOfMemoryError at the same synchronization point. The blocking and linked FIFO recovery assertions passed in both API modes using this substitute. The original allocation injector remains unverified.
- A standalone `ThreadSnapshot.dumpCurrentThread()` crashed in `parseThreadInfo` on the rebuilt and seed core libraries. The stack-trace field contained 0x2 where a raw-array reference was expected. The concurrent rename test compares the live scheduler name with Thread.name after all writers join. It does not exercise the failing snapshot API.
- `test_bigint_net_w4` timed out with the default heap. The main run used `cjHeapSize=2GB` and `cjProcessorNum=8` for this test. Other main launches used four processors. Repeating the datagram test requires a fresh working directory because its Unix socket path persists.
- No live Windows, Darwin, iOS or OHOS runs. WASI preview 2 and 3 networking and a full cross-target stdlib build were unavailable. The Linux release builds omitted LTO bitcode generation. The dependency graph test covers its rebuild rule.

## Wave 3 ablation

Two previously unchanged ByteBuffer paths were evaluated in scratch. Each arm compiled the real std.io package as an optimized shared library with the same compiler and flags, using `-O2 --dy-std` and local-mode APIs off. The benchmark executable was shared across arms of each comparison. Dynamic resolution was checked for the baseline and slice variant. Each comparison used **five blocks of AB followed by BA**, yielding ten runs per arm on CPU 18 with one Cangjie processor. A separate warm-up ran before each sample. Results are medians in nanoseconds per operation. The two order columns show the candidate time change relative to baseline for five runs each. Negative is faster. Baselines were remeasured for every candidate.

- B replaced the scalar clear loop with a bounded slice fill. C added an empty guard and used a whole-array fill at exact capacity. Both checked that a previously obtained view was zeroed.
- D kept the original clear and skipped reserve in writeRange only when the input fit. Growth still went through reserve.
- Each normal iteration wrote a fixed byte array into a reusable buffer and cleared it. The half-read case consumed half the buffer first. The growth case allocated capacity four, wrote 32 bytes and checked the first byte. Capacities equal input length unless shown otherwise.
- **All three candidates were rejected.** B and C slowed short operations. D’s 64 KiB pooled median increased 0.5% and order-specific results were mixed. Such a small difference could reflect noise, but the evidence does not establish a regression-free gain. No benchmark variant was applied to production.

| Candidate | Bytes / capacity | Iterations | A ns | Candidate ns | AB | BA | Pooled |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| B | 0 | 16,000,000 | 5.068 | 7.576 | +42.5% | +50.7% | +49.5% |
| B | 8 | 12,000,000 | 8.556 | 10.160 | +22.8% | +17.6% | +18.7% |
| B | 64 | 6,000,000 | 15.391 | 12.057 | -16.0% | -32.1% | -21.7% |
| B | 4096 | 450,000 | 78.064 | 40.129 | -47.7% | -49.2% | -48.6% |
| B | 65536 | 32,000 | 1388.539 | 865.473 | -36.3% | -39.6% | -37.7% |
| B | 4096 half read | 450,000 | 93.538 | 52.671 | -43.6% | -43.8% | -43.7% |
| B | 8 / 32 | 12,000,000 | 8.623 | 10.304 | +21.2% | +20.2% | +19.5% |
| B | 1024 / 4096 | 1,000,000 | 27.740 | 18.736 | -30.8% | -35.5% | -32.5% |
| C | 0 | 16,000,000 | 5.349 | 5.572 | +4.1% | +10.3% | +4.2% |
| C | 8 | 12,000,000 | 9.491 | 10.433 | -2.1% | +6.5% | +9.9% |
| C | 64 | 6,000,000 | 16.214 | 9.332 | -46.6% | -41.5% | -42.4% |
| C | 4096 | 450,000 | 106.997 | 41.451 | -59.6% | -62.8% | -61.3% |
| C | 65536 | 32,000 | 1555.130 | 932.375 | -42.1% | -37.0% | -40.0% |
| C | 4096 half read | 450,000 | 117.623 | 55.139 | -58.3% | -49.9% | -53.1% |
| C | 8 / 32 | 12,000,000 | 9.480 | 9.957 | -9.3% | +14.8% | +5.0% |
| C | 1024 / 4096 | 1,000,000 | 33.984 | 19.363 | -47.2% | -31.2% | -43.0% |
| D | 0 | 16,000,000 | 7.215 | 4.272 | -41.3% | -40.5% | -40.8% |
| D | 8 | 12,000,000 | 12.405 | 10.746 | -8.4% | -22.0% | -13.4% |
| D | 64 | 6,000,000 | 19.907 | 18.326 | -12.0% | -4.3% | -7.9% |
| D | 4096 | 450,000 | 104.656 | 101.281 | +5.0% | -10.8% | -3.2% |
| D | 65536 | 32,000 | 1912.819 | 1923.328 | -11.8% | +12.4% | +0.5% |
| D | 4096 half read | 450,000 | 130.969 | 125.942 | -15.4% | +4.2% | -3.8% |
| D | 8 / 32 | 12,000,000 | 12.705 | 9.457 | -30.7% | -9.4% | -25.6% |
| D | 1024 / 4096 | 1,000,000 | 39.499 | 38.160 | -26.4% | +4.1% | -3.4% |
| D | 32 / 4 growth | 500,000 | 46.169 | 43.296 | -12.3% | -12.5% | -6.2% |

## Upstream disposition

The table follows `git log --first-parent --format="%h %cs %s" 32a5b1c149..upstream/main -- stdlib/` in order. All dates are in 2026. PORTED includes partial adaptations where the base already carried part of the fix. ALREADY-PRESENT includes later replacements with equivalent behavior.

| PR | Merge | Date | Disposition | Change or reasoning |
| --- | --- | --- | --- | --- |
| !2239 | `a286e0a5c9` | 12-26 | PORTED | Both readers trim line endings by byte and skip malformed sequences while scanning. Validation stops at the buffered end, excluding stale spare bytes. |
| !2453 | `b448445e62` | 12-26 | PORTED | Snapshot all four ArrayList sort routes and both sortBy overloads. Guard writeback and take one removeIf version snapshot. |
| !2449 | `6b5bffde9d` | 12-26 | PORTED | ConcurrentLinkedQueue rechecks the reserved cursor before reading a refreshed view. ArrayList already checks its version first. |
| !2463 | `85275764a2` | 12-26 | SKIPPED-WITH-REASON | Reverts the chained-map override and the default Map.addIfAbsent rewrite from !1934. No separate fix applies to the SwissTable implementation. |
| !2447 | `9ea06d82dd` | 12-26 | PORTED | Pass ownerOnly through the Windows runtime bridge. Use a protected owner DACL for new dump files and preserve profiling behavior. |
| !2459 | `f6e6d1d930` | 12-26 | PORTED | Require the Windows child handle list. Keep the local launch lock and reject setup failures without retrying unrestricted inheritance. |
| !2448 | `76948969a0` | 12-25 | PORTED | Close-on-exec for file opens, copies, temporary files, pipes and OHOS time input. Check Darwin descriptor enumeration and fallback. |
| !2231 | `1ae4ddd20f` | 12-25 | PORTED | Defer publisher election until migration completes. Preserve the failure sentinel and avoid spinning on incomplete stripes. |
| !2458 | `dd0ecb8757` | 12-25 | PORTED | Document concurrent reflection loading restrictions in both languages. |
| !2452 | `c45ce08a1c` | 12-25 | PORTED | Document IPv6 scope loss and the ACL implications of toIPv4. |
| !2450 | `9ea41fa1d0` | 12-25 | PORTED | Protect the UNC share root from parent traversal in both path APIs. |
| !2233 | `b923c8af25` | 12-24 | ALREADY-PRESENT | Thread name setter serializes the managed and scheduler updates. Retain the frozen thread fast paths. |
| !2440 | `fa17971dfd` | 12-24 | ALREADY-PRESENT | OHOS installs PCRE2 flat and uses the origin directory. Linux keeps the shipped subdirectory and JIT build. |
| !2351 | `4673aaad93` | 12-23 | ALREADY-PRESENT | Validate escaped Windows command length in UTF-16 code units. |
| !2436 | `0e24d04a2f` | 12-23 | ALREADY-PRESENT | Frozen sort wrappers keep compatible entry points and local primitive paths. NaN handling stays in the existing helpers. |
| !2315 | `4921ac2a1c` | 12-23 | ALREADY-PRESENT | Local and peer address queries dispatch directly through the native ABI, avoiding the invalid callback conversion. |
| !2427 | `758a528dd0` | 12-23 | ALREADY-PRESENT | New POSIX dumps use a private temporary file and rename. Existing files are truncated. |
| !2340 | `97a3bbe161` | 12-23 | ALREADY-PRESENT | Reject DOS wildcard forms in the Windows attribute fallback. |
| !2412 | `43f3178e23` | 12-23 | ALREADY-PRESENT | Decimal precision error text matches the specification. |
| !2212 | `cbc4d801f6` | 12-23 | PORTED | Source-mode copying was present. Mask both set-ID bits for creation and before truncation, then restore the source bits after success. |
| !2407 | `61548f8efb` | 12-23 | ALREADY-PRESENT | Describe heap and CPU profiling output files. |
| !2274 | `635d3f8bf7` | 12-23 | ALREADY-PRESENT | Validate and use the same environment snapshot. Retain stream ownership cleanup on launch failure. |
| !2264 | `2204d6afc4` | 12-23 | ALREADY-PRESENT | Native process validation, duplicate ownership and failure cleanup on Linux, Darwin and Windows. |
| !2325 | `57a5d2c357` | 12-23 | ALREADY-PRESENT | Reject equals signs in Windows environment keys on set and remove. |
| !2216 | `867df7ee7a` | 12-23 | ALREADY-PRESENT | Validate AST token values for string literal kinds. |
| !2221 | `e5aacc1949` | 12-23 | ALREADY-PRESENT | Validate FlatBuffer identifiers when materializing AST nodes. |
| !2408 | `fd1ae40f99` | 12-22 | ALREADY-PRESENT | Child descriptor cleanup before exec and relocation away from standard descriptor numbers. See also !2448. |
| !2393 | `a58967cc93` | 12-22 | ALREADY-PRESENT | Clear the CJThread handle on closure exit. |
| !2192 | `a595b57b4b` | 12-22 | ALREADY-PRESENT | Document stream and buffer contracts in std.io. |
| !2090 | `c0f4ab27e2` | 12-21 | ALREADY-PRESENT | ArrayList derives its size from copied storage. |
| !2390 | `e6d7e622cf` | 12-21 | ALREADY-PRESENT | Document edge cases for std.io operations. |
| !2336 | `f29bee5831` | 12-21 | ALREADY-PRESENT | Reject trailing generic type text while preserving the loader-aware cache. |
| !2399 | `251c82ee32` | 12-21 | ALREADY-PRESENT | Document stack limits in exclusiveScope and StackOverflowError. |
| !1814 | `471add22f9` | 12-21 | ALREADY-PRESENT | Float NaN grouping, comparator guards and stable and unstable handling are present with the frozen ABI follow-up. |
| !2218 | `7dd0865e49` | 12-21 | ALREADY-PRESENT | Guard symlink traversal and unsafe replacement in remove, rename and copy. Preserve local platform handling. |
| !2369 | `1f18194dcf` | 12-21 | ALREADY-PRESENT | Compatible frozen queue iterator layout. See !2449 for the subsequent read-order change. |
| !2338 | `cd9fc0beb6` | 12-21 | PORTED | The upstream comment was present. Bound the final rune by remaining bytes for truncated unchecked input. |
| !2328 | `11c2500d3f` | 12-21 | ALREADY-PRESENT | Add thread-safety note for std.net socket types. |
| !2327 | `7e412dcca4` | 12-21 | ALREADY-PRESENT | Clarify read-after-close behavior for streaming sockets. |
| !2238 | `70a515c30d` | 12-20 | ALREADY-PRESENT | Underlying-array oob and data corruption bugs. |
| !2214 | `d32b43c314` | 12-20 | ALREADY-PRESENT | Reject closed range end equal to size in ArrayList plain rangeSlice. |
| !2301 | `0088e5dd41` | 12-20 | ALREADY-PRESENT | Guard size_t multiplication overflow in count-and-index helpers. |
| !2206 | `05f70ed117` | 12-20 | ALREADY-PRESENT | Add fail-fast CME guard to ArrayList HOFs. |
| !2279 | `016b7c5e62` | 12-19 | ALREADY-PRESENT | Check Windows reparse tags, offsets and lengths before reading the target. |
| !2313 | `358794d728` | 12-19 | ALREADY-PRESENT | Document overflow boundaries for intoUtf8Array, slice, step and reserve. |
| !2311 | `6a0a7de774` | 12-19 | ALREADY-PRESENT | Document Duration arithmetic and conversion boundary exceptions. |
| !2310 | `09553d268f` | 12-19 | ALREADY-PRESENT | Document the Duration.Max restriction on Future.get. |
| !2308 | `77e09ca6a5` | 12-19 | ALREADY-PRESENT | Describe order dependence of min and max with NaNs. |
| !2307 | `618844d56e` | 12-19 | ALREADY-PRESENT | Document oversized array and string repetition failures. |
| !2015 | `b9975f0d23` | 12-19 | ALREADY-PRESENT | Apply family filters to IP literals and ignore zone IDs in IPv6 predicates. |
| !2324 | `28ade68599` | 12-18 | ALREADY-PRESENT | Document mutation during iteration and callbacks. |
| !2345 | `d8ac92c266` | 12-18 | ALREADY-PRESENT | Document ArithmeticException risk for near-Max timer intervals. |
| !2269 | `6e15c2a694` | 12-18 | ALREADY-PRESENT | Macos skipexecpath swallowing empty argv0 causing env leak. |
| !2347 | `c9c4120019` | 12-18 | ALREADY-PRESENT | Document +/-Inf semantics for Float isNear in std.unittest. |
| !2290 | `558eb61a81` | 12-18 | ALREADY-PRESENT | Note set* methods change owner bits only. |
| !2289 | `1c635d7468` | 12-18 | ALREADY-PRESENT | Clarify permission checks only inspect owner bits. |
| !2285 | `522deb4a03` | 12-18 | ALREADY-PRESENT | Document creationTime as ctime on Unix. |
| !2287 | `8e2b6b2544` | 12-18 | ALREADY-PRESENT | Document FileInfo.size directory overflow. |
| !2280 | `30d8d932a9` | 12-18 | ALREADY-PRESENT | Document Directory.create and FileInfo boundary cases. |
| !2349 | `996346b728` | 12-18 | ALREADY-PRESENT | Correct PooledDatasource.close blocking semantics. |
| !2193 | `2a37edd128` | 12-18 | ALREADY-PRESENT | Document ChainedInputStream single-call read semantics. |
| !2355 | `1c8484e6ac` | 12-18 | ALREADY-PRESENT | Document the Unicode 13.0.0 property data version. |
| !2354 | `72ea7c05a6` | 12-18 | ALREADY-PRESENT | Describe interleaved console output on a shared stream. |
| !2353 | `8a0320a22d` | 12-18 | ALREADY-PRESENT | Document zero-length console reads. |
| !2195 | `43fd7944aa` | 12-18 | ALREADY-PRESENT | Document exclusive buffer ownership for buffered streams. |
| !2268 | `771dad9bf7` | 12-18 | ALREADY-PRESENT | Clarify platform and timeout behavior. |
| !2316 | `7e87739d79` | 12-18 | ALREADY-PRESENT | Clarify process property and terminate semantics. |
| !2346 | `574d1d6f4d` | 12-18 | ALREADY-PRESENT | Document OverflowException for huge --parallel=NUMBERnCores values. |
| !2348 | `7a3617253f` | 12-18 | ALREADY-PRESENT | Document round(-0.0) returning +0.0 in std.math. |
| !2343 | `ed6f8ae181` | 12-18 | ALREADY-PRESENT | Document negative-delay behavior for Timer.repeatDuring. |
| !2342 | `d9852f9774` | 12-18 | ALREADY-PRESENT | Document negative-delay edge case for Timer.repeat/repeatTimes. |
| !2350 | `88ce14fd95` | 12-18 | ALREADY-PRESENT | Document l ≤ r requirement for RandomSource.suggest*(l, r). |
| !2344 | `ae9967e084` | 12-18 | ALREADY-PRESENT | Document OverflowException for Semaphore.release at Int64.Max. |
| !2341 | `b36df9f502` | 12-18 | ALREADY-PRESENT | Add total-order contract note to ArrayList.sortBy. |
| !2318 | `de519d8971` | 12-18 | ALREADY-PRESENT | Clarify output pipe and launch lifetime semantics. |
| !2189 | `00c94ee300` | 12-18 | ALREADY-PRESENT | Crash and wrong final sigma when multibyte case-ignorable chars precede sigma. |
| !2266 | `f1c13ca596` | 12-18 | PORTED | Keep the existing per-operation deadline. Wait after the initial EAGAIN before retrying the direct receive. |
| !2329 | `99d0258023` | 12-18 | ALREADY-PRESENT | Clarify UnixSocketAddress abstract-name interior NUL semantics. |
| !2330 | `8acb114087` | 12-18 | ALREADY-PRESENT | Note IPv4Address BigEndian exception divergence from interface contract. |
| !2196 | `8be6854e41` | 12-18 | ALREADY-PRESENT | Define InputStream.read contract with 0 as EOF. |
| !2194 | `f0d9376ad3` | 12-18 | ALREADY-PRESENT | Declare stream classes not thread-safe. |
| !2201 | `ac4f914b7e` | 12-18 | ALREADY-PRESENT | Copy failure and metadata documentation includes the later source-mode rules. |
| !2202 | `7a2a92eba4` | 12-18 | ALREADY-PRESENT | Document File.info path snapshot semantics. |
| !2200 | `8cc1878e48` | 12-18 | ALREADY-PRESENT | Document FileInfo second-level timestamp precision. |
| !2197 | `4ad0b439e6` | 12-18 | ALREADY-PRESENT | Document empty Path construction and accessor split. |
| !2186 | `2902c2b958` | 12-18 | ALREADY-PRESENT | Document remove/removeIfExists non-atomic and concurrency behavior. |
| !2185 | `ba1cedc170` | 12-18 | ALREADY-PRESENT | Clarify Path length limits on Windows. |
| !2323 | `45d46b0915` | 12-18 | ALREADY-PRESENT | Document overflow boundaries for collection APIs. |
| !2321 | `0929c9fbcf` | 12-18 | ALREADY-PRESENT | Clarify ArrayList slice range errors. |
| !2314 | `68bc2a43c7` | 12-18 | ALREADY-PRESENT | Document Array.clone range counts with extreme steps. |
| !2312 | `e218a10d48` | 12-18 | ALREADY-PRESENT | Document unbounded-start differences for string and array slices. |
| !2303 | `9ad402bc49` | 12-18 | ALREADY-PRESENT | Document the 31-byte snapshot name limit and concurrent renaming. |
| !2309 | `200c34d672` | 12-18 | ALREADY-PRESENT | Document the zero-size type restriction on LibC.malloc. |
| !2306 | `ad16e4ff50` | 12-18 | ALREADY-PRESENT | Document empty padding validation for String.padStart. |
| !2288 | `577d28156e` | 12-17 | ALREADY-PRESENT | Document parentDirectory missing parent exception. |
| !2284 | `7339f84665` | 12-17 | ALREADY-PRESENT | Document Directory.isEmpty path length limits. |
| !2282 | `4fbbad8db0` | 12-17 | ALREADY-PRESENT | Document File.length returning -1 for non-regular files. |
| !2286 | `c9741fa20b` | 12-17 | ALREADY-PRESENT | Document ArithmeticException for extreme timestamps. |
| !2292 | `37c3e738f5` | 12-17 | ALREADY-PRESENT | Note exists folds EACCES into false. |
| !2291 | `36443089fa` | 12-17 | ALREADY-PRESENT | Document FSException for isHidden and canonicalize. |
| !2283 | `dea2cbc112` | 12-17 | ALREADY-PRESENT | Note macOS/iOS single read/write INT_MAX limit. |
| !2188 | `ac7f6b6edb` | 12-17 | ALREADY-PRESENT | Clarify SubProcess wait concurrency limitation. |
| !2281 | `627cef0332` | 12-17 | ALREADY-PRESENT | Note recursive Directory.create follows symlinks. |
| !2305 | `1d724847de` | 12-17 | ALREADY-PRESENT | Describe concurrent println interleaving. |
| !2304 | `1054099596` | 12-17 | ALREADY-PRESENT | Describe concurrent stack trace interleaving. |
| !2319 | `41fad3c206` | 12-17 | ALREADY-PRESENT | Clarify FromFile direction validation. |
| !2331 | `ca034ab397` | 12-17 | ALREADY-PRESENT | IPv4-compatible deprecation is retained in the revised !2452 note. |
| !2332 | `847ec16071` | 12-17 | ALREADY-PRESENT | Warn that SocketException messages echo raw input without escaping. |
| !2326 | `350a0ddad2` | 12-17 | ALREADY-PRESENT | Document hash callbacks and iterator invalidation. |
| !2302 | `489fe097a5` | 12-17 | ALREADY-PRESENT | Document Int32.Max limit and OverflowException for socket buffer size props. |
| !2322 | `4c38e5b142` | 12-17 | ALREADY-PRESENT | Document TreeMap and TreeSet NaN key contract. |
| !2320 | `c9192f7af8` | 12-17 | ALREADY-PRESENT | Document LinkedList.forward node ownership contract. |
| !2209 | `64ecbe2f74` | 12-17 | ALREADY-PRESENT | Document recursive callback contract. |
| !2228 | `b9672de84c` | 12-17 | ALREADY-PRESENT | Reject empty patterns at the native string boundary. |
| !2334 | `b1aeb4a9d9` | 12-17 | ALREADY-PRESENT | Document concurrent access contract for env and process launch apis. |
| !2190 | `14ae668341` | 12-17 | ALREADY-PRESENT | Negative Decimal precision raises IllegalArgumentException. See !2412 for message text. |
| !2333 | `1c38faee09` | 12-17 | ALREADY-PRESENT | Document windows command search order for process launch functions. |
| !2256 | `b197ad63e1` | 12-17 | ALREADY-PRESENT | Use unaddressed write for connected unixdatagram send. |
| !2263 | `8c6f687021` | 12-17 | ALREADY-PRESENT | Windows normalization and join checks include the later UNC boundary change in !2450. |
| !2261 | `8c3bff39dd` | 12-17 | ALREADY-PRESENT | Use the shipped PCRE2 build on OHOS. Flat packaging follows !2440. |
| !2259 | `e723b8d02b` | 12-17 | ALREADY-PRESENT | Reject hexadecimal ip-like domains in dns resolution. |
| !2275 | `35b30ac426` | 12-16 | ALREADY-PRESENT | Unittest power assert crashes on match and open ranges. |
| !2252 | `3275273414` | 12-16 | ALREADY-PRESENT | Stop iterating parameters on strategy errors and empty iterations. |
| !2250 | `bf932e9ebc` | 12-16 | ALREADY-PRESENT | Delay clearing linked queue slots until readers finish. |
| !2183 | `0d3269e81b` | 12-16 | ALREADY-PRESENT | Avoid huge divisor materialization in decimal rescale for large scale round. |
| !2249 | `5bfa8596d1` | 12-16 | ALREADY-PRESENT | Size collection arrays by the elements yielded. |
| !2248 | `803fc405a5` | 12-16 | ALREADY-PRESENT | Coordinate array queue peeks and removals with the local packed atomic slot state. |
| !2107 | `62bbf3f07f` | 12-16 | ALREADY-PRESENT | Unlink Windows reparse points during recursive removal. |
| !2063 | `88f60d4d80` | 12-16 | ALREADY-PRESENT | Unlink timed-out waiters using monotonic budgets. |
| !2208 | `02eb779bfa` | 12-16 | ALREADY-PRESENT | Pass zero start to new array in array skip(0). |
| !2219 | `05174d1188` | 12-16 | ALREADY-PRESENT | Snapshot Tokens before native string conversion. |
| !2251 | `a32ab4e01f` | 12-15 | ALREADY-PRESENT | Document unix path search semantics for process launch functions. |
| !2199 | `406640132a` | 12-15 | ALREADY-PRESENT | Clarify normalize and canonicalize dot-dot/device semantics. |
| !2198 | `409b49128a` | 12-15 | ALREADY-PRESENT | Document Path.parent root and UNC termination. |
| !2175 | `721e6d5f16` | 12-15 | ALREADY-PRESENT | Clarify array shared-buffer semantics for assignment, parameter passing and range subscript. |
| !2207 | `eabef6b62e` | 12-15 | ALREADY-PRESENT | Document hash collision performance limits. |
| !2205 | `6f0ea1ee24` | 12-15 | ALREADY-PRESENT | Document TreeMap and TreeSet comparison contract. |
| !2174 | `432f8106c4` | 12-15 | ALREADY-PRESENT | Add cfunc type documentation to core intrinsics. |
| !2171 | `ba1edd35a0` | 12-15 | ALREADY-PRESENT | Document strict utf-8 decoding contract and exception for readln. |
| !2173 | `503062bffb` | 12-15 | ALREADY-PRESENT | Document negative count exception for string repeat operator. |
| !2226 | `6ec453fb8e` | 12-15 | ALREADY-PRESENT | Fair readwritelock deadlock with multiple waiting writers. |
| !2224 | `28cd1c94dd` | 12-14 | ALREADY-PRESENT | Divandmod infinite loop when dividing duration by large int64. |
| !2225 | `1c70516ab9` | 12-14 | ALREADY-PRESENT | Align signalaction scmask with c++ side to avoid heap oob read. |
| !2124 | `5170f143cb` | 12-14 | ALREADY-PRESENT | Add ignore warning option in build script. |
| !2104 | `006a323594` | 12-14 | ALREADY-PRESENT | Do not clamp zero linger duration to 1s. |
| !2170 | `795d69c5f6` | 12-14 | ALREADY-PRESENT | Keep socket buffer refcount balanced on early returns. |
| !2179 | `1022ee809a` | 12-12 | ALREADY-PRESENT | The local regex split path avoids an allocation proportional to the limit. |
| !2056 | `168b3f9dc9` | 12-12 | ALREADY-PRESENT | Reject negative index in Rune.fromUtf8 and utf8Size. |
| !2176 | `9511a35e64` | 12-11 | ALREADY-PRESENT | Render socketnet.unix as unix and align std.net docs with behavior. |
| !2172 | `dd7e7a8451` | 12-11 | ALREADY-PRESENT | Clarify read contract and readToEnd behavior in std io. |
| !2167 | `fe1e761062` | 12-11 | ALREADY-PRESENT | Clarify return value contract of InputStream.read. |
| !2159 | `ab43d4ed53` | 12-11 | ALREADY-PRESENT | Document host literal forms for tcp socket constructor. |
| !2160 | `4439fbfe3c` | 12-11 | ALREADY-PRESENT | Doc-behavior conformance gaps in net socket docs. |
| !2156 | `575b39616b` | 12-11 | ALREADY-PRESENT | Clarify keepalive getter semantics. |
| !2157 | `d34a81383c` | 12-11 | ALREADY-PRESENT | Document resource leak consequence of unclosed sockets. |
| !2154 | `8da27309e8` | 12-11 | ALREADY-PRESENT | Clarify udp reconnect contract for datagram sockets. |
| !2109 | `174c67eb0e` | 12-11 | ALREADY-PRESENT | State FileInfo equality compares paths. |
| !2162 | `cb83b2c96b` | 12-11 | ALREADY-PRESENT | Correct terminate function description in process package doc. |
| !2155 | `a42dee871e` | 12-10 | ALREADY-PRESENT | Launch failure closes returned pipes using the local ownership protocol. |
| !2130 | `94e4c6baf8` | 12-10 | ALREADY-PRESENT | Clarify process command and name snapshot semantics. |
| !2137 | `27efb7b5c7` | 12-10 | ALREADY-PRESENT | Correct file redirection exceptions in the process documentation. |
| !2132 | `d46d23074b` | 12-10 | ALREADY-PRESENT | Prevent launch failure cleanup from reaping arbitrary child process. |
| !2129 | `9d6b6e9757` | 12-09 | ALREADY-PRESENT | Correct process timeout exception documentation. |
| !2121 | `ec6de0715e` | 12-09 | ALREADY-PRESENT | Reject zero-length datagram sendto with explicit empty-payload error in std.net. |
| !2073 | `3ff3d78ad7` | 12-08 | ALREADY-PRESENT | Document callback exception behavior. |
| !2074 | `1258f267a7` | 12-08 | ALREADY-PRESENT | Document ArrayList.removeIf predicate exceptions. |
| !2122 | `a3a57a26c4` | 12-08 | ALREADY-PRESENT | Clarify atomic integer arithmetic overflow semantics. |
| !2123 | `b95a926b69` | 12-08 | ALREADY-PRESENT | Declare readln empty-input EOF exception behavior. |
| !2112 | `d9f1161483` | 12-08 | ALREADY-PRESENT | Document undefined behavior of copy when from and to are same instance. |
| !1637 | `7158ee8a13` | 12-08 | ALREADY-PRESENT | Update api doc contribution templates. |
| !1935 | `b86e1b32f2` | 12-07 | ALREADY-PRESENT | Avoid false missing keys during concurrent map resizing. |
| !2117 | `81c3fca5ae` | 12-07 | ALREADY-PRESENT | Clarify ipv4-mapped address handling in std.net socket docs. |
| !2113 | `d034850412` | 12-07 | ALREADY-PRESENT | StringWriter examples to write String instead of `Array<Byte>`. |
| !2105 | `5b7a6ae517` | 12-07 | ALREADY-PRESENT | Document Windows path length limit for directory create. |
| !2101 | `2e0f1199d6` | 12-07 | ALREADY-PRESENT | Std.fs windows attribute probe denies existing reserved-name files. |
| !2099 | `3e6a2971b9` | 12-05 | ALREADY-PRESENT | Align skip and take documentation with iterator behavior. |
| !2100 | `39205a2beb` | 12-05 | ALREADY-PRESENT | Empty-string rule in std.core string lastindexof/indexof doc. |
| !2086 | `89484bda46` | 12-04 | ALREADY-PRESENT | Gate ExternConversionException on ArkTS interop. |
| !2097 | `55bdb82fd2` | 12-04 | ALREADY-PRESENT | Clarify seek limitation for files opened in append mode. |
| !2018 | `3fe330865f` | 12-04 | ALREADY-PRESENT | Align UNIX/UDP buffer sizes and enforce datagram single-send limit. |
| !1992 | `d3b21d58d4` | 12-04 | ALREADY-PRESENT | Return actual peer addresses from raw socket receiveFrom and accept. |
| !2064 | `1c573240ab` | 12-03 | ALREADY-PRESENT | API signature formatting in database_sql, sync and ast docs. |
| !2067 | `359b2215d8` | 12-02 | ALREADY-PRESENT | Correct AST class documentation in both languages. |
| !1812 | `f81ce0ecd8` | 12-02 | SKIPPED-WITH-REASON | Host executable selection already works. The pinned flatc lacks the package option, as recorded in f4beb94f36. |
| !1958 | `4d4b0e2653` | 11-30 | ALREADY-PRESENT | ArbitraryRange min/max signatures. |
| !2059 | `8026ef0261` | 11-28 | PORTED | Update the Rosetta 2 and iOS simulator requirements in both platform tables. |
| !2035 | `24f63beca2` | 11-27 | ALREADY-PRESENT | ArkTS interop preset types are integrated with the local feature gates in 7ed5efa88d. |
| !2013 | `fd05993985` | 11-26 | ALREADY-PRESENT | Restore the English std.net class sections. |
| !2043 | `9b9173894f` | 11-25 | SKIPPED-WITH-REASON | ModalInfo copy-on-write is an optional AST optimization. Preserve this branch’s compiler-paired nodes and constructor behavior. |
| !2032 | `bc68733527` | 11-24 | ALREADY-PRESENT | Release waiters when queue block allocation fails. Fault injection verified recovery. |
| !2042 | `4a67b2c2fb` | 11-24 | ALREADY-PRESENT | Plain integer parsing and File.read avoid local allocation paths. |
| !2023 | `1cdce054c9` | 11-23 | ALREADY-PRESENT | The compiler-paired AST supports modal nodes and local parsing. Preserve the branch’s schema and helpers. |
| !1919 | `074c0c226f` | 11-20 | ALREADY-PRESENT | Extern runtime declarations and exceptions are integrated in 7ed5efa88d. |
| !2036 | `48fda69a33` | 11-20 | ALREADY-PRESENT | Default builds leave local-mode APIs off. |
| !1864 | `021061b874` | 11-19 | ALREADY-PRESENT | Keep stripe release and the sticky migration-failure marker. !2231 changes publisher election. |
| !2021 | `1cae9fe14f` | 11-19 | ALREADY-PRESENT | Gate local-mode APIs behind the build option. Both configurations compile. |
| !1881 | `44186a8b10` | 11-18 | ALREADY-PRESENT | The direct socket implementation preserves handle replacement and reference ownership. |
| !1806 | `88360f46fe` | 11-18 | ALREADY-PRESENT | Align stdlib exception messages with the message spec. |
| !1934 | `c5d2f2eda5` | 11-18 | SKIPPED-WITH-REASON | Superseded upstream by !2463. Retain the local SwissTable and Map interface. |
| !1860 | `62f5df1ad4` | 11-18 | ALREADY-PRESENT | Recheck condition in ArrayBlockingQueue timed waits. |
| !2005 | `f819bc7cc8` | 11-17 | ALREADY-PRESENT | Correct local-mode entries the runtime contradicts. |
| !1798 | `68e74809b7` | 11-17 | ALREADY-PRESENT | Release CHM stripe lock when user callback throws. |
| !1804 | `5af41e9f89` | 11-17 | SKIPPED-WITH-REASON | Single-thread exclusiveScope entry requires a matching runtime ABI change outside stdlib. Keep this branch’s paired entry. |
| !1865 | `09e5b179c2` | 11-17 | ALREADY-PRESENT | Spin-retry in CLQ iterator at not-fully-committed blocks. |
| !1701 | `ed69581ab1` | 11-17 | ALREADY-PRESENT | Align array fromIndex documentation with clamping. |
| !2003 | `a20176f78e` | 11-16 | ALREADY-PRESENT | Linux uses the PCRE2 subdirectory. The later OHOS exception is in !2440. |
| !2002 | `5e52443dbd` | 11-16 | ALREADY-PRESENT | Keep plain collection, core and file paths independent of local overloads. |
| !2006 | `853c1f2e8b` | 11-16 | ALREADY-PRESENT | Links in std.runtime doc. |
| !1986 | `9c83cf0d3c` | 11-13 | ALREADY-PRESENT | Use the paired compiler’s local RawArray intrinsic declarations. |

### Additional requested runtime-only merge

| PR | Merge | Date | Disposition | Reason |
| --- | --- | --- | --- | --- |
| !2480 | `268d60fe66` | 12-28 | SKIPPED-WITH-REASON | Only changes `runtime/src/Inspector/CjHeapData.cpp` and its header. No stdlib hunk or required native build dependency. |
