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
#include <unistd.h>
#include "kc3.h"
#include "env_fork.h"
#include "mutex.h"
#include "probe.h"
#include "rwlock.h"

#if HAVE_PTHREAD

void lock_pool_objects_test (void);
void lock_pool_owners_test (void);

typedef struct lifecycle_worker {
  s_env env;
  s_rwlock *rwlock;
} s_lifecycle_worker;

static void use_locks (s_mutex *mutex, s_rwlock *rwlock)
{
  CHECK(mutex->ready && rwlock->ready);
  mutex_lock(mutex);
  mutex_unlock(mutex);
  CHECK(rwlock_w(rwlock) == rwlock);
  CHECK(rwlock_unlock_w(rwlock) == rwlock);
}

static void test_init_failure (void)
{
  const s_lock_pool_config config = {1, 1};
  s_env env = {.argc = 37};
  s_mutex *mutex;
  s_rwlock *rwlock;
  CHECK(lock_pools_init(&config));
  CHECK((mutex = mutex_pool_get()) != NULL);
  CHECK((rwlock = rwlock_pool_get()) != NULL);
  CHECK(env_init(&env, NULL, NULL) == NULL);
  CHECK(env.argc == 37 && env.stacktrace == NULL);
  CHECK(kc3_init(NULL, NULL, NULL) == NULL);
  CHECK(env_global() == NULL && env_default() == NULL);
  CHECK(lock_pools_init(&config));
  use_locks(mutex, rwlock);
  mutex_pool_put(&mutex);
  rwlock_pool_put(&rwlock);
  CHECK(lock_pools_clean());
}

static void *worker_clean (void *arg)
{
  s_lifecycle_worker *worker = arg;
  CHECK(env_global_set(&worker->env));
  CHECK(rwlock_w(worker->rwlock) == worker->rwlock);
  CHECK(rwlock_unlock_w(worker->rwlock) == worker->rwlock);
  env_fork_clean(&worker->env);
  return NULL;
}

static void test_lifecycle (bool direct)
{
  int argc = 1;
  char *args[] = {"/", NULL};
  char **argv = args;
  s_env child = {0};
  s_env failed = {0};
  const s_sym *key;
  const s_sym *module;
  s_mutex *mutex;
  uw offset;
  s_env *parent;
  s_rwlock *rwlock;
  uw size;
  pthread_t thread;
  s_lifecycle_worker worker = {0};
  CHECK((parent = direct ? env_init(NULL, NULL, NULL) :
                          kc3_init(NULL, NULL, NULL)) != NULL);
  lock_pool_owners_test();
  module = sym_1("Buf");
  CHECK(env_module_load(parent, module));
  CHECK(sym_type_size(module, &size) == &size && size == sizeof(s_buf));
  key = sym_1("rwlock_owned");
  CHECK(kc3_offsetof(&module, &key, &offset) == &offset);
  CHECK(offset == offsetof(s_buf, rwlock_owned));
  key = sym_1("save");
  CHECK(kc3_offsetof(&module, &key, &offset) == &offset);
  CHECK(offset == offsetof(s_buf, save));
  CHECK((mutex = mutex_pool_get()) != NULL);
  CHECK((rwlock = rwlock_pool_get()) != NULL);
  CHECK(env_init(&child, NULL, NULL) == &child);
  CHECK(env_global() == &child);
  CHECK(env_init(&failed, &argc, &argv) == NULL);
  CHECK(env_global() == &child);
  use_locks(mutex, rwlock);
  CHECK(env_fork_init(&worker.env, &child) == &worker.env);
  CHECK(worker.env.identity_env == child.identity_env);
  CHECK(! worker.env.next_facts_id_mutex &&
        ! worker.env.next_pointer_id_mutex &&
        ! worker.env.next_var_id_mutex);
  worker.rwlock = rwlock;
  CHECK(pthread_create(&thread, NULL, worker_clean, &worker) == 0);
  CHECK(pthread_join(thread, NULL) == 0);
  CHECK(env_global() == &child);
  use_locks(mutex, rwlock);
  env_clean(&child);
  CHECK(env_global() == parent);
  use_locks(mutex, rwlock);
  mutex_pool_put(&mutex);
  rwlock_pool_put(&rwlock);
  kc3_clean(NULL);
  CHECK(env_global() == NULL && env_default() == NULL);
  CHECK(mutex_pool_get() == NULL && rwlock_pool_get() == NULL);
  kc3_clean(NULL);
  CHECK(mutex_pool_get() == NULL && rwlock_pool_get() == NULL);
}

#endif

int main (void)
{
  alarm(120);
  g_env_argv0_default = "lock_pool_lifecycle";
  g_env_argv0_dir_default = PREFIX;
#if HAVE_PTHREAD
  lock_pool_objects_test();
  test_init_failure();
  test_lifecycle(true);
  test_lifecycle(false);
#endif
  puts("lock_pool lifecycle: OK");
  return 0;
}
