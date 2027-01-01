/* kc3
 * Copyright from 2022 to 2026 kmx.io <contact@kmx.io>
 *
 * Permission is hereby granted to use this software granted the above
 * copyright notice and this permission paragraph are included in all
 * copies and substantial portions of this software.
 *
 * THIS SOFTWARE IS PROVIDED "AS-IS" WITHOUT ANY GUARANTEE OF
 * PURPOSE AND PERFORMANCE. IN NO EVENT WHATSOEVER SHALL THE
 * AUTHOR BE CONSIDERED LIABLE FOR THE USE AND PERFORMANCE OF
 * THIS SOFTWARE.
 */
/* Gen from pool.c.in NAME=rwlock TYPE=s_rwlock */
#include <stdlib.h>
#include "pool__rwlock.h"

typedef struct pool_slot__rwlock {
  s_rwlock value;
  u32 index;
  bool leased;
} s_pool_slot__rwlock;

typedef struct pool__rwlock {
#if HAVE_PTHREAD
  pthread_mutex_t mutex;
#endif
  s_pool_slot__rwlock *slot;
  u32 *free_indices;
  uw capacity;
  uw free_count;
  bool ready;
  bool (*init)(s_rwlock *);
  void (*clean)(s_rwlock *);
} s_pool__rwlock;

static s_pool__rwlock g_pool__rwlock = {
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

static void pool_lock (s_pool__rwlock *pool)
{
#if HAVE_PTHREAD
  pool_require(pthread_mutex_lock(&pool->mutex) == 0);
#else
  (void) pool;
#endif
}

static void pool_unlock (s_pool__rwlock *pool)
{
#if HAVE_PTHREAD
  pool_require(pthread_mutex_unlock(&pool->mutex) == 0);
#else
  (void) pool;
#endif
}

bool pool_can_clean__rwlock (void)
{
  s_pool__rwlock *pool = &g_pool__rwlock;
  bool result;

  pool_lock(pool);
  pool_require(pool->free_count <= pool->capacity);
  result = ! pool->ready || pool->free_count == pool->capacity;
  pool_unlock(pool);
  return result;
}
