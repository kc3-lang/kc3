# Git path-log performance plan

## Objective

Make path-filtered `Git.log` queries fast and predictable without changing
their meaning.

For a request such as:

```text
/_tree/<revision>/<path>
```

the result must remain the newest commit, at or before `revision`, that
changed `path`. It must not be replaced with the selected revision merely to
avoid the history traversal.

The solution has two complementary parts:

1. Make the Git traversal and its supporting caches substantially faster.
2. Keep expensive or worst-case traversals from occupying HTTP workers by
   loading path commit information separately using progressive enhancement.

JavaScript must remain optional.

## Completed prerequisite

All server repositories have commit graphs with changed-path Bloom filters.
A `post-receive` hook updates the split commit graph after each push, and
existing history received a full backfill.

This should eliminate most tree comparisons for commits that cannot have
changed the requested path.

## Pre-Phase-1 hot path

`Repo.infos` calls:

```kc3
Git.log(git_repo, revision, path, skip, limit)
```

Before Phase 1, a nonempty path in `git/log.c`:

1. Obtains an ODB from libgit2.
2. Loads and parses every commit-graph layer with `log_graph_init`.
3. Creates a libgit2 revision walker.
4. Looks up each visited OID in the separately parsed commit graph.
5. Tests the changed-path Bloom filter.
6. Compares trees for Bloom-positive candidates.
7. Materializes a libgit2 commit only when necessary.
8. Frees the parsed commit graph at the end of the request.

The commit graph was therefore present twice: once in the cached libgit2 ODB
and once in request-local memory used by the path-filtering code. Concurrent
requests would repeatedly read, allocate, parse, and free the same immutable
graph files.

## Phase 1: share the parsed commit graph

Implementation status: complete.

`git/log.c` now keeps up to 1,048,576 immutable graph generations in a sparse,
hash-indexed LRU cache keyed by the repository objects directory. Cache entries
and their exact-length objects-directory strings are allocated only when used;
the one-million-entry limit does not allocate a million `PATH_MAX` buffers up
front. Graph layers are mapped read-only, shared by concurrent requests,
reference-counted during traversal, invalidated when the single graph or split
chain identity changes, and evicted only while unused. Missing, invalid, or
rapidly changing graphs fall back to the existing libgit2/tree traversal.

Replace the request-local `malloc` plus `fread` lifecycle in
`log_graph_file_load` with a shared, immutable commit-graph cache.

### Cache design

- Key entries by the repository objects-directory path.
- Track the single commit-graph file or split graph-chain identity.
- Map graph files read-only with `mmap`, or retain one parsed allocation if
  mapping is not portable enough.
- Store parsed chunk pointers and layer metadata once per graph generation.
- Give each request a reference to an immutable graph generation.
- Do not hold a global lock during traversal.
- On graph replacement, publish the new generation atomically.
- Keep the old generation alive until its last request releases it.
- Bound the cache and evict unused entries with LRU or an equivalent policy.

Git updates commit graphs through replacement/rename. Existing read-only
mappings remain valid after replacement, which allows in-flight requests to
finish safely while new requests acquire the new generation.

### Invalidation

For a single graph, compare device, inode, size, and modification time. For a
split graph, track the chain file identity and the graph hashes named by the
chain. Split graph layer files are content-addressed and immutable.

An invalid or incomplete graph must fall back to the existing safe behavior;
it must not make a valid Git request fail.

### Expected benefit

- no graph-file read on every path query;
- no duplicate graph allocation for concurrent requests;
- lower allocator and system CPU time;
- lower resident memory under load;
- faster Bloom and parent lookups through already parsed data.

## Phase 2: cache immutable path-log results

Implementation status: complete.

`git/log.c` caches queries with `skip = 0` and `limit = 1`, including the
empty path used by repository home, tree-root, and commit pages. Single
revision expressions, including named branches and tags,
are resolved to a commit OID before lookup and traversal, so a moving ref
naturally selects a new immutable key. Other query shapes retain the existing
uncached traversal. Shallow repositories and traversals that end in an error
are not cached.

The cache has 1,048,576 hash buckets and space for 1,048,576 results. It uses
LRU replacement, stores complete positive and negative results, and owns all
key bytes and result values. Hits copy the cached KC3 list, including its
metadata maps and parent lists, so request-time decoration cannot change the
cache. No request-local libgit2 objects are retained. The mutex protects
lookup, copying, insertion, and eviction; history traversal runs outside it.

On the current amd64 build, the fixed demand-zero tables reserve 100 MiB of
address space (96 bytes per entry plus four bytes per bucket). Pages become
resident as entries and buckets are used. Each positive result additionally
allocates a 320-byte list node, twelve 144-byte tags for the six map keys and
values, strings, and any merge-parent list. Repository and path key bytes
are also allocated. Empty results allocate only the key.

Sampling this repository's 6,496 commits gives about 2,154 bytes per positive
result and a typical repository/path key of 67 bytes. At 1,048,576 populated
positive entries that is approximately 2.27 GiB, **before allocator overhead**,
per process, excluding the separate graph and ODB caches. This is an estimate,
not an RSS measurement or a byte limit. Longer messages and merge-parent
lists increase it; an additional average 1 KiB per result adds 1 GiB when
full. Results are allocated on demand and released on eviction or shutdown.

A query keyed by a full commit OID and path is immutable. Cache the complete
result for the common operation:

```text
last commit affecting path at revision
```

### Cache key

Include:

- repository object-store identity;
- resolved starting commit OID;
- normalized path bytes;
- options that affect history semantics, including parent filters, skip,
  limit, and sorting when applicable.

Named branches should first be resolved to an OID. This allows branch requests
to reuse immutable entries while naturally moving to a new key after a push.

### Cache policy

- use a bounded cache;
- prefer LRU eviction;
- cache negative results as well as successful results;
- avoid caching transient errors;
- ensure repository deletion or object pruning cannot leave unsafe pointers;
- store OIDs and owned values, not request-local libgit2 objects.

Author-account lookups, authorization, and URL decoration remain outside
this cache. Other pagination options use the existing uncached behavior.

Run `make -C git test` to check cache hits, branch and hash aliases, moving
refs, empty results, independent metadata copies, shallow-repository bypass,
concurrent access, and eviction at the configured one-million-entry limit.
The capacity test uses mostly empty results to keep its memory use small.

This cache is useful for users, browser reloads, and repeated indexing. It
does not replace traversal protection because a scraper can request unique
paths.

## Phase 3: specialized traversal for the dominant query

After the shared graph cache is complete, profile whether libgit2 revision
walking still dominates.

The production query has a particularly narrow shape:

```text
revision = full commit OID
path     = nonempty
skip     = 0
limit    = 1
```

If worthwhile, add a specialized walker that traverses cached commit-graph
entries directly and materializes a libgit2 commit only for the selected
result.

The specialized walker must preserve:

- the current `GIT_SORT_TIME` ordering;
- merge-parent behavior;
- root commit behavior;
- path deletion and type-change behavior;
- the current definition of a path-changing merge commit;
- skip and limit semantics for the supported query shape.

Use a priority queue or equivalent structure when required to reproduce the
existing ordering. Do not silently switch to first-parent history or a
different topological order.

Run the old and new implementations side by side in tests and compare every
returned OID. Include generated histories with branches, merges, clock skew,
deletions, renames, file/directory replacements, and non-ASCII paths.

Only replace the existing walker after both correctness and performance have
been demonstrated. Keep a fallback for unsupported revision expressions and
query options.

## Phase 4: reduce tree-path comparison cost

Bloom-positive candidates still need an exact tree comparison.

Investigate:

- using libgit2's parsed tree lookup instead of the linear raw-tree scan in
  `log_tree_entry_object`;
- retaining resolved nested tree objects across adjacent parent comparisons;
- caching path-component resolution for identical tree OIDs;
- avoiding duplicate ODB reads for the same tree within a query.

Measure before retaining any change. With effective Bloom filters, this path
should run infrequently, so added cache complexity may not be justified.

## Phase 5: revise the ODB cache

The current ODB cache allows up to 1024 entries and checks each entry out
exclusively. Concurrent requests for the same repository can therefore create
multiple long-lived entries for the same object store.

Separate the shared immutable commit-graph cache from the request-local or
pooled ODB lifecycle.

Then evaluate:

- a much smaller global ODB limit;
- a per-repository concurrency bound;
- consolidation of duplicate idle entries;
- reuse of an ODB/repository pair where libgit2's ownership rules permit it;
- memory-based eviction rather than entry-count-only eviction.

Measure RSS, peak RSS, cache hit rate, duplicate entries per repository, and
eviction cost under 12-worker load.

## Phase 6: asynchronous progressive enhancement

Even an optimized traversal has worst cases. Path commit metadata should not
hold the main tree response or all HTTP workers.

### Browser behavior

1. Render the tree or blob page without running the path history query.
2. Include a normal HTML form/button for `Show last change`.
3. Without JavaScript, the button opens a server-rendered commit-information
   page.
4. With JavaScript, automatically request the same endpoint after the main
   page loads and replace the button with the inline commit card.
5. Trigger the enhancement when the browser is idle or when the placeholder
   approaches the viewport.

Using a form rather than a crawlable anchor discourages basic scrapers while
keeping the operation available without JavaScript.

### Endpoint behavior

- preserve the existing authorization checks;
- resolve named revisions before consulting the immutable result cache;
- return a small HTML fragment for enhanced requests and a complete minimal
  page for normal form submissions;
- mark responses as `noindex`;
- use long-lived immutable caching for full OID requests;
- use short caching or OID-based redirects for named branches;
- enforce a small global or per-repository traversal concurrency limit;
- enforce a commit-visit or monotonic-time budget;
- return a retryable unavailable result rather than occupying every worker;
- do not let `HEAD` requests start a history traversal.

JavaScript is an enhancement only. A no-JavaScript user retains access to the
same information with one explicit request.

## Correctness test matrix

For every optimization, compare results with the current implementation for:

- root commits;
- linear history;
- multiple branches and merges;
- octopus merges;
- a path changed on one merge parent but not another;
- added, modified, deleted, and recreated files;
- file-to-directory and directory-to-file changes;
- paths that never existed;
- deeply nested paths;
- empty directories as represented by Git;
- symbolic refs, tags, full OIDs, and revision expressions;
- split and monolithic commit graphs;
- commit graphs with Bloom version 1 and version 2;
- a commit-graph replacement during active requests;
- missing, truncated, or invalid commit graphs;
- concurrent repository deletion or maintenance where supported.

Run memory-safety and thread-safety tests with ASan and the available race or
stress tooling.

## Rollout order

1. Implement the shared immutable commit-graph cache.
2. Benchmark it against the current implementation.
3. Add the immutable result cache.
4. Add endpoint concurrency and traversal budgets.
5. Add progressive enhancement with the no-JavaScript form fallback.
6. Implement the specialized graph walker if revision walking remains a
   material cost.
7. Optimize tree comparisons if benchmarks show they remain material.
8. Reduce and restructure the ODB cache.

Each phase should be independently benchmarked and reversible.

## Success criteria

- Path-log results remain byte-for-byte and OID-for-OID compatible with the
  current semantics.
- Main tree responses do not wait for path history.
- No-JavaScript users can still obtain path commit information.
- A burst of unique historical paths cannot occupy all HTTP workers.
- Warm cached path-log queries complete without reading commit-graph files.
- Commit-graph memory is shared rather than duplicated per request.
- RSS remains bounded during sustained 12-worker load.
- Typical Bloom-backed path queries show a substantial improvement over the
  current implementation in repeatable benchmarks.
- Worst-case traversal has a defined concurrency and work budget.

## Non-goals

- Do not replace the last path-changing commit with the selected revision.
- Do not require JavaScript for access to commit information.
- Do not depend on user-agent bot detection for resource protection.
- Do not introduce an unbounded graph, result, ODB, or tree cache.
- Do not alter merge or sorting semantics merely to improve benchmark results.
