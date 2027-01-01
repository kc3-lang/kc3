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
#ifndef LIBKC3_LOCK_POOL_H
#define LIBKC3_LOCK_POOL_H

#include "types.h"

#if HAVE_PTHREAD

bool       lock_pools_clean (void);
bool       lock_pools_init (const s_lock_pool_config *config);
s_mutex *  mutex_pool_get (void);
void       mutex_pool_put (s_mutex **mutex);
s_rwlock * rwlock_pool_get (void);
void       rwlock_pool_put (s_rwlock **rwlock);

#endif

#endif /* LIBKC3_LOCK_POOL_H */
