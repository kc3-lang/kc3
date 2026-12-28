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
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../../libkc3/compare.h"
#include "../../libkc3/skiplist__fact.h"
#include "../../libkc3/skiplist_node__fact.h"

#define DEFAULT_COUNT      ((uw) 100000)
#define DEFAULT_ROUNDS     ((uw) 5)
#define DEFAULT_MAX_HEIGHT ((u8) 32)
#define DEFAULT_SPACING    2.0
#define RANDOM_SEED        UINT64_C(0x6b6333736b69706c)

enum benchmark_operation {
  BENCHMARK_INSERT,
  BENCHMARK_FIND_HIT,
  BENCHMARK_FIND_MISS,
  BENCHMARK_REMOVE,
  BENCHMARK_OPERATION_COUNT
};

static bool benchmark_round
(s_fact *fact,
 s_fact *missing,
 uw *order,
 uw count,
 u8 max_height,
 f64 spacing,
 f64 *elapsed,
 u64 *checksum);
static bool now (f64 *dest);
static bool parse_f64 (const char *input, f64 *dest);
static bool parse_u8 (const char *input, u8 *dest);
static bool parse_uw (const char *input, uw *dest);
static u64 random_u64 (u64 *state);
static void report
(const f64 *elapsed, uw count, uw rounds, u64 checksum);
static void shuffle (uw *order, uw count, u64 *state);
static void usage (const char *program);

int main (int argc, char **argv)
{
  u64 checksum = 0;
  uw count = DEFAULT_COUNT;
  f64 elapsed[BENCHMARK_OPERATION_COUNT] = {0.0};
  s_fact *fact = NULL;
  uw i;
  u8 max_height = DEFAULT_MAX_HEIGHT;
  s_fact *missing = NULL;
  uw *order = NULL;
  u64 random_state = RANDOM_SEED;
  uw round;
  uw rounds = DEFAULT_ROUNDS;
  f64 spacing = DEFAULT_SPACING;
  if (argc > 5 ||
      (argc > 1 && ! parse_uw(argv[1], &count)) ||
      (argc > 2 && ! parse_uw(argv[2], &rounds)) ||
      (argc > 3 && ! parse_u8(argv[3], &max_height)) ||
      (argc > 4 && ! parse_f64(argv[4], &spacing))) {
    usage(argv[0]);
    return 1;
  }
  if (! count || ! rounds || ! max_height || ! (spacing > 1.0) ||
      count > (UW_MAX - 2) / 2 ||
      count > SIZE_MAX / sizeof(*fact) ||
      count > SIZE_MAX / sizeof(*missing) ||
      count > SIZE_MAX / sizeof(*order)) {
    usage(argv[0]);
    return 1;
  }
  if (! (fact = calloc((size_t) count, sizeof(*fact))) ||
      ! (missing = calloc((size_t) count, sizeof(*missing))) ||
      ! (order = calloc((size_t) count, sizeof(*order)))) {
    fprintf(stderr, "skiplist benchmark: allocation failed\n");
    free(fact);
    free(missing);
    free(order);
    return 1;
  }
  for (i = 0; i < count; i++) {
    fact[i].id = 2 * i + 2;
    missing[i].id = 2 * i + 1;
    order[i] = i;
  }
  for (round = 0; round < rounds; round++) {
    shuffle(order, count, &random_state);
    if (! benchmark_round(fact, missing, order, count, max_height,
                          spacing, elapsed, &checksum)) {
      free(order);
      free(missing);
      free(fact);
      return 1;
    }
  }
  printf("skiplist__fact benchmark\n");
  printf("entries=%" PRIuPTR " rounds=%" PRIuPTR
         " max_height=%u spacing=%.6g seed=0x%016" PRIx64 "\n\n",
         (uintptr_t) count, (uintptr_t) rounds, (unsigned) max_height,
         spacing, RANDOM_SEED);
  report(elapsed, count, rounds, checksum);
  free(order);
  free(missing);
  free(fact);
  return 0;
}

static bool benchmark_round
(s_fact *fact,
 s_fact *missing,
 uw *order,
 uw count,
 u8 max_height,
 f64 spacing,
 f64 *elapsed,
 u64 *checksum)
{
  f64 end;
  uw i;
  s_skiplist_node__fact *node;
  bool removed;
  s_skiplist__fact *skiplist;
  f64 start;
  if (! (skiplist = skiplist_new__fact(max_height, spacing))) {
    fprintf(stderr, "skiplist benchmark: cannot create skiplist\n");
    return false;
  }
  skiplist->compare = compare_fact_id;
  if (! now(&start))
    goto clock_error;
  for (i = 0; i < count; i++) {
    if (! skiplist_insert__fact(skiplist, fact + order[i])) {
      fprintf(stderr, "skiplist benchmark: insert failed\n");
      goto error;
    }
  }
  if (! now(&end))
    goto clock_error;
  elapsed[BENCHMARK_INSERT] += end - start;
  if (skiplist->length != count) {
    fprintf(stderr, "skiplist benchmark: incorrect length after insert\n");
    goto error;
  }
  if (! now(&start))
    goto clock_error;
  for (i = 0; i < count; i++) {
    node = skiplist_find__fact(skiplist, fact + order[i]);
    if (! node || node->fact != fact + order[i]) {
      fprintf(stderr, "skiplist benchmark: successful lookup failed\n");
      goto error;
    }
    *checksum += (u64) node->fact->id;
  }
  if (! now(&end))
    goto clock_error;
  elapsed[BENCHMARK_FIND_HIT] += end - start;
  if (! now(&start))
    goto clock_error;
  for (i = 0; i < count; i++) {
    node = skiplist_find__fact(skiplist, missing + order[i]);
    if (node) {
      fprintf(stderr, "skiplist benchmark: unsuccessful lookup found a node\n");
      goto error;
    }
    (*checksum)++;
  }
  if (! now(&end))
    goto clock_error;
  elapsed[BENCHMARK_FIND_MISS] += end - start;
  if (! now(&start))
    goto clock_error;
  for (i = 0; i < count; i++) {
    removed = skiplist_remove__fact(skiplist, fact + order[i]);
    if (! removed) {
      fprintf(stderr, "skiplist benchmark: remove failed\n");
      goto error;
    }
    *checksum += removed;
  }
  if (! now(&end))
    goto clock_error;
  elapsed[BENCHMARK_REMOVE] += end - start;
  if (skiplist->length) {
    fprintf(stderr, "skiplist benchmark: incorrect length after remove\n");
    goto error;
  }
  skiplist_delete__fact(skiplist);
  return true;
 clock_error:
  perror("skiplist benchmark: clock_gettime");
 error:
  skiplist_delete__fact(skiplist);
  return false;
}

static bool now (f64 *dest)
{
  struct timespec time;
  if (clock_gettime(CLOCK_MONOTONIC, &time))
    return false;
  *dest = (f64) time.tv_sec + (f64) time.tv_nsec / 1000000000.0;
  return true;
}

static bool parse_f64 (const char *input, f64 *dest)
{
  char *end;
  f64 value;
  errno = 0;
  value = strtod(input, &end);
  if (errno || end == input || *end || ! isfinite(value))
    return false;
  *dest = value;
  return true;
}

static bool parse_u8 (const char *input, u8 *dest)
{
  uw value;
  if (! parse_uw(input, &value) || value > U8_MAX)
    return false;
  *dest = (u8) value;
  return true;
}

static bool parse_uw (const char *input, uw *dest)
{
  char *end;
  unsigned long long value;
  if (*input < '0' || *input > '9')
    return false;
  errno = 0;
  value = strtoull(input, &end, 10);
  if (errno || end == input || *end || value > (unsigned long long) UW_MAX)
    return false;
  *dest = (uw) value;
  return true;
}

static u64 random_u64 (u64 *state)
{
  u64 x = *state;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  *state = x;
  return x;
}

static void report
(const f64 *elapsed, uw count, uw rounds, u64 checksum)
{
  const char *name[BENCHMARK_OPERATION_COUNT] = {
    "insert", "find hit", "find miss", "remove"
  };
  u8 operation;
  f64 operations = (f64) count * (f64) rounds;
  printf("%-12s %16s %12s %14s %16s\n", "operation", "operations",
         "seconds", "ns/op", "operations/s");
  for (operation = 0; operation < BENCHMARK_OPERATION_COUNT;
       operation++)
    printf("%-12s %16.0f %12.6f %14.2f %16.0f\n", name[operation],
           operations, elapsed[operation],
           elapsed[operation] * 1000000000.0 / operations,
           operations / elapsed[operation]);
  printf("\nchecksum=%" PRIu64 "\n", checksum);
}

static void shuffle (uw *order, uw count, u64 *state)
{
  uw i;
  uw j;
  uw tmp;
  for (i = count; i > 1; i--) {
    j = (uw) (random_u64(state) % i);
    tmp = order[i - 1];
    order[i - 1] = order[j];
    order[j] = tmp;
  }
}

static void usage (const char *program)
{
  fprintf(stderr,
          "usage: %s [entries [rounds [max_height [spacing]]]]\n"
          "  entries, rounds, and max_height must be positive; "
          "spacing must be greater than 1.0\n",
          program);
}
