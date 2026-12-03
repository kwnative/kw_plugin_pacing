# Archive lookup acceleration

Archive indexing is process-local. It stores validated BIG directory snapshots,
name indexes and small query-result bitmaps; it does not persist indexes on disk
or cache decompressed asset payloads. Native functions still return file metadata
and advance their own archive/cursor state. Native ordinal order, duplicate names
and archive-chain precedence remain authoritative.

A query bitmap records which original ordinals match one normalized pattern.
It is rebuilt when the pattern, directory or native normalization mapping changes.
Before accelerated reuse, the current directory is compared against the saved
snapshot. Unsupported encodings/layouts and allocation failures use native code.
A known unsupported name encoding is remembered only for that unchanged snapshot,
so repeated fallbacks do not repeatedly allocate and normalize the same directory.

Unfiltered and dense enumeration can cost less through the native iterator.
The selector therefore retains native traversal for unfiltered listings and uses
bounded stock-only hints for dense queries. A stale hint only forwards to native
code; it never selects a record from stale cached metadata. Selective filters,
including filters beginning with wildcards, can use matching ordinal sets.

Memory-access evidence is stack-owned and bounded to one callback-free validation
phase. It coalesces checks of the same committed region but is never retained
between lookups. Native callbacks, rebuilding and publishing boundaries discard
that evidence. Complete directory checks remain in place; immediate snapshot-only
query helpers avoid a second identical comparison before any native callback.

For frequent direct calls that cannot use named lookup acceleration, a compiled
x86 entry forwards directly to the native trampoline. It preserves the native
argument layout and performs no metadata reinterpretation. Shadow and diagnostic
modes retain their instrumented C entry.

## Settings

Use `[pacing]` or its rendered/headless overrides in `plugins/kw_pacing.ini`:

- `archive_index=1`: enable adaptive candidate lookup; `0`: native lookup.
- `archive_index_shadow=0`: normal selection. `1` compares supported candidates
  with native results and returns native results; it overrides indexed mode.
- `fast_refpack=1`: existing decoder acceleration; `0`: native decoder;
  `2`: comparison mode. Archive lookup changes do not alter decoder semantics.
- `archive_diagnostics=0`: keep ordinary play free of profiling. A diagnostic
  build is required to enable this setting.

The native-wait `enabled`, timer and sleep settings are independent of the archive
and decoder options. A detected kw-unchained marker disables overlapping archive
and RefPack hooks, preserving the existing conflict policy.

## Diagnostic builds and checks

```sh
make BUILD_DIR=build/archive-diagnostic ARCHIVE_DIAGNOSTICS=1
make check-archive-index check-refpack
make test-archive-access-build test-archive-query-cache-build
make test-archive-profile-build test-archive-observer-build
```

The generated Windows fixtures can run directly on Windows or under Wine.
They exercise operation-local protection evidence, guard pages, query order and
invalidation, unsupported-name fallback, stock observer ABI and report generation.
Ordinary builds compile out the profiler. Switching `ARCHIVE_DIAGNOSTICS` in the
same output tree invalidates its compile-settings stamp.

Opt-in reports use process-specific names under `plugins/kw_pacing/`. They contain
cumulative counts and wall times; inclusive/nested categories must not be summed.
Access queries/cache hits, snapshot comparison, query-bitset construction and
native-selection counts distinguish lookup cost from directory construction.
Profiling adds overhead. Offline microbenchmarks are not end-to-end loading-time
predictions, and actual game performance must be checked with representative maps.

## Native named getter selection

For the live layout, active indexing leaves the engine's direct named getter
unmodified in normal builds. Traces on native Windows showed milliseconds in the
native getter but seconds in candidate access validation. Selective wildcard
iterator acceleration remains enabled; the alternate layout and shadow comparison
retain the checked direct candidate. Diagnostic live builds install a forwarding
observer without inspecting the named getter's arguments.

Diagnostic query rows retain at most 32 distinct iterator patterns, with counts
and explicit dropped-observation counts. Control characters are sanitized in
reports. Collection uses a nonblocking report lock, no unbounded allocation or
per-query disk writes, and compiles out with ordinary diagnostics. Patterns do
not establish the duration or purpose of map metadata parsing by themselves.

Protection evidence now survives a cached index/query hit when no callback or
allocation occurred. Helpers invalidate it before allocating or calling native
normalization/matching. The iterator retains early stopping and does not prewalk
unneeded archives. A normalization fingerprint is taken per operation and
confirmed before commit; cursor/pattern changes during callbacks cause fallback.
Directory contents and node links are still checked after callbacks. Nested
candidate preparation forwards to native code to avoid evicting in-use snapshots.

The trace helper's `indexed-unprofiled` mode enables indexing while explicitly
turning off diagnostics, preserving all other settings. Compare ordinary startup separately
from diagnostic startup; do not interpret profiler totals as production overhead.
