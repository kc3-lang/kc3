# Lock pool implementation plan

Status: implementation in progress. Sections 2.1 through 2.12 are complete.

## 1. TODO

- [x] 1.1. [Add generic pool templates](#21-add-generic-pool-templates)
- [x] 1.2. [Add sed generation rules](#22-add-sed-generation-rules)
- [x] 1.3. [Add typed slots and free-index vectors](#23-add-typed-slots-and-free-index-vectors)
- [x] 1.4. [Add pool mutex helpers](#24-add-pool-mutex-helpers)
- [x] 1.5. [Implement pool initialization and rollback](#25-implement-pool-initialization-and-rollback)
- [x] 1.6. [Implement pool get and put](#26-implement-pool-get-and-put)
- [x] 1.7. [Implement pool cleanup](#27-implement-pool-cleanup)
- [x] 1.8. [Add mutex and rwlock pool adapters](#28-add-mutex-and-rwlock-pool-adapters)
- [x] 1.9. [Add generation and pool tests](#29-add-generation-and-pool-tests)
- [x] 1.10. [Connect pool startup and shutdown](#210-connect-pool-startup-and-shutdown)
- [x] 1.11. [Use pooled locks in buffers, counters, and sockets](#211-use-pooled-locks-in-buffers-counters-and-sockets)
- [x] 1.12. [Replace embedded locks with pointers](#212-replace-embedded-locks-with-pointers)
- [ ] 1.13. [Update tag constructors, copies, and moves](#213-update-tag-constructors-copies-and-moves)
- [ ] 1.14. [Update marshalling and structure layouts](#214-update-marshalling-and-structure-layouts)
- [ ] 1.15. [Add integration tests and verify builds](#215-add-integration-tests-and-verify-builds)

## 2. Implementation details

Each TODO item in section 1 links to its matching subsection in section 2.
Implement the generic templates and tests first, then migrate lock owners
one family at a time, including their failure and restore paths.

Generate typed pools from `libkc3/pool.h.in` and `libkc3/pool.c.in` using
sed substitutions for `_TYPE$` and `_NAME$`. Mutex and rwlock pools are
the first two specializations; the templates also support other types.
Each generated pool has a fixed slot array, a vector of free indices,
and one dedicated mutex protecting that vector in threaded builds.

Get pops an index and returns the address of the stored value. Put pushes
the index and clears the owning pointer. Neither operation allocates or
initializes/destroys values. Bookkeeping is O(1), but waiting for the pool
mutex can block. Objects retain their lock pointer until final cleanup.

### 2.1. Add generic pool templates

Implemented the API declarations in [pool.h.in](libkc3/pool.h.in) and
the source scaffold in [pool.c.in](libkc3/pool.c.in). Sed-generated mutex,
rwlock, and `uw` versions pass C11 syntax and API signature checks with
`HAVE_PTHREAD=1` and `HAVE_PTHREAD=0`.

Create `libkc3/pool.h.in` and `libkc3/pool.c.in`. Follow
[set.h.in](libkc3/set.h.in), [set.c.in](libkc3/set.c.in), and
[skiplist_node.h.in](libkc3/skiplist_node.h.in) for placeholder spelling,
generated-file comments, include guards, and symbol names.

| Placeholder | Meaning | Mutex substitution | Rwlock substitution |
| --- | --- | --- | --- |
| `_TYPE$` | Complete C type stored in each slot | `s_mutex` | `s_rwlock` |
| `_NAME$` | Identifier used in generated filenames and symbols | `mutex` | `rwlock` |

Use `_TYPE$` for the value and pointer types, not `s__NAME$`: a pool of
`uw`, for example, has `_TYPE$ = uw` and `_NAME$ = uw`. Include `types.h`
and `_NAME$.h` so the value type is defined. Additional types supply a
matching header; use a typedef when the type needs a complex declarator.

Put this API in `pool.h.in`:

```c
/* Gen from pool.h.in NAME=_NAME$ TYPE=_TYPE$ */
#ifndef LIBKC3_POOL___NAME$_H
#define LIBKC3_POOL___NAME$_H

#include "types.h"
#include "_NAME$.h"

bool pool_init___NAME$ (uw capacity,
                       bool (*init)(_TYPE$ *),
                       void (*clean)(_TYPE$ *));
bool pool_can_clean___NAME$ (void);
bool pool_clean___NAME$ (void);
_TYPE$ * pool_get___NAME$ (void);
void pool_put___NAME$ (_TYPE$ **value);

#endif /* LIBKC3_POOL___NAME$_H */
```

In `pool.c.in`, use the corresponding generated-file comment and
`#include "pool___NAME$.h"`. For mutexes these become `pool__mutex.h`,
`pool_get__mutex`, and the other `pool_*__mutex` functions. Each generated
specialization owns one process-global pool.

Pass optional typed initialization and cleanup callbacks at setup. They
run only during setup, rollback, and teardown. The template must not
assume that `_TYPE$` has lock fields or that `_NAME$_init` has a particular
signature. A plain `uw` pool can pass `NULL` callbacks. Only `_TYPE$` and
`_NAME$` substitutions are needed to generate another specialization.

### 2.2. Add sed generation rules

Implemented in [gen.mk](libkc3/gen.mk). `make gen` produces
`pool__mutex.c`, `pool__mutex.h`, `pool__rwlock.c`, and `pool__rwlock.h`.
Verified exact template substitutions, unchanged outputs on a second run,
and regeneration dependencies on each template and `gen.mk`.

Follow `SED_FACT`, `SED_UW`, and their rules in
[gen.mk](libkc3/gen.mk). Add these four outputs to `GENERATED_FILES`
before the existing `gen: ${GENERATED_FILES}` target. For example, append
this block immediately after the existing variable assignment:

```make
GENERATED_FILES += \
	pool__mutex.c pool__mutex.h \
	pool__rwlock.c pool__rwlock.h

SED_POOL_MUTEX = sed \
	-e 's/_NAME[$$]/mutex/g' \
	-e 's/_TYPE[$$]/s_mutex/g'

SED_POOL_RWLOCK = sed \
	-e 's/_NAME[$$]/rwlock/g' \
	-e 's/_TYPE[$$]/s_rwlock/g'

pool__mutex.h: pool.h.in gen.mk
	${SED_POOL_MUTEX} < pool.h.in > pool__mutex.h

pool__mutex.c: pool.c.in gen.mk
	${SED_POOL_MUTEX} < pool.c.in > pool__mutex.c

pool__rwlock.h: pool.h.in gen.mk
	${SED_POOL_RWLOCK} < pool.h.in > pool__rwlock.h

pool__rwlock.c: pool.c.in gen.mk
	${SED_POOL_RWLOCK} < pool.c.in > pool__rwlock.c
```

Keep the literal placeholders `_TYPE$` and `_NAME$` in the `.in` files.
In a make recipe, `[$$]` becomes `[$]` before sed runs; this matches the
literal dollar sign. A direct shell command uses `[$]` instead:

```sh
sed -e 's/_NAME[$]/mutex/g' -e 's/_TYPE[$]/s_mutex/g' \
  libkc3/pool.h.in > libkc3/pool__mutex.h
```

Use the existing generation entry point for normal development:

```sh
make gen
```

The root [Makefile](Makefile) delegates this to `make -C libkc3 gen`.
Both generated files depend on their `.in` template and `gen.mk`, just
like the existing set rules. Edit templates and sed expressions, then
regenerate the outputs. Do not maintain a separate handwritten pool
implementation for each type.

### 2.3. Add typed slots and free-index vectors

Implemented the private slot and pool structures in
[pool.c.in](libkc3/pool.c.in) and regenerated both lock specializations.
Representation probes verify first-member layout and alignment for mutex,
rwlock, and `uw` specializations with `HAVE_PTHREAD=1` and
`HAVE_PTHREAD=0`. Define the process-global instance in section 2.4 with
its first user, so this step compiles without unused-variable errors.

Put the private representation in `pool.c.in`:

```c
typedef struct pool_slot___NAME$ {
  _TYPE$ value;
  u32 index;
  bool leased;
} s_pool_slot___NAME$;

typedef struct pool___NAME$ {
#if HAVE_PTHREAD
  pthread_mutex_t mutex;
#endif
  s_pool_slot___NAME$ *slot;
  u32 *free_indices;
  uw capacity;
  uw free_count;
  bool ready;
  bool (*init)(_TYPE$ *);
  void (*clean)(_TYPE$ *);
} s_pool___NAME$;
```

`slot` and `free_indices` are separate fixed arrays. `free_count` is the
stack length; only `free_indices[0 .. free_count - 1]` is active. The
immutable index identifies a slot without searching. The generated put
function identifies the pool belonging to that specialization.

Never move an initialized slot array. Never assign or zero an entire
initialized pool control block: it contains the pool mutex. Put the
`HAVE_PTHREAD` condition around synchronization only, so the generic pool
also works without threads. Keep actual lock adapters conditional.

### 2.4. Add pool mutex helpers

Implemented the helpers and process-global instance in
[pool.c.in](libkc3/pool.c.in). Implemented `pool_can_clean` from section 2.7
alongside them so every helper has a caller in both threaded and
non-threaded builds.

Release and debug library builds pass. Probes cover observer states,
mutex exclusion and contention, and aborts on failed invariants or native
mutex errors. Mutex, rwlock, and `uw` specializations pass in release and
debug modes with `HAVE_PTHREAD=1` and `HAVE_PTHREAD=0`.

Add static helpers in `pool.c.in`. Each generated C file gets its own
private copies. Avoid [assert.h](libkc3/assert.h) here: its diagnostics
can use KC3 buffers and recursively enter the pools.

```c
static s_pool___NAME$ g_pool___NAME$ = {
#if HAVE_PTHREAD
  .mutex = PTHREAD_MUTEX_INITIALIZER,
#endif
  .ready = false
};

static void pool_require (bool condition)
{
  if (! condition)
    abort();
}

static void pool_lock (s_pool___NAME$ *pool)
{
#if HAVE_PTHREAD
  pool_require(pthread_mutex_lock(&pool->mutex) == 0);
#else
  (void) pool;
#endif
}

static void pool_unlock (s_pool___NAME$ *pool)
{
#if HAVE_PTHREAD
  pool_require(pthread_mutex_unlock(&pool->mutex) == 0);
#else
  (void) pool;
#endif
}

bool pool_can_clean___NAME$ (void)
{
  s_pool___NAME$ *pool = &g_pool___NAME$;
  bool result;

  pool_lock(pool);
  pool_require(pool->free_count <= pool->capacity);
  result = ! pool->ready || pool->free_count == pool->capacity;
  pool_unlock(pool);
  return result;
}
```

Include `<stdlib.h>` and use `calloc/free` directly for pool storage.
KC3 `alloc` can enter memory-leak tracking, which itself uses locks and
buffers. Never run value callbacks or allocation while holding the pool
mutex. Get and put use the guard only for the vector and lease state.

### 2.5. Implement pool initialization and rollback

Implemented `pool_init___NAME$` in [pool.c.in](libkc3/pool.c.in) and
regenerated both lock specializations. Release and debug library builds
pass. Probes cover capacities 0, 1, and 3, rejected oversized requests,
optional callbacks, both allocation failures, callback failures at each
slot, reverse-order rollback, and a successful retry. They also verify
stable value addresses, unchanged existing leases on repeated setup, and
that allocation and callbacks run outside the pool guard. All checks pass
for mutex, rwlock, and `uw` in release and debug modes with threads enabled
and disabled.

Implement `pool_init___NAME$` in `pool.c.in`:

1. Acquire and release the pool guard during setup, before any get/put
   call. If already ready, compare capacity and callback pointers under
   the guard: an identical configuration succeeds; a different one fails.
2. Reject capacity above `UINT32_MAX` and allocation-size overflow against
   `SIZE_MAX`. Capacity zero is valid and needs no arrays.
3. Allocate zeroed slots and a free-index vector into local variables.
   Do not publish them into `g_pool___NAME$` yet.
4. Initialize values at their final addresses, outside the pool guard:

```c
if (init && ! init(&slots[i].value))
  goto fail;
initialized++;
slots[i].index = (u32) i;
free_indices[i] = (u32) i;
```

5. After every value succeeds, publish the arrays, capacity, callbacks,
   and `free_count = capacity`, then mark the pool ready.
6. On failure, invoke `clean` for completed values in reverse order when
   the callback is non-null, free the arrays, and return `false`. The
   failing initializer must release its own partially created resources.

First initialization and teardown require stopped users and serialized
lifecycle calls. Repeated initialization can check an existing pool while
leases exist, but cannot race teardown. No allocation, initialization
callback, or resizing is permitted in get/put.

### 2.6. Implement pool get and put

Implemented both operations in [pool.c.in](libkc3/pool.c.in) and
regenerated both lock specializations. Release and debug library builds
pass. Probes cover uninitialized and exhausted pools, capacities 0, 1,
and 3, distinct leases, LIFO reuse, preserved values, cleared owning
pointers, null-owner returns, and invariant failures including duplicate
returns before reuse. They verify zero allocation and callback calls
during get/put, returns from another thread, and six-thread contention.
Mutex, rwlock, and `uw` specializations pass in release and debug modes
with threads enabled and disabled; contention checks use threaded builds.

Implement the algorithm once in `pool.c.in`:

```c
_TYPE$ * pool_get___NAME$ (void)
{
  s_pool___NAME$ *pool = &g_pool___NAME$;
  _TYPE$ *result = NULL;
  u32 index;

  pool_lock(pool);
  pool_require(pool->free_count <= pool->capacity);
  if (pool->ready && pool->free_count) {
    index = pool->free_indices[--pool->free_count];
    pool_require(index < pool->capacity);
    pool_require(! pool->slot[index].leased);
    pool->slot[index].leased = true;
    result = &pool->slot[index].value;
  }
  pool_unlock(pool);
  return result;
}

void pool_put___NAME$ (_TYPE$ **value)
{
  s_pool___NAME$ *pool = &g_pool___NAME$;
  s_pool_slot___NAME$ *slot;

  pool_require(value != NULL);
  if (! *value)
    return;
  slot = (s_pool_slot___NAME$ *) *value;
  pool_lock(pool);
  pool_require(pool->ready);
  pool_require(slot->index < pool->capacity);
  pool_require(slot == &pool->slot[slot->index]);
  pool_require(slot->leased);
  pool_require(pool->free_count < pool->capacity);
  *value = NULL;
  slot->leased = false;
  pool->free_indices[pool->free_count++] = slot->index;
  pool_unlock(pool);
}
```

Get returns `NULL` for an uninitialized or empty pool. Put of an
already-null owning pointer is a no-op. A non-null put requires a pointer
returned by this exact specialization. The lease checks do not validate
foreign pointers or detect stale aliases after reuse.

Put retains the value's initialized storage and does not reset or clean
it. Callers must finish all use before returning it and establish the
state required for reuse. For locks, finish the last unlock and exclude
all owners, readers, and waiters before put. Never reset a lock to hide
outstanding ownership.

### 2.7. Implement pool cleanup

Implemented `pool_clean___NAME$` in [pool.c.in](libkc3/pool.c.in) and
regenerated both lock specializations. Release and debug library builds
pass. Probes cover unchanged live leases after rejected cleanup, optional
callbacks, exactly-once value cleanup, both storage frees, cleared pool
state, callbacks outside the guard, repeated cleanup, and reinitialization
after cleanup or failed setup. Mutex, rwlock, and `uw` specializations pass
in release and debug modes with threads enabled and disabled. Separate
checks exercise native mutex and rwlock initialization, locking, and
destruction across repeated pool lifecycles.

The `pool_can_clean___NAME$` observer was implemented in section 2.4.
Implement `pool_clean___NAME$` in `pool.c.in` using the same guarded
state check:

1. `pool_can_clean___NAME$` checks under the guard whether the pool is
   uninitialized or has `free_count == capacity`. It is only a snapshot;
   callers must stop users before relying on it for teardown.
2. `pool_clean___NAME$` performs the same check itself. Return `false`
   without changes if leases remain; return `true` if already clean.
3. Save both arrays, the capacity, and the cleanup callback in locals.
   Under the guard, mark the pool unavailable and clear its array
   pointers, capacity, free count, and callback pointers. Release the
   guard before running callbacks or freeing storage.
4. Run the saved cleanup callback once per value in reverse slot order,
   if supplied, then free both saved arrays. Keep the dedicated pool
   mutex initialized.
5. Return `true`, allowing a later initialization cycle.

Cleanup callbacks must complete successfully or terminate on an invariant
failure. They must not leave live resources in freed storage. Use the
same callback contract during initialization rollback.

### 2.8. Add mutex and rwlock pool adapters

Implemented [lock_pool.c](libkc3/lock_pool.c),
[lock_pool.h](libkc3/lock_pool.h), and `s_lock_pool_config` in
[types.h](libkc3/types.h). Registered the adapters in the source lists,
regenerated configured dependencies with unchanged compiler settings, and
included the API from [kc3.h](libkc3/kc3.h).

Release and debug builds pass. Probes inject native initialization and
destruction failures, verify rollback and retry, preserve live leases on
repeated setup or rejected cleanup, and exercise zero-capacity pools.
Library API checks cover defaults, recursive writers, writer-owned reads,
and rwlock reuse by another thread. The adapter also compiles with
`HAVE_PTHREAD=0` and introduces no pthread references in that mode.

Keep `libkc3/lock_pool.h` and `libkc3/lock_pool.c` as the lock-specific
adapter and lifecycle coordinator. All slot/vector code lives in the
`.in` templates. Add `s_lock_pool_config` to [types.h](libkc3/types.h):

```c
typedef struct lock_pool_config s_lock_pool_config;

struct lock_pool_config {
  uw mutex_capacity;
  uw rwlock_capacity;
};
```

Retain this application-facing API under `#if HAVE_PTHREAD`, so object
migration uses the same get/put calls throughout this plan:

```c
bool      lock_pools_init (const s_lock_pool_config *config);
bool      lock_pools_clean (void);
s_mutex * mutex_pool_get (void);
void      mutex_pool_put (s_mutex **mutex);
s_rwlock * rwlock_pool_get (void);
void      rwlock_pool_put (s_rwlock **rwlock);
```

Include the generated `pool__mutex.h` and `pool__rwlock.h` in
`lock_pool.c`. The get/put adapters only delegate:

```c
s_mutex * mutex_pool_get (void)
{
  return pool_get__mutex();
}

void mutex_pool_put (s_mutex **mutex)
{
  pool_put__mutex(mutex);
}
```

Do the same for rwlocks. Supply typed setup callbacks to the generated
initializers; preserve the current wrapper fields:

```c
static bool mutex_pool_value_init (s_mutex *value)
{
  if (pthread_mutex_init(&value->mutex, NULL))
    return false;
  value->ready = true;
  return true;
}

static bool rwlock_pool_value_init (s_rwlock *value)
{
  if (pthread_rwlock_init(&value->rwlock, NULL))
    return false;
  value->count = 0;
  value->ready = true;
  value->self = value;
  return true;
}
```

The template provides zeroed storage before these callbacks. Cleanup
callbacks call the corresponding native destroy operation and clear
`ready`; abort on native destroy failure. Do not call the current
`mutex_init` for setup: it logs and aborts on initialization failure,
whereas pool setup must return failure before an environment exists.

In `lock_pools_init`, resolve `NULL` to 65,536 mutexes and 65,536 rwlocks.
An explicit `s_lock_pool_config` supplies different capacities. Keep the
default configuration in `g_lock_pools_default_config` and copy the active
configuration into `g_lock_pools_config` only after both pools succeed.
Use `g_lock_pools_ready` to distinguish active and uninitialized state.
Call `pool_init__mutex` and `pool_init__rwlock` with their capacities and
callbacks. If the second fails, clean the newly initialized first pool.
Handle repeated setup before creating either pool: matching configuration
succeeds unchanged; a different one fails. Do not destroy an existing
pool during a failed repeated setup. First setup has no concurrent users.
Serialize coordinator initialization and cleanup calls. The coordinator
owns the lifecycle of the generated mutex and rwlock specializations.

In `lock_pools_clean`, with users stopped, check both generated
`pool_can_clean` functions before cleaning either pool. If either fails,
return `false` with both pools intact. Otherwise clean the rwlock pool,
then the mutex pool, and clear the active configuration and ready flag.
Abort if cleanup fails after successful preflight: with users stopped,
that indicates a violated lifecycle invariant. No operation holds two
pool mutexes at once.

Keep native `mutex_init/clean/new/delete` and `rwlock_init/clean/new/delete`
for explicitly unpooled objects. Preserve recursive rwlock behavior in
[rwlock.c](libkc3/rwlock.c). No value callback runs in get/put.

### 2.9. Add generation and pool tests

Implemented the standalone runner in
[test/lock_pool/main.c](test/lock_pool/main.c), with allocation and native
callback probes in [probe.c](test/lock_pool/probe.c). It uses the configured
release/debug compiler flags and real mutex/rwlock operations without
calling `kc3_init`. The existing [rwlock_test.c](test/rwlock_test.c)
coverage is retained.

[generation.sh](test/lock_pool/generation.sh) checks the real `gen.mk`
rules in an isolated fixture, including unchanged runs, changes to each
template, and changes to sed expressions. It generates mutex, rwlock,
and `uw` sources into the test build directory for compilation.

Verified release, debug, and non-threaded `uw` tests with
`make -C test/lock_pool check`. The parent test Makefile exposes
`test_lock_pool` and `test_lock_pool_debug`, also called by `test` and
`test_debug` respectively.

Source registration, configured dependencies, and the `kc3.h` include
were completed in section 2.8 so the adapters are already built and
available through the library API.

Run `make gen`, then run `./update_sources` from `libkc3/` to regenerate
`sources.mk` and `sources.sh`. Include the generated `.c` and `.h` outputs
in the build; the `.in` files are inputs, not translation units.
Regenerate configured dependencies with the existing configure options,
and include `lock_pool.h` from [kc3.h](libkc3/kc3.h).

Add `test/lock_pool/main.c` and a Makefile in that directory, with
release/debug targets from [test/Makefile](test/Makefile). Keep the runner
independent of `kc3_init`: the normal [test main](test/libkc3_test.c)
already owns pooled runtime objects. Keep the extra `main` outside
`test/*.c`, which the normal source-list generator collects.

Test generation as well as runtime behavior:

- Generate and compile both lock specializations. No `_TYPE$` or `_NAME$`
  token may remain in an output, including guards, includes, or comments.
- Generate a third specialization with `_TYPE$ = uw` and `_NAME$ = uw`
  into the test build directory using the same two templates. Compile it
  against `uw.h` and exercise it with null callbacks. This checks that
  the templates do not assume lock fields or native lock initialization.
- Generate all outputs twice and compare them. Changing either template
  or its sed expressions must rebuild the affected outputs through
  `make gen`; an unchanged second run must not change their contents.
- Exercise capacities 0, 1, and 3: distinct live pointers, exact exhaustion,
  LIFO reuse, return in arbitrary order, and clearing the owning pointer.
- Clean with an outstanding lease: cleanup fails without invalidating
  values. Return all leases, clean, and initialize again.
- Repeat setup with identical capacity/callbacks while a lease exists;
  preserve it. Reject changed configuration without modifying the pool.
- Inject allocation and callback failure; verify rollback cleans only
  completed values and that setup can subsequently succeed.
- Count callbacks and allocations: get/put must add zero calls, including
  empty get and null-owner put.
- Return from another thread and contend on both lock pools; ensure no
  pointer is leased twice concurrently.
- Reject a duplicate return before reuse in an isolated test process.
- Retain [rwlock_test.c](test/rwlock_test.c) coverage for recursive writers,
  writer-owned reads, and reuse by another writer thread.

### 2.10. Connect pool startup and shutdown

Implemented initialization in `env_init` before any runtime setup.
`kc3_clean` calls `lock_pools_clean` after counter and environment cleanup.

[lifecycle.c](test/lock_pool/lifecycle.c) tests failed pool setup before
environment mutation, nested environments, failed child initialization,
worker environment cleanup, pool teardown by `kc3_clean`, repeated
cleanup, and reinitialization after shutdown.

In [env.c](libkc3/env.c), call `lock_pools_init(NULL)` at the beginning
of `env_init`, before `memleak_init`, `stacktrace_new`, symbol setup, or
buffer construction. Return `NULL` if setup fails. Keep the call under
`#if HAVE_PTHREAD`. This also covers callers that use `env_init` directly;
adding initialization only to `kc3_init` would miss them.

Keep pools process-global across environment creation and cleanup.
`env_clean` and `env_fork_clean` return their objects' leases but do not
destroy the pools. An environment initialization failure must not tear
down pools used by another environment.

In [kc3.c](libkc3/kc3.c), implement shutdown in this order:

```c
void kc3_clean (s_env *env)
{
  counter_delete_all();
  env_clean(env);
#if HAVE_PTHREAD
  if (! lock_pools_clean())
    abort();
#endif
}
```

Stop workers and return caller-owned leases before calling `kc3_clean`.
Its counter and environment cleanup must return the remaining runtime
leases before pool teardown. Abort if leases remain. Executables use
their existing `kc3_clean` calls; no separate pool cleanup is needed.

Keep `g_memleak_mutex`, `g_counters_mutex`, `g_rwlock_owner_mutex`, and
the temporary stack rwlock in [memleak.c](libkc3/memleak.c) unpooled.

### 2.11. Use pooled locks in buffers, counters, and sockets

Implemented pooled acquisition and return in buffers, counters, and
socket buffers. Added `rwlock_owned` to both `s_buf` and the KC3 `Buf`
layout, regenerated `buf.kc3c`, and preserved the borrowed stack lock in
`memleak_add`.
The three unchecked temporary buffer initializations now restore the
source position, release its lock, and return failure on exhaustion.

Updated the marshalling reader's shared-storage heap view to own a
separate pooled lock and return it through `buf_clean`. Fixed
`marshall_init` rollback to clean its embedded buffer and hash table.
Interpreter client/server cleanup now returns socket leases before
`kc3_clean`; server cleanup runs on the server's actual shutdown path.

[objects.c](test/lock_pool/objects.c) covers small-capacity exhaustion,
borrowed locks, buffer moves and copies, counter cleanup, partial socket
construction, and marshalling rollback. The lifecycle tests also check
the KC3 buffer layout against C sizes and offsets. Pool tests pass in
release and debug builds. Selected buffer, socket, marshalling,
environment, and lock regressions pass: 266 in release and 258 in debug.
The changed sources compile with
`HAVE_PTHREAD=0`; non-threaded generic pool tests pass. Interpreter and
script-runner startup plus plaintext client/server shutdown checks pass
in release and debug modes.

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

### 2.12. Replace embedded locks with pointers

Implemented all seven families below, including their constructors,
reference counting, copies, moves, parser callers, and restore paths.
Owning environments acquire the three identity-counter leases before
startup can assign identities; forks continue to use `identity_env`.
Facts restore initializes an empty destination or preserves the leases
of an existing destination. Failed reader initialization also cleans its
pooled hash table. The KC3 `Facts` layout now uses lock pointers and
includes the C structure's `id` field.

[owners.c](test/lock_pool/owners.c) tests distinct copy leases, shared
references, moves, exhausted pools, nested-copy rollback, restore,
partial callable acquisition, and partial environment startup.
`make -C test/lock_pool check` passes. The selected regression suite
passes 363 release tests and 354 debug tests, including pool shutdown.
Core release/debug builds, HTTP builds, HTTPd/Kpkg caller compilation,
and non-threaded syntax checks pass.

In `types.h`, replace each active `s_mutex mutex` field with a pointer:

```c
s_mutex *mutex;
```

In constructors, replace `mutex_init(&object->mutex)` with:

```c
if (! (object->mutex = mutex_pool_get()))
  goto clean;
```

Remove address-of from lock access:

```c
mutex_lock(object->mutex);
mutex_unlock(object->mutex);
```

In final cleanup, after the last unlock:

```c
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

### 2.13. Update tag constructors, copies, and moves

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
make gen
```

Review all four outputs: the generator also writes list initializers.
Add a failure test for exhausted mutex capacity during heap-tag creation
and a move test proving that only the destination returns the lease.

### 2.14. Update marshalling and structure layouts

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

### 2.15. Add integration tests and verify builds

After regenerating source lists and configured dependencies, build and run
the new standalone pool tests, then the existing core tests:

```sh
make gen
make -C libkc3 build debug
make -C test build debug
make -C test test_libkc3 test_libkc3_debug
```

Add integration cases for partial buffer/socket construction, independent
copies, shared references, tag moves, borrowed buffers, environment
startup failure, and repeated runtime startup/shutdown. Each case must
return its owned leases exactly once. Keep the existing rwlock behavior
tests passing. Build the new code and migrated call sites with
`HAVE_PTHREAD=0` as well. Test the generated `uw` pool in that build;
keep mutex/rwlock adapters and their callers conditional on threads.

Search migrated files for remaining address-of lock operations and native
new/delete calls. Inspect each remaining match against its owner; static
and stack locks deliberately remain unpooled.

Record actual memory using the implemented layouts:

```c
mutex_capacity * (sizeof(s_pool_slot__mutex) + sizeof(u32)) +
rwlock_capacity * (sizeof(s_pool_slot__rwlock) + sizeof(u32)) +
sizeof(s_pool__mutex) + sizeof(s_pool__rwlock)
```

That expression counts the pool arrays and control blocks. Measure native
pthread backing storage separately. Keep default capacities in one place;
pool exhaustion returns constructor failure and never grows the arrays.
