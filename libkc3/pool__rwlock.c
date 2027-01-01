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
#include <stdint.h>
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

bool pool_clean__rwlock (void)
{
  uw capacity;
  void (*clean)(s_rwlock *);
  u32 *free_indices;
  s_pool__rwlock *pool = &g_pool__rwlock;
  s_pool_slot__rwlock *slots;

  pool_lock(pool);
  pool_require(pool->free_count <= pool->capacity);
  if (! pool->ready) {
    pool_unlock(pool);
    return true;
  }
  if (pool->free_count != pool->capacity) {
    pool_unlock(pool);
    return false;
  }
  capacity = pool->capacity;
  clean = pool->clean;
  free_indices = pool->free_indices;
  slots = pool->slot;
  pool->ready = false;
  pool->slot = NULL;
  pool->free_indices = NULL;
  pool->capacity = 0;
  pool->free_count = 0;
  pool->init = NULL;
  pool->clean = NULL;
  pool_unlock(pool);
  if (clean)
    while (capacity)
      clean(&slots[--capacity].value);
  free(free_indices);
  free(slots);
  return true;
}

s_rwlock * pool_get__rwlock (void)
{
  s_pool__rwlock *pool = &g_pool__rwlock;
  s_rwlock *result = NULL;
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

bool
pool_init__rwlock (uw capacity,
                   bool (*init)(s_rwlock *),
                   void (*clean)(s_rwlock *))
{
  u32 *free_indices = NULL;
  uw i;
  uw initialized = 0;
  s_pool__rwlock *pool = &g_pool__rwlock;
  bool result;
  s_pool_slot__rwlock *slots = NULL;

  pool_lock(pool);
  if (pool->ready) {
    result = pool->capacity == capacity &&
      pool->init == init && pool->clean == clean;
    pool_unlock(pool);
    return result;
  }
  pool_unlock(pool);
  if (capacity > UINT32_MAX ||
      capacity > SIZE_MAX / sizeof(*slots) ||
      capacity > SIZE_MAX / sizeof(*free_indices))
    return false;
  if (capacity) {
    if (! (slots = calloc(capacity, sizeof(*slots))))
      goto fail;
    if (! (free_indices = calloc(capacity, sizeof(*free_indices))))
      goto fail;
  }
  for (i = 0; i < capacity; i++) {
    if (init && ! init(&slots[i].value))
      goto fail;
    initialized++;
    slots[i].index = (u32) i;
    free_indices[i] = (u32) i;
  }
  pool_lock(pool);
  pool->slot = slots;
  pool->free_indices = free_indices;
  pool->capacity = capacity;
  pool->free_count = capacity;
  pool->init = init;
  pool->clean = clean;
  pool->ready = true;
  pool_unlock(pool);
  return true;

 fail:
  if (clean)
    while (initialized)
      clean(&slots[--initialized].value);
  free(free_indices);
  free(slots);
  return false;
}

void pool_put__rwlock (s_rwlock **value)
{
  s_pool__rwlock *pool = &g_pool__rwlock;
  s_pool_slot__rwlock *slot;

  pool_require(value != NULL);
  if (! *value)
    return;
  slot = (s_pool_slot__rwlock *) *value;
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
