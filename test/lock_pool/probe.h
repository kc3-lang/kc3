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
#ifndef LOCK_POOL_TEST_PROBE_H
#define LOCK_POOL_TEST_PROBE_H

#include <stdio.h>
#include <stdlib.h>
#include "types.h"

#define CHECK(condition) do { \
  if (! (condition)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
    exit(1); \
  } \
} while (0)

typedef struct pool_test_probe {
  uw allocations;
  uw frees;
  uw fail_allocation;
  void *blocks[16];
  uw mutex_inits;
  uw mutex_cleans;
  uw fail_mutex;
  uw rwlock_inits;
  uw rwlock_cleans;
  uw fail_rwlock;
  bool hot;
} s_pool_test_probe;

extern s_pool_test_probe g_probe;

void *pool_test_calloc (size_t count, size_t size);
void pool_test_free (void *ptr);
void pool_test_reset (void);

#if HAVE_PTHREAD
int pool_test_mutex_init (pthread_mutex_t *mutex,
                          const pthread_mutexattr_t *attr);
int pool_test_mutex_destroy (pthread_mutex_t *mutex);
int pool_test_rwlock_init (pthread_rwlock_t *rwlock,
                           const pthread_rwlockattr_t *attr);
int pool_test_rwlock_destroy (pthread_rwlock_t *rwlock);
#endif

#endif
