# Plan: pooled mutexes and read/write locks

Status: design proposal; the lock implementation is unchanged.

## Objective and timing contract

Preallocate and initialize reusable mutex and rwlock objects. Existing
libkc3 objects keep a pointer to their assigned lock for their entire
lifetime. Constructors get a lock from the pool; final destructors put it
back after its last use. Getting a lock means borrowing its storage, not
acquiring the mutex or a read/write ownership mode.

The first implementation should provide **allocation-free get/put with
constant-time bookkeeping under one dedicated mutex per pool**:

- No allocation, deallocation, pthread initialization/destruction, logging,
  or pool resizing in get/put.
- Get pops a free slot index from a preallocated vector used as a stack,
  then returns the corresponding lock pointer or `NULL` if the pool is empty.
- Put pushes the returned slot's index onto that same vector.
- The pool mutex protects the vector, its count, and lease bookkeeping.
- A failed get must be handled; it must never leave a published object
  without a required lock.

The stack operations are O(1), but waiting for the pool mutex can block.
This design targets fast reuse, with no hard real-time or nonblocking
guarantee for the complete get/put call. OpenBSD documents that mutex
acquisition can wait for another thread. Acquiring a borrowed lock through
`mutex_lock`, `rwlock_r`, or `rwlock_w` can also block independently of
pool management.
[OpenBSD mutex operations](https://man.openbsd.org/pthread_mutex_destroy.3)

## Existing implementation

The relevant starting points are:

| Area | Current behavior | Planned change |
| --- | --- | --- |
| [types.h](libkc3/types.h) | `s_mutex` contains a native mutex and `ready`; `s_rwlock` also contains writer ownership, recursion count, and `self`. | Keep these actual lock objects at stable pool addresses. Change embedded object fields to pointers in stages. |
| [mutex.c](libkc3/mutex.c), [rwlock.c](libkc3/rwlock.c) | `new/delete` allocate/free wrappers and initialize/destroy native locks. | Add distinct pool get/put operations; reserve native init/clean for pool setup/teardown and explicitly unpooled locks. |
| [buf.c](libkc3/buf.c) | `s_buf.rwlock` is already a pointer, obtained in initialization and deleted in cleanup. | First rwlock migration target. |
| [counter.c](libkc3/counter.c), [socket_buf.c](libkc3/socket_buf.c) | Counter and socket-close mutexes are already pointers. | First mutex migration targets. |
| [tag.c](libkc3/tag.c), [tuple.c](libkc3/tuple.c), [var.c](libkc3/var.c), [facts.c](libkc3/facts.c) | Many reference-count and data locks are embedded. | Convert fields, constructors, access sites, and final cleanup together. |
| [marshall_read.c](libkc3/marshall_read.c) | Restored objects initialize new locks. | Borrow fresh locks while restoring; serialize no pool address or lease state. |

`rwlock.c` currently implements recursive write ownership and reads taken
by the writer, with ownership metadata protected by
`g_rwlock_owner_mutex`. Preserve those semantics. Pooling alone does not
remove that global mutex from actual rwlock acquisition and release.

Some embedded fields, such as list and cow mutexes, are marked `TODO`.
Inventory which fields are actually initialized and used before assigning
them pool capacity. Ordinary inline tags and reference-counted heap tags
also have different lock lifecycles; do not allocate a lock for every tag
merely because its structure contains a mutex field.

## Representation

Use separate mutex and rwlock pools. Each pool contains:

- A fixed-capacity array of slots holding the actual locks.
- A preallocated vector `free_indices[capacity]`, used as a stack of
  available slot indices. This is a contiguous array, not a linked list.
- A `free_count` marking the end of the populated part of that vector.
- One dedicated native `pthread_mutex_t` protecting pool bookkeeping.

A slot contains its actual `s_mutex` or `s_rwlock` and immutable pool/index
metadata needed to return it in constant work. A separate `leased` field
can support ownership checks; access it under the pool mutex. No atomic
slot claims or per-thread search cursors are needed.

At initialization, fill the vector with every slot index exactly once and
set `free_count = capacity`. Only entries in `[0, free_count)` are active.
The invariant is that each slot is either leased or occurs exactly once
in the active free-index vector. The vector never grows or reallocates.

Initialize the arrays once, before concurrent use. Never relocate a slot,
copy an initialized native lock, or `realloc` an active array. In
particular, `s_rwlock.self` must continue to point to the actual pooled
`s_rwlock`, not the containing libkc3 object.

For migrated structures, use direct pointers:

```c
/* Representative fields after migration. */
s_mutex  *ref_count_mutex;
s_rwlock *rwlock;

/* Existing lock operation signatures remain useful. */
mutex_lock(object->ref_count_mutex);
rwlock_w(object->rwlock);
```

Keep one assigned lock per protected object, rather than selecting a lock
by hashing the object's address. Different objects must not accidentally
share a lock or its recursion/ownership state.

Pool metadata stays outside the public lock wrapper. A valid pooled lock
pointer identifies its slot through a fixed enclosing-slot offset; put
does not search the pool. Passing a stack or independently allocated lock
to pool put is an ownership error. Keep pooled and unpooled APIs distinct
during migration so this provenance is explicit.

## Vector stack and pool mutex

Get and put use the same short critical section for their respective pool.
The mutex pool and rwlock pool have independent bookkeeping mutexes.

1. **Get:** acquire the pool mutex. If `free_count == 0`, release it and
   return `NULL`. Otherwise pop `index = free_indices[--free_count]`, mark
   the slot leased, and take a pointer to its lock. Release the pool mutex
   before returning the pointer.
2. **Put:** after the lifetime requirements below are satisfied, recover
   the owning pool and slot index from the lock pointer. Acquire that
   pool's mutex, verify the lease and available stack capacity, clear the
   owning object's pointer, mark the slot free, and push
   `free_indices[free_count++] = index`. Release the pool mutex. Do not
   access the returned slot afterward.

The core stack operations are:

```c
/* Get: under the pool mutex, after checking free_count > 0. */
index = pool->free_indices[--pool->free_count];
lock = &pool->slots[index].lock;

/* Put: under the pool mutex, after validating the returned lease. */
pool->free_indices[pool->free_count++] = index;
```

Returning locks in any order is supported: put records the exact returned
index, and the next get reuses the most recently returned slot. No scan,
compaction, linked-list nodes, or dynamic vector growth is involved.
Get failure means the pool was empty while its mutex was held; it is not
a search-budget failure. It does not wait for another object to put a lock.

Initialize each pool mutex independently of the pool, for example with
`PTHREAD_MUTEX_INITIALIZER` in a process-global control block. These mutexes
must never be borrowed from their own pools and must outlive all operations
on the slot arrays. Keep them available across repeated pool setup/teardown.

The pool mutex protects only the free-index vector, count, and lease
bookkeeping. Release it before acquiring any borrowed lock or calling any
object cleanup, allocator, logger, or callback. Put follows the final
borrowed-lock unlock; it does not unlock that lock on the caller's behalf.
No operation needs to hold both pool mutexes simultaneously.

Put can run on a different thread from get. Both threads use the same
pool mutex and vector, so no thread registration, private return queue,
or deferred-return allocation is needed.

## Proposed API boundary

Names are provisional; add declarations and implementation in
`libkc3/lock_pool.h` and `libkc3/lock_pool.c`.

```c
/* Setup/teardown: before and after pool users run. */
bool lock_pools_init(const s_lock_pool_config *config);
bool lock_pools_clean(void);

/* O(1) bookkeeping; each operation may wait for its pool mutex. */
s_mutex  *mutex_pool_get(void);
s_rwlock *rwlock_pool_get(void);
void mutex_pool_put(s_mutex **lock);
void rwlock_pool_put(s_rwlock **lock);
```

Configuration specifies the two capacities. Get returns
an already initialized, unlocked lock. Put consumes a valid lease and
sets its owning pointer to `NULL`; an already-null owning pointer can be
a cleanup no-op. This does not make arbitrary aliased pointers safe to
return twice.

Initialization failure is reported before publishing the pool. Clean
requires stopped users and `free_count == capacity` for each pool; report
failure and keep storage alive if that precondition is not met. Do not wait
indefinitely for borrowers in teardown. Destroy the native locks and free
the arrays only after confirming quiescence. Leave the independent pool
mutexes initialized for subsequent setup/teardown cycles.

Initially retain existing native `mutex_init/clean` and `rwlock_init/clean`
for unpooled stack/static locks and pool internals. Do not silently change
`mutex_delete` to accept two incompatible allocation provenances. Migrate
callers to the explicit pool functions first; compatibility wrappers can
be considered once their ownership contract is unambiguous.

## Ownership and reuse requirements

A lock is leased for the protected object's lifetime, including time
spent unlocked. Putting it after every unlock is incorrect because other
threads can still hold the object's lock pointer.

Before put, the final owner must establish all of the following:

- The object is no longer obtainable through a shared registry or another
  publication mechanism.
- All references that can use the object, including prospective lockers
  and threads already waiting for its lock, have finished.
- No reader, writer, recursive write level, mutex owner, or condition
  variable waiter still uses the lock. The last unlock has returned.
- Exactly one owner returns the lease. Borrowed views never put it.

The reference-count/lifetime protocol must provide this guarantee before
the lock is reused. A successful `trylock`, an unlocked flag, or a zero
writer-recursion count alone does not prove that there are no waiters or
future users. Native destroy routines are not a reuse test; OpenBSD
reports busy mutexes and can report busy rwlocks.
[Mutex destruction](https://man.openbsd.org/pthread_mutex_destroy.3),
[rwlock destruction](https://man.openbsd.org/pthread_rwlock_destroy.3)

Do not call pthread destroy/init on put/get. Leave the native lock
initialized across leases. Preserve its attributes. Writer recursion must
already be zero before a rwlock is returned; `ready` remains true and
`self` remains unchanged. Do not zero an entire slot or enter
`g_rwlock_owner_mutex` from the pool path to reset live ownership state.

Object copy and move rules must be explicit:

- A deep copy with independent state gets a new lock.
- A shared reference retains the same owning object and its lock.
- A move transfers the pointer and clears the source.
- A borrowed view keeps its owner's lock and never returns it.
- Failure cleanup returns only the leases acquired by that constructor.

Debug builds should record lease ownership and check lifecycle transitions
under the pool mutex. Reject duplicate returns before pushing an index;
otherwise two objects could receive the same lock simultaneously.
A generation counter stored only in the slot cannot detect a stale raw
pointer after reuse. Strong stale-lease checks require the caller to retain
the expected generation as well, through a debug lease record or a wider
handle. Keep the pointer-only release representation dependent on correct
object lifetime management; do not advertise it as use-after-free protection.

## Startup, shutdown, and capacity

Initialize before `env_init` starts constructing buffers, symbols, and
reference-counted objects that use migrated locks. Pool setup must use a
bootstrap allocation path and native synchronization that cannot recurse
through the pool, KC3 buffers, or memory-leak reporting. Partially completed
initialization must destroy only the native locks it successfully created.

Allocate, initialize, and touch both the slot arrays and free-index vectors
during setup. Perform any native-lock warmup there as well. Keep
bootstrap/static infrastructure locks
unpooled initially, including synchronization needed to initialize or
destroy the pools themselves.

After startup, keep capacities fixed. Exhaustion is a recoverable
constructor failure, never an instruction to allocate a lock or continue
without protection. Size separate mutex/rwlock reserves from peak concurrent
leases, including long-lived objects and short-lived construction bursts.
Collect get failures and peak leases with constant-work counters under the
pool mutex; diagnostics and formatting run elsewhere. Measure time waiting
for the pool mutex separately from time spent on stack bookkeeping.

Destroy pools only after worker shutdown and all environment, symbol,
buffer, counter, and diagnostic cleanup that can still use their locks.
Document process-global ownership and repeated `kc3_init/kc3_clean` cycles.
Do not assume `env_fork` is an OS fork. Audit real `fork()` users separately;
a multithreaded child must not continue with inherited live pool/native-lock
state without a defined fork/exec or quiescence policy.

## Memory and compatibility

Baseline measured on OpenBSD amd64 when this plan was drafted:

| Type | Bytes |
| --- | ---: |
| Pointer | 8 |
| `pthread_mutex_t` | 8 |
| `s_mutex` | 16 |
| `pthread_rwlock_t` | 8 |
| `s_rwlock` | 40 |

One million slots of each kind require at least 56 MiB for these KC3 lock
wrappers alone, using 1,048,576 as "one million". Using `u32` free indices
adds 4 MiB per pool, giving 64 MiB for the wrappers and two index vectors.
Validate that configured capacities fit the index type and that allocation
size calculations cannot overflow. Add slot ownership metadata, lease
checks, alignment, the two pool mutexes, and native pthread backing allocations.
The small native type sizes here are not the total native allocation cost.
Measure resident memory and initialization time for the configured pool
sizes rather than extrapolating only from `sizeof`.

Replacing a 16-byte embedded mutex or 40-byte embedded rwlock with an
8-byte pointer reduces that member's storage, but structure alignment can
absorb the saving. Re-measure `s_tag`, `s_list`, and other important layouts;
do not assume their total sizes decrease by the member-size difference.
Pooling also retains initialized locks while idle, so it is primarily a
lifecycle/latency change, not a guaranteed reduction in total memory.

Changing embedded fields changes C ABI/layout. Rebuild libkc3, extensions,
FFI users, and any generated layout metadata together. Review saved images
and binary marshalling versions before allowing old snapshots to load.
Locks and pool addresses are runtime resources and must be reconstructed.
Keep the `HAVE_PTHREAD=0` build working without a hidden pthread dependency.

## Implementation sequence

1. **Inventory and baseline.** Classify every lock field as owned, borrowed,
   unused, or bootstrap/static. Trace constructor failure and final-release
   paths. Measure concurrent lease demand, current init/destroy costs,
   structure sizes, and expected contention on the pool mutexes.
2. **Pool core.** Add separate slot arrays, preallocated free-index vectors,
   counts, independent pool mutexes, explicit initialization, push/pop,
   and quiescent cleanup. Keep
   native wrapper behavior unchanged. Add source/build configuration entries
   and failure handling before migrating objects.
3. **Existing pointer fields.** Migrate buffers, counters, and socket-close
   mutexes. Audit manually constructed buffers: for example,
   [memleak.c](libkc3/memleak.c) attaches a stack rwlock to a temporary buffer.
   Such a borrowed lock must not be returned to a pool by generic cleanup.
4. **Embedded fields.** Migrate one object family at a time: tags and their
   generator [tag_init.rb](libkc3/tag_init.rb), tuples, calls/callables,
   structs/types, vars, hash tables, facts, and environment counters. Replace
   address-of access sites and `.ready` checks appropriately. Propagate pool
   failures through all constructors and preserve legal null/unused fields.
5. **Restore and lifecycle integration.** Update marshalling, generated
   initializers, temporary-object moves, shared/borrowed views, environment
   creation, and teardown. Review direct pthread fields such as the facts
   cursor mutex separately; do not bypass their existing synchronization.
6. **Capacity and timing acceptance.** Set defaults from measurements,
   document empty-pool failures and mutex waiting, and only then enable pools for
   the migrated families by default.

## Verification and acceptance

- Exercise empty, singleton, and full pools; repeated get/put; pointer
  clearing; initialization rollback; and cleanup with outstanding leases.
- Under many threads, verify that each slot has at most one lease and that
  cross-thread returns make it reusable. Force pauses between pop,
  publication, final unlock, and put to expose lifecycle races.
- Return slots in arbitrary order and check that each available index
  occurs exactly once in the vector. Verify LIFO reuse, exact empty-pool
  failure, duplicate-return rejection, and no stack overflow or underflow.
- Count stack operations to verify constant-work bookkeeping at small and
  large capacities. Hold a pool mutex in another thread to confirm that
  waiting is handled without touching protected state or claiming a
  nonblocking guarantee. Ensure borrowed locks are acquired only after
  releasing the pool mutex.
- Check that native init/destroy and allocator calls occur only during pool
  setup/teardown, not in successful or failed get/put paths.
- Retain [rwlock_test.c](test/rwlock_test.c) coverage for recursive writers,
  writer-owned reads, multiple readers, writer handoff, and independent
  locks. Add reuse across different writer threads and paired read/write
  releases before return.
- Test object copies, moves, reference releases, borrowed buffers, partial
  construction, marshalling restore failure, and repeated runtime startup
  and shutdown. Invalid lease tests must fail before publishing a slot that
  another object can still use.
- Benchmark get and put separately from lock acquisition, with pinned and
  competing workers, low/high occupancy, and different capacities. Separate
  pool-mutex waiting from critical-section time. Record
  p50/p99/p99.9/maximum observed latency, failure rate, and RSS. Report
  measured maxima as observations, not proofs of a hard deadline.
- Run race and memory sanitizers where supported, plus existing object and
  rwlock tests on threaded and non-threaded builds. Verify the supported
  platform behavior without promising a hard real-time deadline.

The first milestone is complete when migrated objects retain stable lock
pointers, free-index push/pop takes constant work under a dedicated pool
mutex, empty-pool failures are explicit,
ownership tests show no premature reuse, and native lock behavior remains
unchanged.
