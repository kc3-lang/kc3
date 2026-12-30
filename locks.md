# Lock pool implementation plan

Status: implementation plan. The C changes below have not been made.

## Part 1: TODO

- [ ] 1. [Add the lock pool API](#1-add-the-lock-pool-api)
- [ ] 2. [Add lock arrays and free-index vectors](#2-add-lock-arrays-and-free-index-vectors)
- [ ] 3. [Add pool mutex locking helpers](#3-add-pool-mutex-locking-helpers)
- [ ] 4. [Implement pool initialization and rollback](#4-implement-pool-initialization-and-rollback)
- [ ] 5. [Implement lock get and put](#5-implement-lock-get-and-put)
- [ ] 6. [Implement pool cleanup](#6-implement-pool-cleanup)
- [ ] 7. [Add pool build targets and tests](#7-add-pool-build-targets-and-tests)
- [ ] 8. [Connect pool startup and shutdown](#8-connect-pool-startup-and-shutdown)
- [ ] 9. [Use pooled locks in buffers, counters, and sockets](#9-use-pooled-locks-in-buffers-counters-and-sockets)
- [ ] 10. [Replace embedded locks with pointers](#10-replace-embedded-locks-with-pointers)
- [ ] 11. [Update tag constructors, copies, and moves](#11-update-tag-constructors-copies-and-moves)
- [ ] 12. [Update marshalling and structure layouts](#12-update-marshalling-and-structure-layouts)
- [ ] 13. [Add integration tests and verify builds](#13-add-integration-tests-and-verify-builds)

## Part 2: Implementation details

The numbered sections below correspond to the TODO items above.
Implement them in order. Complete the pool and its tests before changing
object constructors. For each object family, change its fields,
constructors, cleanup, copies, moves, and restore paths together.

Implement two process-global pools: one for `s_mutex`, one for `s_rwlock`.
Each has a fixed array of locks, a vector of free indices, and its own
native mutex protecting that vector. Get pops an index; put pushes it.
Objects retain the returned lock pointer until final cleanup.

Get/put perform O(1) bookkeeping without allocation or native lock
initialization. They can wait for the pool mutex; they are not hard
real-time operations. Existing `mutex_lock` and `rwlock_*` operations keep
their current behavior.

### 1. Add the lock pool API

Add the configuration typedef and structure to [types.h](libkc3/types.h):

```c
typedef struct lock_pool_config s_lock_pool_config;

struct lock_pool_config {
  uw mutex_capacity;
  uw rwlock_capacity;
};
```

Create `libkc3/lock_pool.h`, including `types.h`, with these declarations
inside `#if HAVE_PTHREAD`:

```c
bool      lock_pools_init (const s_lock_pool_config *config);
bool      lock_pools_clean (void);
s_mutex * mutex_pool_get (void);
void      mutex_pool_put (s_mutex **mutex);
s_rwlock * rwlock_pool_get (void);
void      rwlock_pool_put (s_rwlock **rwlock);
```

Implement these contracts:

- `init(NULL)` selects one default configuration defined in
  `lock_pool.c`. Explicit configurations support small test pools.
- Repeating init with the same capacities succeeds without rebuilding
  the pools. Different capacities fail while pools are initialized.
- Get returns `NULL` when the pool is uninitialized or empty.
- Put consumes an owned pooled pointer and sets it to `NULL`.
  `put(&null_pointer)` does nothing; a null pointer-to-pointer is an error.
- Clean returns `false` if either pool has outstanding leases. It leaves
  both pools intact in that case.
- First initialization and clean run with users stopped and lifecycle
  calls serialized by the caller. Repeated init checks existing capacities
  under the pool guards and can succeed while objects hold leases.
  Get and put support concurrent callers. Cleanup cannot race any call.

Keep `mutex_init/clean/new/delete` and `rwlock_init/clean/new/delete` for
explicitly unpooled locks. Do not make delete guess a pointer's allocator.

### 2. Add lock arrays and free-index vectors

Create `libkc3/lock_pool.c`. Keep these types private to that file and
inside `#if HAVE_PTHREAD`:

```c
typedef struct mutex_pool_slot {
  s_mutex lock;                 /* First member: pointer converts to slot. */
  u32 index;
  bool leased;
} s_mutex_pool_slot;

typedef struct rwlock_pool_slot {
  s_rwlock lock;
  u32 index;
  bool leased;
} s_rwlock_pool_slot;

typedef struct mutex_pool {
  pthread_mutex_t mutex;        /* Protects the pool, never leased. */
  s_mutex_pool_slot *slot;
  u32 *free_indices;
  uw capacity;
  uw free_count;
  bool ready;
} s_mutex_pool;

typedef struct rwlock_pool {
  pthread_mutex_t mutex;
  s_rwlock_pool_slot *slot;
  u32 *free_indices;
  uw capacity;
  uw free_count;
  bool ready;
} s_rwlock_pool;

static s_mutex_pool g_mutex_pool = {
  .mutex = PTHREAD_MUTEX_INITIALIZER
};
static s_rwlock_pool g_rwlock_pool = {
  .mutex = PTHREAD_MUTEX_INITIALIZER
};
```

`slot` and `free_indices` are separate fixed arrays. `free_count` is the
stack length, so only `free_indices[0 .. free_count - 1]` is active.
The immutable index identifies a slot without searching. The typed put
function identifies which of the two global pools owns it.

Never assign or zero an entire initialized pool control block: it contains
the pool mutex. Never move a slot array after native locks are initialized.

### 3. Add pool mutex locking helpers

[assert.h](libkc3/assert.h) can call KC3 error buffers. Do not use that
assertion path while holding a pool mutex or bootstrapping the pools.
Use direct checks for pool invariants and native guard failures:

```c
static void pool_require (bool condition)
{
  if (! condition)
    abort();
}

static void pool_lock (pthread_mutex_t *mutex)
{
  pool_require(pthread_mutex_lock(mutex) == 0);
}

static void pool_unlock (pthread_mutex_t *mutex)
{
  pool_require(pthread_mutex_unlock(mutex) == 0);
}
```

Include `<stdlib.h>` for `abort`, `calloc`, and `free`. Pool allocation
uses the native allocator directly: KC3 `alloc` can enter memory-leak
tracking, which itself uses locks and buffers.

### 4. Implement pool initialization and rollback

Implement private setup helpers for the two slot types, called by
`lock_pools_init`:

1. Resolve the configuration and handle the already-initialized case.
   Acquire and release each pool guard separately during setup so its
   first-use initialization happens before any get/put call.
2. Reject capacities greater than `UINT32_MAX`. Check every allocation
   multiplication against `SIZE_MAX`. Capacity zero is an empty pool and
   requires no allocation.
3. Allocate zeroed slot arrays and free-index vectors into local variables.
   Do not publish pointers into the global control blocks yet.
4. Initialize each native lock at its final address. Fill its index and
   the corresponding vector entry. Track successful native initializations
   separately for rollback.
5. After both pools succeed, publish their array pointers and capacities,
   set `free_count = capacity`, then set both `ready` flags. No get/put
   callers run during this setup.
6. On failure, destroy only successfully initialized native locks, free
   the local arrays, and return `false`. Neither pool becomes available.

The initialization loops contain these operations:

```c
/* Mutex slot i, in a zeroed allocation. */
if (pthread_mutex_init(&mutex_slots[i].lock.mutex, NULL))
  goto fail;
mutex_initialized++;
mutex_slots[i].lock.ready = true;
mutex_slots[i].index = (u32) i;
mutex_indices[i] = (u32) i;

/* Rwlock slot i, in a separate zeroed allocation. */
if (pthread_rwlock_init(&rwlock_slots[i].lock.rwlock, NULL))
  goto fail;
rwlock_initialized++;
rwlock_slots[i].lock.ready = true;
rwlock_slots[i].lock.self = &rwlock_slots[i].lock;
rwlock_slots[i].index = (u32) i;
rwlock_indices[i] = (u32) i;
```

Do not call the current `mutex_init` here: it logs and aborts on native
initialization failure. The direct calls above allow setup to return
`false` before an environment exists. Preserve the wrapper initialization
performed by [mutex.c](libkc3/mutex.c) and [rwlock.c](libkc3/rwlock.c),
including `ready`, zero recursion count, and `self`.

### 5. Implement lock get and put

Implement the mutex operations as follows:

```c
s_mutex * mutex_pool_get (void)
{
  s_mutex_pool *pool = &g_mutex_pool;
  s_mutex *result = NULL;
  u32 index;

  pool_lock(&pool->mutex);
  if (pool->ready && pool->free_count) {
    index = pool->free_indices[--pool->free_count];
    pool_require(index < pool->capacity);
    pool_require(! pool->slot[index].leased);
    pool->slot[index].leased = true;
    result = &pool->slot[index].lock;
  }
  pool_unlock(&pool->mutex);
  return result;
}

void mutex_pool_put (s_mutex **mutex)
{
  s_mutex_pool *pool = &g_mutex_pool;
  s_mutex_pool_slot *slot;

  pool_require(mutex != NULL);
  if (! *mutex)
    return;
  /* Precondition: *mutex is a live lease from mutex_pool_get(). */
  slot = (s_mutex_pool_slot *) *mutex;
  pool_lock(&pool->mutex);
  pool_require(pool->ready);
  pool_require(slot->index < pool->capacity);
  pool_require(slot == &pool->slot[slot->index]);
  pool_require(slot->leased);
  pool_require(pool->free_count < pool->capacity);
  *mutex = NULL;
  slot->leased = false;
  pool->free_indices[pool->free_count++] = slot->index;
  pool_unlock(&pool->mutex);
}
```

Implement `rwlock_pool_get/put` with the same operations on
`g_rwlock_pool` and `s_rwlock_pool_slot`. Do not call `rwlock_init`,
`rwlock_clean`, or the rwlock owner-metadata mutex from these functions.

Keep actual lock acquisition outside these functions. The caller must
finish the last unlock and exclude all remaining users and waiters before
put. Do not reset a lock to hide outstanding ownership. A lease belongs
to the object's lifetime, not to one lock/unlock interval.

The checks detect a duplicate return while the slot is still free. They
do not make foreign pointers valid or detect an old alias after the slot
has been leased again. Callers must return only the owning pointer.

### 6. Implement pool cleanup

In `lock_pools_clean`:

1. With users stopped, check each pool under its own mutex. If either
   initialized pool has `free_count != capacity`, return `false` without
   changing either pool.
2. Mark both pools unavailable. Release each guard before native lock
   destruction or freeing arrays; never hold both guards together.
3. Destroy each initialized native lock. Treat native destroy failure as
   a programming error through `pool_require`; do not free a lock whose
   destruction failed. Use the same rule for initialization rollback.
4. Free the slot arrays and vectors. Clear their pointers, capacities,
   and counts. Keep both statically initialized pool mutexes alive.
5. Return `true`. Calling clean on already-clean pools also succeeds.

This gives a complete init/get/put/clean/init cycle without copying or
reinitializing the two pool guards.

### 7. Add pool build targets and tests

Run `./update_sources` from `libkc3/` to regenerate `sources.mk` and
`sources.sh`, then regenerate the configured build dependencies using the
existing configure options. Add `lock_pool.h` to the public umbrella
header [kc3.h](libkc3/kc3.h).

Add `test/lock_pool/main.c` and a small Makefile in that directory. Add
release/debug targets to [test/Makefile](test/Makefile). Keep this runner
independent of `kc3_init`: the normal [test main](test/libkc3_test.c)
initializes an environment before running tests, so it cannot destroy or
exhaust the production pools safely. Keep the extra `main` outside
`test/*.c`, which `test/update_sources` collects into the normal runner.

Implement these tests using capacities 0, 1, and 3:

- Acquire all slots: each pointer is distinct; the next get is `NULL`.
- Return the middle slot: its owning pointer becomes `NULL`; the next get
  returns that exact address.
- Return all three in a chosen order: subsequent gets follow LIFO order.
- Return an already-null owner: pool contents do not change.
- Clean with one live lease: clean fails and both pools remain usable.
- Return all leases, clean, and initialize again.
- Repeat init with the same configuration while a lease exists; it must
  preserve that lease. Reject a different configuration without changes.
- In a separate test process, return an alias after its lease has already
  been put and before reuse; verify rejection before a second stack push.
- Inject allocation/native-init failure at each setup stage through
  test-build wrappers; verify complete rollback and successful retry.
- Return a lease from another thread and repeatedly contend on both
  pools. Track live pointers in the test to detect simultaneous reuse.
- Reuse a rwlock across writer threads. Check recursive writes,
  writer-owned reads, and balanced unlocks using the cases already in
  [rwlock_test.c](test/rwlock_test.c).
- Count allocator and native init/destroy calls through test wrappers:
  successful and empty get/put operations must add zero calls.

### 8. Connect pool startup and shutdown

In [env.c](libkc3/env.c), call `lock_pools_init(NULL)` at the beginning
of `env_init`, before `memleak_init`, `stacktrace_new`, symbol setup, or
buffer construction. Return `NULL` if setup fails. Keep the call under
`#if HAVE_PTHREAD`. This also covers callers that use `env_init` directly;
adding initialization only to `kc3_init` would miss them.

Keep pools process-global across environment creation and cleanup.
`env_clean` and `env_fork_clean` return their objects' leases but do not
destroy the pools. An environment initialization failure must not tear
down pools used by another environment.

At final process shutdown, call `lock_pools_clean` after workers have
stopped and after the last `kc3_clean`. Wire this into
[ikc3_kc3s.c](ikc3/ikc3_kc3s.c), [kc3c.c](kc3c/kc3c.c), and the main
test runner. Follow other `kc3_clean` call sites to add the same final
cleanup where they own process shutdown. Treat `false` as an unreleased
lease; do not free the pool anyway.

Keep `g_memleak_mutex`, `g_counters_mutex`, `g_rwlock_owner_mutex`, and
the temporary stack rwlock in [memleak.c](libkc3/memleak.c) unpooled.

### 9. Use pooled locks in buffers, counters, and sockets

Make these replacements with matching failure cleanup in the same patch:

| File and function | Allocation change | Final cleanup change |
| --- | --- | --- |
| [buf.c](libkc3/buf.c): `buf_init`, `buf_init_const` | `rwlock_new()` to `rwlock_pool_get()` | `buf_clean`: return an owned lease |
| [counter.c](libkc3/counter.c): `counter_init` | `mutex_new()` to `mutex_pool_get()` | `mutex_pool_put(&counter->mutex)` |
| [socket_buf.c](libkc3/socket_buf.c): `socket_buf_init` | `mutex_new()` to `mutex_pool_get()` | `mutex_pool_put(&sb->closed_mutex)` |

For buffers, add `bool rwlock_owned` beside `s_buf.rwlock` in `types.h`.
Set it only after successful pool get. Zero-initialized manually built
buffers borrowing a stack lock leave it false. Change the lock portion of
`buf_clean` to:

```c
#if HAVE_PTHREAD
  if (buf->rwlock_owned)
    rwlock_pool_put(&buf->rwlock);
  else
    buf->rwlock = NULL;
  buf->rwlock_owned = false;
#endif
```

Update every direct assignment to a buffer's rwlock to set the correct
ownership flag. Buffer moves transfer both fields and clear the source
if it remains subject to cleanup. Borrowed views never acquire ownership.

Retain `counter_init`'s existing `tag_clean` on lock allocation failure.
Retain `socket_buf_init`'s `clean` path, which must return its mutex and
both buffers' rwlocks after any later failure. Update error text naming
`mutex_new` to name the pool operation.

Also fix unchecked `buf_init` calls in `buf.c` before continuing: an empty
rwlock pool makes these fail. Propagate the existing function's error
result and release any source-buffer lock held by that path.

### 10. Replace embedded locks with pointers

Apply the following mechanical changes to each active field:

```c
/* types.h */
s_mutex mutex;                  /* before */
s_mutex *mutex;                 /* after */

/* Constructor: replace mutex_init(&object->mutex). */
if (! (object->mutex = mutex_pool_get()))
  goto clean;

/* Access: remove address-of. */
mutex_lock(object->mutex);
mutex_unlock(object->mutex);

/* Final cleanup: after the last unlock. */
mutex_pool_put(&object->mutex);
```

Use `s_rwlock *`, `rwlock_pool_get`, and `rwlock_pool_put` for rwlocks.
Use this order and include the listed call sites:

| Family | Fields in `types.h` | Implementation files |
| --- | --- | --- |
| Tuples and vars | `s_tuple.mutex`, `s_var.mutex` | `tuple.c`, `var.c` |
| Calls and callables | `s_call.mutex`, `s_callable.mutex`, `s_cfn.cif_mutex` | `call.c`, `callable.c`, `cfn.c`, callable cleanup in `env.c` |
| Structs and types | `s_struct.mutex`, `s_struct_type.mutex` | `struct.c`, `struct_type.c`, their pointer wrappers |
| Hash tables | `s_ht.rwlock`, `s_ht.ref_count_mutex`, `s_sym_ht.rwlock` | `ht.c`, `sym_ht.c`, `ops.c`, table callers |
| Facts | `s_facts.rwlock`, `s_facts.ref_count_mutex` | `facts.c`, facts query/transaction/connection code, `env.c` |
| Facts-with cursor | `s_facts_with_cursor.mutex` | `facts_with.c`, `facts_with_cursor.c` |
| Environment counters | `next_facts_id_mutex`, `next_pointer_id_mutex`, `next_var_id_mutex` | `env.c`, `var.c`, identity-counter callers |

For each row:

1. Zero the owning pointers before any constructor failure can reach
   cleanup. Acquire all required leases before publishing the object.
2. If a second get fails, put the first lease and clean completed payloads.
3. Replace address-of uses and embedded `.ready` checks. A null pointer
   represents an absent lease; a published object requiring a lock must
   always have one.
4. Give independent copies fresh leases. Shared references keep the
   existing owner's lock. Move pointers without native init/destroy.
5. Update the family's `marshall_read.c` paths and tests in the same
   change, then rebuild before starting the next row.

In `env_fork.c`, preserve the current `identity_env` sharing: the clone
uses the owner's identity counters and must not return their locks.
Initialize an owning environment's counter locks before operations that
can create vars or assign identities.

Leave the unused `s_array.mutex`, TODO list/cow mutex fields, and the raw
`s_facts_cursor` pthread mutex outside this migration. They are separate
from replacing currently active `s_mutex`/`s_rwlock` ownership.

### 11. Update tag constructors, copies, and moves

Change `s_tag.ref_count_mutex` to `s_mutex *` in `types.h`. Update
[tag.c](libkc3/tag.c), [tag_init.rb](libkc3/tag_init.rb), and all tag
restore paths together.

1. Heap-tag constructors and `tag_init` acquire one mutex lease. Inline
   tags with `ref_count == 0` keep a null pointer and consume no mutex
   slot. Propagate get failure through callers of `tag_init` that
   currently assume native initialization always succeeds.
2. In generated `def_tag_new`, zero the allocated tag, get the mutex
   before payload construction, and put it on each generated payload
   initialization failure before freeing the tag. Publish `ref_count = 1`
   only after successful construction.
3. In `tag_clean`, replace `.ref_count_mutex.ready` checks with pointer
   checks. Return the lease only after the final reference decrement and
   final mutex unlock. Non-final decrements leave the lease attached.
4. Update tag copies to obtain a separate lock. Update `env_tag_move`
   in `env.c` to transfer the existing pointer instead of cleaning and
   reinitializing a native mutex:

```c
tag_clean(dest);
dest->type = src->type;
dest->data = src->data;
dest->ref_count = src->ref_count;
dest->ref_count_mutex = src->ref_count_mutex;
*src = (s_tag) {0};
```

5. Regenerate through the existing `libkc3/gen.mk` rule:

```sh
make -C libkc3 tag_init.c tag_init.h list_init.c list_init.h
```

Review all four outputs: the generator also writes list initializers.
Add a failure test for exhausted mutex capacity during heap-tag creation
and a move test proving that only the destination returns the lease.

### 12. Update marshalling and structure layouts

After the per-family changes, search [marshall_read.c](libkc3/marshall_read.c)
for remaining `mutex_init`, `mutex_new`, and `rwlock_init` calls. Each
restored migrated owner must acquire a pool lease; each failure must put
all leases already acquired for the unpublished object.

Check `mutex_marshall_read` in `mutex.c` and its callers: it currently
returns a `mutex_new` allocation. Change callers that restore pooled
fields to obtain pooled locks; retain the unpooled contract for any
remaining standalone lock owners. Do not return an unpooled pointer to a
destructor now using pool put.

Remove restore-time native clean/reinit sequences used to move embedded
locks. Transfer the lock pointer with the temporary object's ownership,
then clear the temporary. Do not serialize pool pointers, slot indices,
or the buffer ownership flag; rebuild those runtime fields on restore.

Rebuild all C consumers after changing `types.h`. Update generated layout
metadata and any dump-format layout/version checks affected by the new
sizes. Add round-trip restore tests for migrated types and rollback tests
that exhaust either pool during restoration.

### 13. Add integration tests and verify builds

After regenerating source lists and configured dependencies, build and run
the new standalone pool tests, then the existing core tests:

```sh
make -C libkc3 build debug
make -C test build debug
make -C test test_libkc3 test_libkc3_debug
```

Add integration cases for partial buffer/socket construction, independent
copies, shared references, tag moves, borrowed buffers, environment
startup failure, and repeated runtime startup/shutdown. Each case must
return its owned leases exactly once. Keep the existing rwlock behavior
tests passing. Build the new code and migrated call sites with
`HAVE_PTHREAD=0` as well; guard pool declarations and calls consistently.

Search migrated files for remaining address-of lock operations and native
new/delete calls. Inspect each remaining match against its owner; static
and stack locks deliberately remain unpooled.

Record actual memory using the implemented layouts:

```c
mutex_capacity * (sizeof(s_mutex_pool_slot) + sizeof(u32)) +
rwlock_capacity * (sizeof(s_rwlock_pool_slot) + sizeof(u32)) +
sizeof(s_mutex_pool) + sizeof(s_rwlock_pool)
```

That expression counts the pool arrays and control blocks. Measure native
pthread backing storage separately. Keep default capacities in one place;
pool exhaustion returns constructor failure and never grows the arrays.
