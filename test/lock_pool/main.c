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
#include <sys/resource.h>
#include <sys/wait.h>
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <unistd.h>
#include "probe.h"
#include "pool__uw.h"
#include "lock_pool.h"
#include "mutex.h"
#include "rwlock.h"

static uw g_inits;
static uw g_cleans;
static uw g_fail_init;
static uw g_clean_order[3];

static bool value_init (uw *value)
{
  CHECK(! g_probe.hot);
  *value = ++g_inits;
  return g_inits != g_fail_init;
}

static void value_clean (uw *value)
{
  CHECK(! g_probe.hot);
  CHECK(g_cleans < 3);
  CHECK(pool_get__uw() == NULL);
  CHECK(pool_can_clean__uw());
  g_clean_order[g_cleans++] = *value;
}

static void reset (void)
{
  CHECK(pool_get__uw() == NULL);
  CHECK(pool_can_clean__uw());
  CHECK(pool_clean__uw());
  pool_test_reset();
  g_inits = g_cleans = g_fail_init = 0;
}

static void test_values (uw capacity, bool callbacks)
{
  bool (*init)(uw *) = callbacks ? value_init : NULL;
  void (*clean)(uw *) = callbacks ? value_clean : NULL;
  uw i;
  uw j;
  uw *owner[3] = {0};
  uw *saved[3] = {0};
  const uw order[3] = {1, 0, 2};
  reset();
  CHECK(pool_init__uw(capacity, init, clean));
  CHECK(g_probe.allocations == (capacity ? 2 : 0));
  CHECK(g_inits == (callbacks ? capacity : 0));
  g_probe.hot = true;
  for (i = 0; i < capacity; i++) {
    CHECK((owner[i] = pool_get__uw()) != NULL);
    saved[i] = owner[i];
    for (j = 0; j < i; j++)
      CHECK(owner[i] != owner[j]);
    if (! callbacks)
      CHECK(*owner[i] == 0);
    *owner[i] = 100 + i;
  }
  CHECK(pool_get__uw() == NULL);
  CHECK(pool_init__uw(capacity, init, clean));
  CHECK(! pool_init__uw(capacity + 1, init, clean));
  CHECK(! pool_init__uw(capacity, callbacks ? NULL : value_init,
                        clean));
  CHECK(! pool_init__uw(capacity, init,
                        callbacks ? NULL : value_clean));
  if (capacity) {
    CHECK(! pool_can_clean__uw());
    CHECK(! pool_clean__uw());
  }
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[i] : i;
    CHECK(*owner[j] == 100 + j);
    pool_put__uw(&owner[j]);
    CHECK(owner[j] == NULL);
    pool_put__uw(&owner[j]);
  }
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[capacity - i - 1] : i;
    owner[i] = pool_get__uw();
    CHECK(owner[i] == saved[j]);
    CHECK(*owner[i] == 100 + j);
  }
  CHECK(pool_get__uw() == NULL);
  for (i = 0; i < capacity; i++)
    pool_put__uw(&owner[i]);
  pool_put__uw(&owner[0]);
  g_probe.hot = false;
  CHECK(pool_clean__uw());
  CHECK(g_cleans == (callbacks ? capacity : 0));
  CHECK(g_probe.frees == g_probe.allocations);
  CHECK(pool_clean__uw());
  reset();
  CHECK(pool_init__uw(capacity, NULL, NULL));
  CHECK(pool_clean__uw());
  reset();
}

static void test_failures (void)
{
  uw fail;
  uw i;
  for (fail = 1; fail <= 2; fail++) {
    reset();
    g_probe.fail_allocation = fail;
    CHECK(! pool_init__uw(3, value_init, value_clean));
    CHECK(g_probe.allocations == fail);
    CHECK(g_probe.frees == fail - 1);
    CHECK(g_inits == 0 && g_cleans == 0);
    reset();
    test_values(3, true);
  }
  for (fail = 1; fail <= 3; fail++) {
    reset();
    g_fail_init = fail;
    CHECK(! pool_init__uw(3, value_init, value_clean));
    CHECK(g_inits == fail && g_cleans == fail - 1);
    for (i = 0; i < g_cleans; i++)
      CHECK(g_clean_order[i] == fail - i - 1);
    CHECK(g_probe.allocations == 2 && g_probe.frees == 2);
    reset();
    test_values(3, true);
  }
  CHECK(! pool_init__uw(UW_MAX, NULL, NULL));
  CHECK(g_probe.allocations == 0);
  CHECK(pool_init__uw(3, value_init, NULL));
  CHECK(pool_clean__uw());
  CHECK(g_inits == 3 && g_cleans == 0);
  reset();
  CHECK(pool_init__uw(3, NULL, value_clean));
  CHECK(pool_clean__uw());
  CHECK(g_inits == 0 && g_cleans == 3);
  reset();
}

static void test_duplicate_return (void)
{
  pid_t child;
  pid_t result;
  int status;
  uw *owner;
  uw *alias;
  CHECK((child = fork()) >= 0);
  if (! child) {
    alarm(10);
    CHECK(pool_init__uw(1, NULL, NULL));
    CHECK((owner = pool_get__uw()) != NULL);
    alias = owner;
    pool_put__uw(&owner);
    pool_put__uw(&alias);
    _exit(1);
  }
  do {
    result = waitpid(child, &status, 0);
  } while (result < 0 && errno == EINTR);
  CHECK(result == child);
  CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

#if HAVE_PTHREAD

typedef struct lock_test_data {
  pthread_mutex_t mutex;
  s_mutex *mutexes[3];
  s_rwlock *rwlocks[3];
  bool active_mutex[3];
  bool active_rwlock[3];
  uw capacity;
} s_lock_test_data;

static void use_rwlock (s_rwlock *value)
{
  CHECK(value->ready && value->self == value && value->count == 0);
  CHECK(rwlock_w(value) == value);
  CHECK(rwlock_w(value) == value);
  CHECK(value->count == 2);
  CHECK(rwlock_r(value) == value);
  CHECK(rwlock_unlock_r(value) == value);
  CHECK(value->count == 2);
  CHECK(rwlock_unlock_w(value) == value);
  CHECK(rwlock_unlock_w(value) == value);
  CHECK(value->count == 0);
  CHECK(rwlock_r(value) == value);
  CHECK(rwlock_unlock_r(value) == value);
}

static void *return_locks (void *arg)
{
  s_lock_test_data *data = arg;
  CHECK(data->mutexes[0]->ready);
  mutex_lock(data->mutexes[0]);
  mutex_unlock(data->mutexes[0]);
  mutex_pool_put(&data->mutexes[0]);
  use_rwlock(data->rwlocks[0]);
  rwlock_pool_put(&data->rwlocks[0]);
  return NULL;
}

static void *contend (void *arg)
{
  s_lock_test_data *data = arg;
  uw i;
  uw m;
  uw r;
  s_mutex *mutex;
  s_rwlock *rwlock;
  for (i = 0; i < 2000; i++) {
    while (! (mutex = mutex_pool_get()))
      sched_yield();
    CHECK(pthread_mutex_lock(&data->mutex) == 0);
    for (m = 0; m < data->capacity; m++)
      if (data->mutexes[m] == mutex)
        break;
    CHECK(m < data->capacity && ! data->active_mutex[m]);
    data->active_mutex[m] = true;
    CHECK(pthread_mutex_unlock(&data->mutex) == 0);
    mutex_lock(mutex);
    mutex_unlock(mutex);
    while (! (rwlock = rwlock_pool_get()))
      sched_yield();
    CHECK(pthread_mutex_lock(&data->mutex) == 0);
    for (r = 0; r < data->capacity; r++)
      if (data->rwlocks[r] == rwlock)
        break;
    CHECK(r < data->capacity && ! data->active_rwlock[r]);
    data->active_rwlock[r] = true;
    CHECK(pthread_mutex_unlock(&data->mutex) == 0);
    use_rwlock(rwlock);
    sched_yield();
    CHECK(pthread_mutex_lock(&data->mutex) == 0);
    data->active_mutex[m] = false;
    data->active_rwlock[r] = false;
    mutex_pool_put(&mutex);
    rwlock_pool_put(&rwlock);
    CHECK(! mutex && ! rwlock);
    CHECK(pthread_mutex_unlock(&data->mutex) == 0);
  }
  return NULL;
}

static void test_locks (uw capacity)
{
  s_lock_pool_config config = {capacity, capacity};
  s_lock_pool_config same = config;
  s_lock_test_data data = {.mutex = PTHREAD_MUTEX_INITIALIZER,
                           .capacity = capacity};
  s_mutex *mutexes[3] = {0};
  s_rwlock *rwlocks[3] = {0};
  pthread_t threads[6];
  uw i;
  uw j;
  const uw order[3] = {1, 0, 2};
  reset();
  CHECK(lock_pools_clean());
  CHECK(lock_pools_init(&config));
  CHECK(g_probe.mutex_inits == capacity);
  CHECK(g_probe.rwlock_inits == capacity);
  CHECK(g_probe.allocations == (capacity ? 4 : 0));
  g_probe.hot = true;
  for (i = 0; i < capacity; i++) {
    CHECK((mutexes[i] = mutex_pool_get()) != NULL);
    CHECK((rwlocks[i] = rwlock_pool_get()) != NULL);
    data.mutexes[i] = mutexes[i];
    data.rwlocks[i] = rwlocks[i];
    for (j = 0; j < i; j++) {
      CHECK(mutexes[i] != mutexes[j]);
      CHECK(rwlocks[i] != rwlocks[j]);
    }
    use_rwlock(rwlocks[i]);
  }
  CHECK(! mutex_pool_get() && ! rwlock_pool_get());
  config.mutex_capacity++;
  CHECK(lock_pools_init(&same));
  CHECK(! lock_pools_init(&config));
  config = same;
  config.rwlock_capacity++;
  CHECK(! lock_pools_init(&config));
  if (capacity)
    CHECK(! lock_pools_clean());
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[i] : i;
    mutex_pool_put(&mutexes[j]);
    CHECK(mutexes[j] == NULL);
    mutex_pool_put(&mutexes[j]);
  }
  if (capacity)
    CHECK(! lock_pools_clean());
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[capacity - i - 1] : i;
    CHECK((mutexes[i] = mutex_pool_get()) == data.mutexes[j]);
  }
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[i] : i;
    rwlock_pool_put(&rwlocks[j]);
    CHECK(rwlocks[j] == NULL);
    rwlock_pool_put(&rwlocks[j]);
  }
  if (capacity)
    CHECK(! lock_pools_clean());
  for (i = 0; i < capacity; i++) {
    j = capacity == 3 ? order[capacity - i - 1] : i;
    CHECK((rwlocks[i] = rwlock_pool_get()) == data.rwlocks[j]);
  }
  for (i = 0; i < capacity; i++) {
    mutex_pool_put(&mutexes[i]);
    rwlock_pool_put(&rwlocks[i]);
  }
  mutex_pool_put(&mutexes[0]);
  rwlock_pool_put(&rwlocks[0]);
  if (capacity) {
    CHECK((data.mutexes[0] = mutex_pool_get()) != NULL);
    CHECK((data.rwlocks[0] = rwlock_pool_get()) != NULL);
    use_rwlock(data.rwlocks[0]);
    CHECK(pthread_create(&threads[0], NULL, return_locks, &data) == 0);
    CHECK(pthread_join(threads[0], NULL) == 0);
    CHECK(! data.mutexes[0] && ! data.rwlocks[0]);
    for (i = 0; i < capacity; i++) {
      CHECK((mutexes[i] = mutex_pool_get()) != NULL);
      CHECK((rwlocks[i] = rwlock_pool_get()) != NULL);
      data.mutexes[i] = mutexes[i];
      data.rwlocks[i] = rwlocks[i];
    }
    for (i = 0; i < capacity; i++) {
      mutex_pool_put(&mutexes[i]);
      rwlock_pool_put(&rwlocks[i]);
    }
    for (i = 0; i < 6; i++)
      CHECK(pthread_create(&threads[i], NULL, contend, &data) == 0);
    for (i = 0; i < 6; i++)
      CHECK(pthread_join(threads[i], NULL) == 0);
  }
  g_probe.hot = false;
  CHECK(lock_pools_clean());
  CHECK(g_probe.mutex_cleans == capacity);
  CHECK(g_probe.rwlock_cleans == capacity);
  CHECK(g_probe.allocations == g_probe.frees);
  CHECK(! mutex_pool_get() && ! rwlock_pool_get());
  CHECK(lock_pools_clean());
  CHECK(pthread_mutex_destroy(&data.mutex) == 0);
  reset();
}

static void test_lock_failures (void)
{
  const s_lock_pool_config config = {3, 3};
  uw fail;
  for (fail = 1; fail <= 4; fail++) {
    reset();
    g_probe.fail_allocation = fail;
    CHECK(! lock_pools_init(&config));
    CHECK(g_probe.allocations == fail && g_probe.frees == fail - 1);
    CHECK(g_probe.mutex_inits == g_probe.mutex_cleans);
    CHECK(g_probe.rwlock_inits == g_probe.rwlock_cleans);
    CHECK(! mutex_pool_get() && ! rwlock_pool_get());
    test_locks(3);
  }
  for (fail = 1; fail <= 3; fail++) {
    reset();
    g_probe.fail_mutex = fail;
    CHECK(! lock_pools_init(&config));
    CHECK(g_probe.mutex_inits == fail);
    CHECK(g_probe.mutex_cleans == fail - 1);
    CHECK(g_probe.rwlock_inits == 0);
    CHECK(g_probe.frees == 2);
    CHECK(! mutex_pool_get() && ! rwlock_pool_get());
    test_locks(3);
    g_probe.fail_rwlock = fail;
    CHECK(! lock_pools_init(&config));
    CHECK(g_probe.mutex_inits == 3 && g_probe.mutex_cleans == 3);
    CHECK(g_probe.rwlock_inits == fail);
    CHECK(g_probe.rwlock_cleans == fail - 1);
    CHECK(g_probe.frees == 4);
    CHECK(! mutex_pool_get() && ! rwlock_pool_get());
    test_locks(3);
  }
}

#endif

int main (void)
{
  const struct rlimit core = {0, 0};
  CHECK(setrlimit(RLIMIT_CORE, &core) == 0);
  alarm(120);
  test_values(0, false);
  test_values(1, false);
  test_values(3, false);
  test_values(0, true);
  test_values(1, true);
  test_values(3, true);
  test_failures();
  test_duplicate_return();
#if HAVE_PTHREAD
  test_locks(0);
  test_locks(1);
  test_locks(3);
  test_lock_failures();
#endif
  reset();
  puts("lock_pool: OK");
  return 0;
}
