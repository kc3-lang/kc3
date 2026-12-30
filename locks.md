# Plan: pooled mutexes and read/write locks

Status: design proposal; the lock implementation is unchanged.

## Objective and timing contract

Preallocate and initialize reusable mutex and rwlock objects. Existing
libkc3 objects keep a pointer to their assigned lock for their entire
lifetime. Constructors get a lock from the pool; final destructors put it
back after its last use. Getting a lock means borrowing its storage, not
acquiring the mutex or a read/write ownership mode.

The first implementation should provide **bounded, nonblocking pool
get/put operations**:

- No allocation, deallocation, pthread initialization/destruction, blocking
  pool mutex, logging, scheduler yield, or unbounded retry in get/put.
- Get performs at most a configured number of atomic slot claims, then
  returns a pointer or `NULL`.
- Put performs a fixed amount of bookkeeping and one atomic publication.
- A failed get must be handled; it must never leave a published object
  without a required lock.

This bounds the work performed by pool management. It does not give a
wall-clock deadline on a general-purpose OS, or make `mutex_lock`,
`rwlock_r`, or `rwlock_w` nonblocking. OpenBSD documents that mutex
acquisition can wait for another thread. Hard real-time deployment also
requires suitable scheduling, resident memory, verified atomic instruction
behavior, and a separate policy for acquiring the actual locks.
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

Use separate fixed-capacity arrays of mutex slots and rwlock slots. A slot
contains its actual `s_mutex` or `s_rwlock`, an atomic lease flag, and
immutable pool/index metadata needed to return it in constant work.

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

## Bounded shared-pool algorithm

Start with slot flags instead of a linked free list. This avoids a shared
free-list head, ABA-sensitive next pointers, and an unbounded CAS retry
loop. The tradeoff is that a short search can fail while some other slot
is free.

Each registered thread has a small cursor per pool. Registration assigns
different starting positions and touches the cursor storage before the
thread enters a timing-sensitive phase. A cursor has a single owning
thread and is never shared concurrently.

1. **Get:** starting at the cursor, try at most `probe_limit` slots. Claim
   a slot with `atomic_flag_test_and_set_explicit(...,
   memory_order_acquire)`. A previously clear flag means this caller owns
   the slot. Return its lock pointer and advance the cursor. Otherwise
   advance to the next slot, wrapping at capacity.
2. **Get failure:** after the bounded search, advance the cursor and
   return `NULL`. This means "unavailable within the probe budget", not
   proof that every slot is leased. Do not retry internally until success.
3. **Put:** after the lifetime requirements below are satisfied, recover
   the slot, clear the owning object's pointer, finish any private
   bookkeeping, then clear the lease flag with release ordering. Do not
   access the slot again after publishing it as free.

Use proper atomic initialization before publication, not an assumption
that arbitrary zeroed bytes initialize an atomic flag. C11 specifies
lock-free operations for `atomic_flag`; inspect generated code and measure
the supported targets before claiming a platform timing bound. The
acquire/release pair transfers slot bookkeeping between successive leases.
[C11 draft N1570, sections 7.17.3 and 7.17.8](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)

Put can run on a different thread from get: it publishes to the slot's
pool, not to the acquiring thread's private free list. No deferred-return
allocation or queue is required. Cursor registration is only needed for
get, not for returning an existing valid lease.

Pool capacity and probe budget are independent settings. Select the probe
budget from latency and occupancy measurements; do not claim constant
practical latency for a scan through a million slots. High occupancy can
make bounded searches fail often even with some spare capacity.

For ordinary code that must search more widely, expose a separately named
slow operation with a finite full-pool search. It must not be a hidden
fallback in the bounded operation. If a workload requires every timed get
to succeed, reserve its maximum simultaneous lock set before entering that
phase. Such a workload cannot rely solely on an opportunistic shared pool.
Same-thread reserved sets can use a preallocated local index stack for
constant-work get/put; cross-thread final returns need an explicit handoff
contract before that reserved mode is supported.

## Proposed API boundary

Names are provisional; add declarations and implementation in
`libkc3/lock_pool.h` and `libkc3/lock_pool.c`.

```c
/* Setup/teardown: outside the timed path. */
bool lock_pools_init(const s_lock_pool_config *config);
bool lock_pool_cursor_init(s_lock_pool_cursor *cursor);
bool lock_pools_clean(void);

/* Bounded operations; cursor belongs to the calling thread. */
s_mutex  *mutex_pool_get(s_lock_pool_cursor *cursor);
s_rwlock *rwlock_pool_get(s_lock_pool_cursor *cursor);
void mutex_pool_put(s_mutex **lock);
void rwlock_pool_put(s_rwlock **lock);
```

Configuration specifies the two capacities and probe limits. Get returns
an already initialized, unlocked lock. Put consumes a valid lease and
sets its owning pointer to `NULL`; an already-null owning pointer can be
a cleanup no-op. This does not make arbitrary aliased pointers safe to
return twice.

Initialization failure is reported before publishing the pool. Clean
requires stopped users and no outstanding leases; report failure and keep
storage alive if that precondition is not met. Do not wait indefinitely
for borrowers in teardown.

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

Debug builds should record lease ownership and check lifecycle transitions.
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

Allocate, initialize, and touch pool storage during setup. Where the target
needs memory locking or additional native-lock warmup, perform and verify
it outside the timed path. Keep bootstrap/static infrastructure locks
unpooled initially, including synchronization needed to initialize or
destroy the pools themselves.

After startup, keep capacities fixed. Exhaustion is a recoverable
constructor failure, never an instruction to allocate a lock or continue
without protection. Size separate mutex/rwlock reserves from peak concurrent
leases, including long-lived objects and short-lived construction bursts.
Collect get failures, probe counts, and peak leases without introducing
blocking telemetry into get/put; diagnostics and formatting run elsewhere.

Destroy pools only after worker shutdown and all environment, symbol,
buffer, counter, and diagnostic cleanup that can still use their locks.
Document process-global ownership and repeated `kc3_init/kc3_clean` cycles.
Do not assume `env_fork` is an OS fork. Audit real `fork()` users separately;
a multithreaded child must not continue with inherited live pool/native-lock
state without a defined fork/exec or quiescence policy.

## Memory and compatibility

Measured on the current OpenBSD amd64 build:

| Type | Bytes |
| --- | ---: |
| Pointer | 8 |
| `pthread_mutex_t` | 8 |
| `s_mutex` | 16 |
| `pthread_rwlock_t` | 8 |
| `s_rwlock` | 40 |

One million slots of each kind require at least 56 MiB for these KC3 lock
wrappers alone, using 1,048,576 as "one million". Add lease flags, pool
metadata, alignment, cursors, and native pthread backing allocations.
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
   structure sizes, and target atomic behavior.
2. **Pool core.** Add separate slot arrays, explicit initialization,
   per-thread cursors, bounded claim/return, and quiescent cleanup. Keep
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
   document the bounded-get failure contract, and only then enable pools for
   the migrated families by default.

## Verification and acceptance

- Exercise empty, singleton, and full pools; repeated get/put; pointer
  clearing; initialization rollback; and cleanup with outstanding leases.
- Under many threads, verify that each slot has at most one lease and that
  cross-thread returns make it reusable. Force pauses between claim,
  publication, final unlock, and put to expose lifecycle races.
- Verify bounded-probe failure with free slots outside the searched range.
  Count operations so no test accidentally accepts an unbounded retry.
- Check that native init/destroy and allocator calls occur only during pool
  setup/teardown, not in successful or failed timed get/put paths.
- Retain [rwlock_test.c](test/rwlock_test.c) coverage for recursive writers,
  writer-owned reads, multiple readers, writer handoff, and independent
  locks. Add reuse across different writer threads and paired read/write
  releases before return.
- Test object copies, moves, reference releases, borrowed buffers, partial
  construction, marshalling restore failure, and repeated runtime startup
  and shutdown. Invalid lease tests must fail before publishing a slot that
  another object can still use.
- Benchmark get and put separately from lock acquisition, with pinned and
  competing workers, low/high occupancy, and different capacities. Record
  p50/p99/p99.9/maximum observed latency, failure rate, and RSS. Report
  measured maxima as observations, not proofs of a hard deadline.
- Run race and memory sanitizers where supported, plus existing object and
  rwlock tests on threaded and non-threaded builds. Validate the real-time
  claim separately for every supported target architecture/runtime.

The first milestone is complete when migrated objects retain stable lock
pointers, all timed pool paths have bounded work and explicit failure,
ownership tests show no premature reuse, and native lock behavior remains
unchanged.
