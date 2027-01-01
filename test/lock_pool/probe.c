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
#include <errno.h>
#include "probe.h"

s_pool_test_probe g_probe;

void * pool_test_calloc (size_t count, size_t size)
{
  uw i;
  void *ptr;
  CHECK(! g_probe.hot);
  if (++g_probe.allocations == g_probe.fail_allocation)
    return NULL;
  CHECK((ptr = calloc(count, size)) != NULL);
  for (i = 0; i < 16; i++)
    if (! g_probe.blocks[i]) {
      g_probe.blocks[i] = ptr;
      return ptr;
    }
  CHECK(false);
  return NULL;
}

void pool_test_free (void *ptr)
{
  uw i;
  CHECK(! g_probe.hot);
  if (! ptr)
    return;
  for (i = 0; i < 16; i++)
    if (g_probe.blocks[i] == ptr) {
      g_probe.blocks[i] = NULL;
      g_probe.frees++;
      free(ptr);
      return;
    }
  CHECK(false);
}

void pool_test_reset (void)
{
  uw i;
  for (i = 0; i < 16; i++)
    CHECK(g_probe.blocks[i] == NULL);
  CHECK(! g_probe.hot);
  g_probe = (s_pool_test_probe) {0};
}

#if HAVE_PTHREAD

int pool_test_mutex_init (pthread_mutex_t *mutex,
                          const pthread_mutexattr_t *attr)
{
  CHECK(! g_probe.hot);
  if (++g_probe.mutex_inits == g_probe.fail_mutex)
    return EAGAIN;
  return pthread_mutex_init(mutex, attr);
}

int pool_test_mutex_destroy (pthread_mutex_t *mutex)
{
  CHECK(! g_probe.hot);
  g_probe.mutex_cleans++;
  return pthread_mutex_destroy(mutex);
}

int pool_test_rwlock_init (pthread_rwlock_t *rwlock,
                           const pthread_rwlockattr_t *attr)
{
  CHECK(! g_probe.hot);
  if (++g_probe.rwlock_inits == g_probe.fail_rwlock)
    return EAGAIN;
  return pthread_rwlock_init(rwlock, attr);
}

int pool_test_rwlock_destroy (pthread_rwlock_t *rwlock)
{
  CHECK(! g_probe.hot);
  g_probe.rwlock_cleans++;
  return pthread_rwlock_destroy(rwlock);
}

#endif
