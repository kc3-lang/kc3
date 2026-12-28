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
/* Gen from u.h.in BITS=W bits=w */
#include "assert.h"
#include "buf.h"
#include "buf_parse_uw.h"
#include <math.h>
#include <stdlib.h>
#include "f64.h"
#if HAVE_F80
#include "f80.h"
#endif
#include "hash.h"
#include "integer.h"
#include "kc3_main.h"
#include "ratio.h"
#include "sym.h"
#include "str.h"
#include "tag.h"
#include "uw.h"

uw * uw_hash_uw (uw u, uw *dest)
{
  t_hash h;
  hash_init(&h);
  if (! hash_update_uw(&h, u))
    return NULL;
  *dest = hash_to_uw(&h);
  hash_clean(&h);
  return dest;
}

uw * uw_init_1 (uw *u, const char *p)
{
  s_str str;
  str_init_1(&str, NULL, p);
  return uw_init_str(u, &str);
}

uw * uw_init_cast
(uw *u, const s_sym * const *type, const s_tag *tag)
{
  (void) type;
  switch (tag->type) {
  case TAG_BOOL:
    *u = tag->data.td_bool_ ? 1 : 0;
    return u;
  case TAG_CHARACTER:
    *u = (uw) tag->data.td_character;
    return u;
  case TAG_F32: {
    f32 x = tag->data.td_f32;
    if (! isfinite(x))
      return NULL;
    x = truncf(x);
    if (x < 0 || x >= (f32) UW_MAX + 1.0F)
      return NULL;
    *u = (uw) x;
    return u;
  }
  case TAG_F64: {
    f64 x = tag->data.td_f64;
    if (! isfinite(x))
      return NULL;
    x = trunc(x);
    if (x < 0 || x >= (f64) UW_MAX + 1.0)
      return NULL;
    *u = (uw) x;
    return u;
  }
#if HAVE_F80
  case TAG_F80: {
    f80 x = tag->data.td_f80;
    if (! isfinite(x))
      return NULL;
    x = truncl(x);
    if (x < 0 || x >= (f80) UW_MAX + 1.0L)
      return NULL;
    *u = (uw) x;
    return u;
  }
#endif
  case TAG_INTEGER:
    *u = integer_to_uw(&tag->data.td_integer);
    return u;
  case TAG_RATIO:
    *u = ratio_to_uw(&tag->data.td_ratio);
    return u;
  case TAG_S8:
    *u = (uw) tag->data.td_s8;
    return u;
  case TAG_S16:
    *u = (uw) tag->data.td_s16;
    return u;
  case TAG_S32:
    *u = (uw) tag->data.td_s32;
    return u;
  case TAG_S64:
    *u = (uw) tag->data.td_s64;
    return u;
  case TAG_STR:
    return uw_init_str(u, &tag->data.td_str);
  case TAG_SW:
    *u = (uw) tag->data.td_sw;
    return u;
  case TAG_U8:
    *u = (uw) tag->data.td_u8;
    return u;
  case TAG_U16:
    *u = (uw) tag->data.td_u16;
    return u;
  case TAG_U32:
    *u = (uw) tag->data.td_u32;
    return u;
  case TAG_U64:
    *u = (uw) tag->data.td_u64;
    return u;
  case TAG_UW:
    *u = (uw) tag->data.td_uw;
    return u;
  case TAG_VOID:
    *u = 0;
    return u;
  default:
    break;
  }
  err_write_1("uw_init_cast: cannot cast ");
  err_write_1(tag_type_to_string(tag->type));
  if (*type == &g_sym_Uw)
    err_puts(" to Uw");
  else {
    err_write_1(" to ");
    err_inspect_psym(type);
    err_puts(" aka Uw");
  }
  err_stacktrace();
  assert(! "uw_init_cast: cannot cast to Uw");
  return NULL;
}

uw * uw_init_copy (uw *u, uw src)
{
  assert(u);
  *u = src;
  return u;
}

uw * uw_init_str (uw *u, const s_str *str)
{
  s_buf buf;
  sw r;
  uw tmp = 0;
  buf_init_str_const(&buf, str);
  r = buf_parse_uw(&buf, &tmp);
  buf_clean(&buf);
  if (r <= 0) {
    if (false) {
      err_puts("uw_init_str: buf_parse_uw");
      err_stacktrace();
      err_write_1("\n");
      assert(! "uw_init_str: buf_parse_uw");
    }
    return NULL;
  }
  *u = tmp;
  return u;
}

uw * uw_init_str_hexadecimal (uw *u, const s_str *str)
{
  s_buf buf;
  sw r;
  uw tmp = 0;
  buf_init_str_const(&buf, str);
  r = buf_parse_uw_base(&buf, g_kc3_bases_hexadecimal, &tmp);
  buf_clean(&buf);
  if (r <= 0) {
    if (false) {
      err_puts("uw_init_str: buf_parse_uw");
      err_stacktrace();
      err_write_1("\n");
      assert(! "uw_init_str: buf_parse_uw");
    }
    return NULL;
  }
  *u = tmp;
  return u;
}

uw * uw_random (uw *u)
{
  arc4random_buf(u, sizeof(uw));
  return u;
}

#if w == 64 || w == w

uw * uw_random_uniform (uw *u, uw max)
{
  uw min;
  uw x;
  assert(u);
  assert(max);
  if (! u || ! max)
    return NULL;
  min = -max % max;
  do {
    uw_random(&x);
  } while (x < min);
  *u = x % max;
  return u;
}

#else

uw * uw_random_uniform (uw *u, uw max)
{
  assert(u);
  assert(max);
  if (! u || ! max)
    return NULL;
  *u = arc4random_uniform(max);
  return u;
}

#endif

s_tag * uw_sqrt (const uw x, s_tag *dest)
{
  assert(dest);
#if HAVE_F80
  dest->type = TAG_F80;
  dest->data.td_f80 = sqrtl((f80) x);
#else
  dest->type = TAG_F64;
  dest->data.td_f64 = sqrt((f64) x);
#endif
  return dest;
}
