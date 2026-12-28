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
#include "../libkc3/types.h"
#if HAVE_F80
#include "../libkc3/f80.h"
#endif
#include "../libkc3/sym.h"
#include "../libkc3/u64.h"
#include "test.h"

void types_test (void);
TEST_CASE_PROTOTYPE(types_random);
TEST_CASE_PROTOTYPE(types_sizeof);

void types_test (void)
{
  TEST_CASE_RUN(types_random);
  TEST_CASE_RUN(types_sizeof);
}

TEST_CASE(types_random)
{
  uw i;
  u64 u;
  bool high = false;
  bool low = false;
#if HAVE_F80
  f80 x;
#endif
  i = 4096;
  while (i--) {
#if HAVE_F80
    TEST_EQ(f80_random(&x), &x);
    TEST_ASSERT(x >= 0.0L && x < 1.0L);
#endif
    TEST_EQ(u64_random_uniform(&u, 1000), &u);
    TEST_ASSERT(u < 1000);
    if (u < 500)
      low = true;
    else
      high = true;
  }
  TEST_ASSERT(low);
  TEST_ASSERT(high);
  TEST_EQ(u64_random_uniform(&u, U64_MAX), &u);
  TEST_ASSERT(u < U64_MAX);
}
TEST_CASE_END(types_random)

TEST_CASE(types_sizeof)
{
  uw sym_type_size_tag;
  TEST_EQ(sizeof(f32), 4);
  TEST_EQ(sizeof(f64), 8);
#if HAVE_F80
  TEST_ASSERT(sizeof(f80) == 12 || sizeof(f80) == 16);
#endif
  TEST_EQ(sizeof(s8), 1);
  TEST_EQ(sizeof(s16), 2);
  TEST_EQ(sizeof(s32), 4);
  TEST_ASSERT(sizeof(sw) == 4 || sizeof(sw) == 8);
  TEST_EQ(sizeof(sw), sizeof(void *));
  TEST_EQ(sizeof(s64), 8);
  TEST_EQ(sizeof(u8), 1);
  TEST_EQ(sizeof(u16), 2);
  TEST_EQ(sizeof(u32), 4);
  TEST_ASSERT(sizeof(uw) == 4 || sizeof(uw) == 8);
  TEST_EQ(sizeof(uw), sizeof(void *));
  TEST_EQ(sizeof(u64), 8);
  TEST_EQ(sizeof(bool), sizeof(u8));
  TEST_EQ(sizeof(u_ptr), sizeof(void *));
  TEST_EQ(sizeof(u_ptr_w), sizeof(void *));
  TEST_EQ((uw) NULL, 0);
  TEST_EQ(sym_type_size(&g_sym_Tag, &sym_type_size_tag),
          &sym_type_size_tag);
  TEST_EQ(sym_type_size_tag, sizeof(s_tag));
  TEST_EQ(sizeof(s_marshall_header), 40);
}
TEST_CASE_END(types_sizeof)
