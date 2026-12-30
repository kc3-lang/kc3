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
/* Gen from pool.h.in NAME=rwlock TYPE=s_rwlock */
#ifndef LIBKC3_POOL__rwlock_H
#define LIBKC3_POOL__rwlock_H

#include "types.h"
#include "rwlock.h"

/* Process-global pool lifecycle. Optional value callbacks run only
   during setup, rollback, and teardown, never during get or put.
   A failed value initializer must release its own partial resources. */
bool
pool_init__rwlock (uw capacity,
                  bool (*init)(s_rwlock *),
                  void (*clean)(s_rwlock *));

/* Requires stopped users. Fails without changes if leases remain. */
bool
pool_clean__rwlock (void);

/* Snapshot only; callers must stop users before relying on it. */
bool
pool_can_clean__rwlock (void);

/* Borrow initialized storage; return NULL if uninitialized or empty. */
s_rwlock *
pool_get__rwlock (void);

/* Return an owned lease after its last use and clear the pointer.
   An already-null owning pointer is a no-op. */
void
pool_put__rwlock (s_rwlock **value);

#endif /* LIBKC3_POOL__rwlock_H */
