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
#include "alloc.h"
#include "assert.h"
#include "compare.h"
#include "fact.h"
#include "skiplist_node__fact.h"
#include "skiplist__fact.h"
#include "u32.h"
#include "u64.h"

/*
  Random height
  -------------

  ∀ U ∈ ℕ : 1 < U
  ∀ n ∈ ℕ*
  ∀ r ∈ ℕ* : r ≤ n
  ∀ random : ℕ* ⟶ ℕ
             random(n) ∈ [0..n-1]
             ∀ i ∈ [0..n-1], P(random(n) = i) = n⁻¹               (i)
  Qᵣ := random(Uⁿ⁻¹) < Uⁿ⁻ʳ

  (i) ⇒        P(random(n) < v) = ∑ᵢ₌₀ᵛ⁻¹ P(random(n) = i)
      ⇒        P(random(n) < v) = v . n⁻¹                        (ii)

      ⇒  P(random(Uⁿ⁻¹) < Uⁿ⁻ʳ) = Uⁿ⁻ʳ . (Uⁿ⁻¹)⁻¹
      ⇔                     P(Qᵣ) = U¹⁻ʳ                         (iii)

  P(Qₙ) = P(random(Uⁿ⁻¹) < U⁰)
        = P(random(Uⁿ⁻¹) < 1)
        = P(random(Uⁿ⁻¹) = 0)
        = U¹⁻ⁿ

  R := maxᵣ(Qᵣ)
     = maxᵣ(random(Uⁿ⁻¹) < Uⁿ⁻ʳ)
     = maxᵣ(random(Uⁿ⁻¹) + 1 ≤ Uⁿ⁻ʳ)
     = maxᵣ(logᵤ(random(Uⁿ⁻¹) + 1) ≤ n - r)
     = maxᵣ(⌈logᵤ(random(Uⁿ⁻¹) + 1)⌉ ≤ n - r)
     = maxᵣ(r ≤ n - ⌈logᵤ(random(Uⁿ⁻¹) + 1)⌉)
     = n - ⌈logᵤ(random(Uⁿ⁻¹) + 1)⌉                              (iv)

                     0 ≤ random(Uⁿ⁻¹) < Uⁿ⁻¹
   ⇔                 1 ≤ random(Uⁿ⁻¹)+1 ≤ Uⁿ⁻¹
   ⇔      logᵤ(1) ≤ logᵤ(random(Uⁿ⁻¹)+1) ≤ logᵤ(Uⁿ⁻¹)
   ⇔           0 ≤ ⌈logᵤ(random(Uⁿ⁻¹)+1)⌉ ≤ n - 1
   ⇔     1 - n ≤ -⌈logᵤ(random(Uⁿ⁻¹)+1)⌉ ≤ 0
   ⇔       1 ≤ n - ⌈logᵤ(random(Uⁿ⁻¹)+1)⌉ ≤ n
   ⇔                    1 ≤ R ≤ n                               (v)

  For U ∈ ℝ, 1 < U, let qᵢ := ⌊Uⁱ⌋. The implementation stores qᵢ,
  chooses random(qₙ₋₁), and applies the same thresholds. Therefore:

  P(Qᵣ) = P(random(qₙ₋₁) < qₙ₋ᵣ) = qₙ₋ᵣ . qₙ₋₁⁻¹          (vi)
*/

void
skiplist_clean__fact
(s_skiplist__fact *skiplist)
{
  assert(skiplist);
  assert(skiplist->head);
  skiplist_remove_all__fact(skiplist);
  skiplist_node_delete__fact(skiplist->head);
  skiplist->head = NULL;
}

void
skiplist_delete__fact
(s_skiplist__fact *skiplist)
{
  assert(skiplist);
  skiplist_clean__fact(skiplist);
  alloc_free(skiplist);
}

s_skiplist_node__fact *
skiplist_find__fact
(s_skiplist__fact *skiplist,
 const s_fact * fact)
{
  s_skiplist_node__fact *node = skiplist->head;
  u8 level = node->height;
  while (level--) {
    s_skiplist_node__fact *n =
      SKIPLIST_NODE_NEXT__fact(node, level);
    s8 c = -1;
    while (n && (c = skiplist->compare(n->fact, fact)) < 0) {
      node = n;
      n = SKIPLIST_NODE_NEXT__fact(n, level);
    }
    if (n && c == 0)
      return n;
  }
  return NULL;
}

static s_skiplist__fact *
skiplist_height_table_init__fact
(s_skiplist__fact *skiplist,
 f64 spacing)
{
  t_skiplist_height *height_table;
  u8 h;
  f64 w = 1.0;
  if (! (spacing < (f64) SKIPLIST_HEIGHT_MAX))
    return NULL;
  height_table = SKIPLIST_HEIGHT_TABLE__fact(skiplist);
  for (h = 0; h < skiplist->max_height; h++) {
    if (! (w < (f64) SKIPLIST_HEIGHT_MAX))
      return NULL;
    height_table[h] = w;
    w *= spacing;
  }
  return skiplist;
}

s_skiplist__fact *
skiplist_init__fact
(s_skiplist__fact *skiplist,
 u8 max_height,
 f64 spacing)
{
  assert(skiplist);
  if (! max_height || ! (spacing > 1.0))
    return NULL;
  skiplist->max_height = max_height;
  if (! skiplist_height_table_init__fact(skiplist, spacing))
    return NULL;
  skiplist->head = skiplist_node_new__fact(NULL, max_height);
  if (! skiplist->head)
    return NULL;
  skiplist->compare = compare_fact;
  skiplist->length = 0;
  return skiplist;
}

s_skiplist_node__fact *
skiplist_insert__fact
(s_skiplist__fact *skiplist,
 s_fact * fact)
{
  s_skiplist_node__fact *pred;
  s_skiplist_node__fact *next;
  uw height;
  s_skiplist_node__fact *node;
  pred = skiplist_pred__fact(skiplist, fact);
  if (! pred)
    return NULL;
  next = SKIPLIST_NODE_NEXT__fact(pred, 0);
  next = SKIPLIST_NODE_NEXT__fact(next, 0);
  if (next && skiplist->compare(fact, next->fact) == 0) {
    skiplist_node_delete__fact(pred);
    return next;
  }
  height = skiplist_random_height__fact(skiplist);
  node = skiplist_node_new__fact(fact, height);
  if (! node) {
    skiplist_node_delete__fact(pred);
    return NULL;
  }
  skiplist_node_insert__fact(node, pred);
  skiplist->length++;
  skiplist_node_delete__fact(pred);
  return node;
}

s_skiplist__fact *
skiplist_new__fact
(u8 max_height,
 f64 spacing)
{
  s_skiplist__fact *skiplist;
  skiplist = alloc(SKIPLIST_SIZE__fact(max_height));
  if (! skiplist)
    return NULL;
  if (! skiplist_init__fact(skiplist, max_height, spacing)) {
    alloc_free(skiplist);
    return NULL;
  }
  return skiplist;
}

s_skiplist_node__fact *
skiplist_pred__fact
(s_skiplist__fact *skiplist,
 const s_fact * fact)
{
  int level;
  s_skiplist_node__fact *pred;
  s_skiplist_node__fact *n;
  s_skiplist_node__fact *node;
  assert(skiplist);
  level = skiplist->max_height;
  pred = skiplist_node_new__fact(NULL, skiplist->max_height);
  if (! pred)
    return NULL;
  node = skiplist->head;
  while (level--) {
    n = node;
    while (n && skiplist->compare(fact, n->fact) > 0) {
      node = n;
      n = SKIPLIST_NODE_NEXT__fact(node, level);
    }
    SKIPLIST_NODE_NEXT__fact(pred, level) = node;
  }
  return pred;
}

u8
skiplist_random_height__fact
(s_skiplist__fact *skiplist)
{
  u16 height;
  const t_skiplist_height *height_table;
  sw i;
  u64 j;
  t_skiplist_height max;
  t_skiplist_height k;
  assert(skiplist);
  assert(skiplist->max_height);
  height_table = SKIPLIST_HEIGHT_TABLE__fact(skiplist);
  max = height_table[skiplist->max_height - 1];
  u64_random_uniform(&j, max);
  k = j;
  i = 0;
  while (i < skiplist->max_height - 1 &&
         k >= height_table[i])
    i++;
  height = skiplist->max_height - i;
  assert(height);
  return height;
}

bool
skiplist_remove__fact
(s_skiplist__fact *skiplist,
 const s_fact * fact)
{
  uw level;
  s_skiplist_node__fact *pred;
  s_skiplist_node__fact *next;
  pred = skiplist_pred__fact(skiplist, fact);
  if (! pred)
    return false;
  next = SKIPLIST_NODE_NEXT__fact(pred, 0);
  if (! next) {
    skiplist_node_delete__fact(pred);
    return false;
  }
  next = SKIPLIST_NODE_NEXT__fact(next, 0);
  if (!next || skiplist->compare(fact, next->fact) != 0) {
    skiplist_node_delete__fact(pred);
    return false;
  }
  for (level = 0; level < next->height; level++) {
    s_skiplist_node__fact *p =
      SKIPLIST_NODE_NEXT__fact(pred, level);
    SKIPLIST_NODE_NEXT__fact(p, level) =
      SKIPLIST_NODE_NEXT__fact(next, level);
  }
  skiplist->length--;
  skiplist_node_delete__fact(pred);
  skiplist_node_delete__fact(next);
  return true;
}

void
skiplist_remove_all__fact
(s_skiplist__fact *skiplist)
{
  uw level;
  s_skiplist_node__fact *node;
  s_skiplist_node__fact *next;
  assert(skiplist);
  assert(skiplist->head);
  node = SKIPLIST_NODE_NEXT__fact(skiplist->head, 0);
  while (node) {
    next = SKIPLIST_NODE_NEXT__fact(node, 0);
    skiplist_node_delete__fact(node);
    node = next;
  }
  for (level = 0; level < skiplist->max_height; level++)
    SKIPLIST_NODE_NEXT__fact(skiplist->head, level) = NULL;
  skiplist->length = 0;
}
