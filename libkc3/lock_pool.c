/* kc3
 * Copyright from 2022 to 2027 kmx.io <contact@kmx.io>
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
#include <stdlib.h>
#include "lock_pool.h"
#include "pool__mutex.h"
#include "pool__rwlock.h"

#if HAVE_PTHREAD

static s_lock_pool_config g_lock_pools_config = {0};
static const s_lock_pool_config g_lock_pools_default_config = {
  .mutex_capacity = 65536,
  .rwlock_capacity = 65536
};
static bool g_lock_pools_ready = false;

static void mutex_pool_value_clean (s_mutex *value)
{
  if (pthread_mutex_destroy(&value->mutex))
    abort();
  value->ready = false;
}

static bool mutex_pool_value_init (s_mutex *value)
{
  if (pthread_mutex_init(&value->mutex, NULL))
    return false;
  value->ready = true;
  return true;
}

static void rwlock_pool_value_clean (s_rwlock *value)
{
  if (pthread_rwlock_destroy(&value->rwlock))
    abort();
  value->ready = false;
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

bool lock_pools_clean (void)
{
  if (! g_lock_pools_ready)
    return true;
  if (! pool_can_clean__mutex() || ! pool_can_clean__rwlock())
    return false;
  if (! pool_clean__rwlock() || ! pool_clean__mutex())
    abort();
  g_lock_pools_config = (s_lock_pool_config) {0};
  g_lock_pools_ready = false;
  return true;
}

bool lock_pools_init (const s_lock_pool_config *config)
{
  s_lock_pool_config tmp;

  tmp = config ? *config : g_lock_pools_default_config;
  if (g_lock_pools_ready)
    return g_lock_pools_config.mutex_capacity == tmp.mutex_capacity &&
      g_lock_pools_config.rwlock_capacity == tmp.rwlock_capacity;
  if (! pool_init__mutex(tmp.mutex_capacity, mutex_pool_value_init,
                        mutex_pool_value_clean))
    return false;
  if (! pool_init__rwlock(tmp.rwlock_capacity, rwlock_pool_value_init,
                         rwlock_pool_value_clean)) {
    if (! pool_clean__mutex())
      abort();
    return false;
  }
  g_lock_pools_config = tmp;
  g_lock_pools_ready = true;
  return true;
}

s_mutex * mutex_pool_get (void)
{
  return pool_get__mutex();
}

void mutex_pool_put (s_mutex **mutex)
{
  pool_put__mutex(mutex);
}

s_rwlock * rwlock_pool_get (void)
{
  return pool_get__rwlock();
}

void rwlock_pool_put (s_rwlock **rwlock)
{
  pool_put__rwlock(rwlock);
}

#endif
