#include <stdlib.h>
#include "kc3.h"
#include "callable.h"
#include "cfn.h"
#include "probe.h"
#include "ht.h"
#include "sym_ht.h"

#if HAVE_PTHREAD

void lock_pool_owners_test (void);

static s_mutex *g_held_mutex[65536];
static uw g_held_count;
static s_rwlock *g_held_rwlock[65536];
static uw g_held_rwlock_count;

static void hold_mutexes (void)
{
  s_mutex *mutex;
  CHECK(! g_held_count);
  while ((mutex = mutex_pool_get())) {
    CHECK(g_held_count < 65536);
    g_held_mutex[g_held_count++] = mutex;
  }
}

static void release_mutexes (void)
{
  while (g_held_count)
    mutex_pool_put(g_held_mutex + --g_held_count);
}

static void hold_rwlocks (void)
{
  s_rwlock *rwlock;
  CHECK(! g_held_rwlock_count);
  while ((rwlock = rwlock_pool_get())) {
    CHECK(g_held_rwlock_count < 65536);
    g_held_rwlock[g_held_rwlock_count++] = rwlock;
  }
}

static void release_rwlocks (void)
{
  while (g_held_rwlock_count)
    rwlock_pool_put(g_held_rwlock + --g_held_rwlock_count);
}

#define TEST_RESTORE(name, type, field)                                  \
  static void test_restore_ ## name (type *src)                          \
  {                                                                    \
    s_marshall m;                                                       \
    s_marshall_read mr;                                                 \
    type restored = {0};                                                \
    s_str str;                                                          \
    CHECK(marshall_init(&m, 4096) == &m);                               \
    CHECK(marshall_ ## name(&m, false, src) == &m);                     \
    CHECK(marshall_to_str(&m, &str) == &str);                           \
    marshall_clean(&m);                                                 \
    CHECK(marshall_read_init_str(&mr, &str) == &mr);                    \
    CHECK(marshall_read_ ## name(&mr, false, &restored) == &mr);         \
    CHECK(restored.field && restored.field != src->field);              \
    name ## _clean(&restored);                                          \
    marshall_read_clean(&mr);                                           \
    restored = (type) {0};                                              \
    CHECK(marshall_read_init_str(&mr, &str) == &mr);                    \
    hold_mutexes();                                                     \
    CHECK(! marshall_read_ ## name(&mr, false, &restored));              \
    CHECK(! restored.field);                                           \
    release_mutexes();                                                  \
    marshall_read_clean(&mr);                                           \
    str_clean(&str);                                                    \
  }

TEST_RESTORE(tuple, s_tuple, mutex)
TEST_RESTORE(var, s_var, mutex)
TEST_RESTORE(call, s_call, mutex)
TEST_RESTORE(cfn, s_cfn, cif_mutex)
TEST_RESTORE(struct, s_struct, mutex)
TEST_RESTORE(struct_type, s_struct_type, mutex)

static void test_tuples (void)
{
  s_tuple copy;
  s_tuple failed = {0};
  s_tuple moved;
  s_tuple tuple;
  s_tag value = {.type = TAG_UW, .data.td_uw = 42};
  CHECK(tuple_init_2(&tuple, &value, &value) == &tuple);
  test_restore_tuple(&tuple);
  CHECK(tuple_init_copy(&copy, &tuple) == &copy);
  CHECK(tuple.mutex && copy.mutex != tuple.mutex);
  CHECK(tuple_new_ref(&tuple) == &tuple && tuple.ref_count == 2);
  tuple_delete(&tuple);
  CHECK(tuple.ref_count == 1 && tuple.mutex);
  hold_mutexes();
  CHECK(! tuple_init(&failed, 2));
  CHECK(! failed.tag && ! failed.mutex);
  release_mutexes();
  moved = tuple;
  tuple = (s_tuple) {0};
  tuple_clean(&tuple);
  CHECK(moved.tag[0].data.td_uw == 42);
  tuple_clean(&moved);
  tuple_clean(&copy);
}

static void test_vars (void)
{
  s_var copy;
  s_var failed = {0};
  s_var var;
  s_tag value = {.type = TAG_UW, .data.td_uw = 42};
  CHECK(var_init(&var, &g_sym_Tag) == &var);
  CHECK(var_set(&var, &value) == &var);
  test_restore_var(&var);
  CHECK(var_init_copy(&copy, &var) == &copy);
  CHECK(var.mutex && copy.mutex != var.mutex);
  CHECK(copy.bound && copy.tag.data.td_uw == 42);
  CHECK(var_new_ref(&var) == &var && var.ref_count == 2);
  var_delete(&var);
  CHECK(var.ref_count == 1 && var.mutex);
  hold_mutexes();
  CHECK(! var_init(&failed, &g_sym_Tag));
  CHECK(! failed.mutex);
  release_mutexes();
  var_clean(&copy);
  var_clean(&var);
}

static void test_callable_restore (s_callable *src)
{
  s_marshall m;
  s_marshall_read mr;
  s_callable *restored;
  s_str str;
  CHECK(marshall_init(&m, 4096) == &m);
  CHECK(marshall_callable(&m, false, src) == &m);
  CHECK(marshall_to_str(&m, &str) == &str);
  marshall_clean(&m);
  CHECK((restored = calloc(1, sizeof(*restored))) != NULL);
  CHECK(marshall_read_init_str(&mr, &str) == &mr);
  CHECK(marshall_read_callable(&mr, false, restored) == &mr);
  CHECK(restored->mutex && restored->mutex != src->mutex);
  CHECK(restored->data.cfn.cif_mutex &&
        restored->data.cfn.cif_mutex != src->data.cfn.cif_mutex);
  callable_delete(restored);
  marshall_read_clean(&mr);
  CHECK((restored = calloc(1, sizeof(*restored))) != NULL);
  CHECK(marshall_read_init_str(&mr, &str) == &mr);
  hold_mutexes();
  mutex_pool_put(g_held_mutex + --g_held_count);
  CHECK(! marshall_read_callable(&mr, false, restored));
  CHECK(! restored->mutex && ! restored->data.cfn.cif_mutex);
  CHECK((g_held_mutex[g_held_count] = mutex_pool_get()) != NULL);
  g_held_count++;
  CHECK(! mutex_pool_get());
  release_mutexes();
  free(restored);
  marshall_read_clean(&mr);
  str_clean(&str);
}

static void test_calls (void)
{
  s_call call;
  s_call copy;
  s_call failed = {0};
  s_callable *callable;
  s_callable *callable_copy;
  s_cfn cfn;
  s_cfn cfn_copy;
  CHECK(call_init(&call) == &call);
  test_restore_call(&call);
  CHECK(call_init_copy(&copy, &call) == &copy);
  CHECK(call.mutex && copy.mutex != call.mutex);
  CHECK((callable = callable_new()) != NULL);
  CHECK((callable_copy = callable_new_copy(callable)) != NULL);
  CHECK(callable_copy->mutex != callable->mutex);
  CHECK(cfn_init(&cfn, sym_1("getpid"), NULL, &g_sym_Sw) == &cfn);
  test_restore_cfn(&cfn);
  CHECK(cfn_init_copy(&callable->data.cfn, &cfn));
  callable->type = CALLABLE_CFN;
  test_callable_restore(callable);
  CHECK(cfn_init_copy(&cfn_copy, &cfn) == &cfn_copy);
  CHECK(cfn.cif_mutex && cfn_copy.cif_mutex != cfn.cif_mutex);
  hold_mutexes();
  CHECK(! call_init(&failed));
  CHECK(! failed.mutex);
  CHECK(! callable_new());
  CHECK(! cfn_init_copy(&cfn_copy, &cfn));
  release_mutexes();
  cfn_clean(&cfn_copy);
  cfn_clean(&cfn);
  callable_delete(callable_copy);
  callable_delete(callable);
  call_clean(&copy);
  call_clean(&call);
}

static void test_structs (void)
{
  s_struct copy;
  s_struct failed = {0};
  s_struct s;
  s_struct_type *st;
  s_struct_type st_copy;
  s_struct_type st_failed = {0};
  CHECK((st = struct_type_new(&g_sym_Tag, NULL)) != NULL);
  test_restore_struct_type(st);
  CHECK(struct_type_init_copy(&st_copy, st) == &st_copy);
  CHECK(st->mutex && st_copy.mutex != st->mutex);
  CHECK(struct_init_with_type(&s, st) == &s);
  test_restore_struct(&s);
  CHECK(struct_init_copy(&copy, &s) == &copy);
  CHECK(s.mutex && copy.mutex != s.mutex);
  hold_mutexes();
  CHECK(! struct_init(&failed, NULL));
  CHECK(! failed.mutex);
  CHECK(! struct_type_init(&st_failed, &g_sym_Tag, NULL));
  CHECK(! st_failed.mutex);
  release_mutexes();
  struct_clean(&copy);
  struct_clean(&s);
  struct_type_clean(&st_copy);
  struct_type_delete(st);
}

static void test_tables (void)
{
  s_ht failed = {0};
  s_ht ht;
  s_sym_ht *symbols;
  s_tag value = {.type = TAG_UW, .data.td_uw = 42};
  CHECK(ht_init(&ht, &g_sym_Tag, 16) == &ht);
  CHECK(ht.rwlock && ht.ref_count_mutex);
  CHECK(ht_add(&ht, &value) && ht_has(&ht, &value));
  CHECK((symbols = sym_ht_new(4)) != NULL);
  CHECK(sym_ht_register(symbols, &g_sym_Tag, NULL) == &g_sym_Tag);
  CHECK(sym_ht_find(symbols, &g_sym_Tag.str) == &g_sym_Tag);
  hold_mutexes();
  CHECK(! ht_init(&failed, &g_sym_Tag, 16));
  CHECK(! failed.rwlock && ! failed.ref_count_mutex && ! failed.items);
  release_mutexes();
  hold_rwlocks();
  CHECK(! ht_init(&failed, &g_sym_Tag, 16));
  CHECK(! failed.rwlock && ! failed.ref_count_mutex && ! failed.items);
  CHECK(! sym_ht_new(4));
  release_rwlocks();
  sym_ht_delete(symbols);
  ht_clean(&ht);
}

static void test_facts_restore (s_facts *src)
{
  s_facts restored = {0};
  uw i;
  s_marshall m;
  s_marshall_read mr;
  s_mutex *mutex = NULL;
  s_rwlock *rwlock = NULL;
  s_str str;
  CHECK(marshall_init(&m, 1024 * 1024) == &m);
  CHECK(marshall_facts(&m, false, src) == &m);
  CHECK(marshall_to_str(&m, &str) == &str);
  marshall_clean(&m);
  for (i = 0; i < 2; i++) {
    if (i) {
      CHECK(facts_init(&restored) == &restored);
      mutex = restored.ref_count_mutex;
      rwlock = restored.rwlock;
    }
    CHECK(marshall_read_init_str(&mr, &str) == &mr);
    CHECK(marshall_read_facts(&mr, false, &restored) == &mr);
    CHECK(restored.ref_count_mutex && restored.rwlock);
    CHECK(restored.ref_count_mutex != src->ref_count_mutex &&
          restored.rwlock != src->rwlock);
    CHECK(! i || (restored.ref_count_mutex == mutex &&
                  restored.rwlock == rwlock));
    facts_clean(&restored);
    restored = (s_facts) {0};
    marshall_read_clean(&mr);
  }
  CHECK(marshall_read_init_str(&mr, &str) == &mr);
  hold_mutexes();
  CHECK(! marshall_read_facts(&mr, false, &restored));
  CHECK(! restored.ref_count_mutex && ! restored.rwlock);
  release_mutexes();
  hold_rwlocks();
  CHECK(! marshall_read_facts(&mr, false, &restored));
  CHECK(! restored.ref_count_mutex && ! restored.rwlock);
  release_rwlocks();
  marshall_read_clean(&mr);
  str_clean(&str);
}

static void test_facts (void)
{
  s_facts failed = {0};
  s_facts facts;
  CHECK(facts_init(&facts) == &facts);
  CHECK(facts.rwlock && facts.ref_count_mutex);
  test_facts_restore(&facts);
  hold_mutexes();
  CHECK(! facts_init(&failed));
  CHECK(! failed.rwlock && ! failed.ref_count_mutex && ! failed.index);
  release_mutexes();
  hold_rwlocks();
  CHECK(! facts_init(&failed));
  CHECK(! failed.rwlock && ! failed.ref_count_mutex && ! failed.index);
  release_rwlocks();
  facts_clean(&facts);
}

static void test_cursors (void)
{
  s_facts_with_cursor cursor;
  s_facts_with_cursor failed = {0};
  s_fact *found;
  s_tag object = {.type = TAG_UW, .data.td_uw = 42};
  s_tag predicate = {.type = TAG_UW, .data.td_uw = 43};
  s_tag subject = {.type = TAG_UW, .data.td_uw = 44};
  t_facts_spec spec = {&subject, &predicate, &object, NULL, NULL};
  s_facts facts;
  CHECK(facts_init(&facts) == &facts);
  CHECK(facts_with(&facts, &cursor, spec) == &cursor);
  CHECK(cursor.mutex);
  CHECK(facts_with_cursor_next(&cursor, &found) == &found && ! found);
  CHECK(! cursor.mutex && ! cursor.levels && ! cursor.spec);
  facts_with_cursor_clean(&cursor);
  facts_with_cursor_clean(&cursor);
  hold_mutexes();
  CHECK(! facts_with(&facts, &failed, spec));
  CHECK(! failed.mutex && ! failed.levels && ! failed.spec);
  release_mutexes();
  facts_with_cursor_clean(&failed);
  facts_clean(&facts);
}

static void test_identity_locks (void)
{
  s_env failed = {0};
  uw i;
  uw n;
  s_env *parent = env_global();
  CHECK(parent->identity_env == parent);
  CHECK(parent->next_facts_id_mutex && parent->next_pointer_id_mutex &&
        parent->next_var_id_mutex);
  for (n = 0; n < 3; n++) {
    hold_mutexes();
    for (i = 0; i < n; i++)
      mutex_pool_put(g_held_mutex + --g_held_count);
    CHECK(! env_init(&failed, NULL, NULL));
    CHECK(! failed.next_facts_id_mutex &&
          ! failed.next_pointer_id_mutex &&
          ! failed.next_var_id_mutex && ! failed.stacktrace);
    CHECK(env_global() == parent);
    for (i = 0; i < n; i++) {
      CHECK((g_held_mutex[g_held_count] = mutex_pool_get()) != NULL);
      g_held_count++;
    }
    CHECK(! mutex_pool_get());
    release_mutexes();
  }
}

static void test_copy_exhaustion (void)
{
  s_env *env = env_global();
  s_tuple failed = {0};
  s_tag failed_tag = {0};
  s_tag nested = {0};
  bool pass_by_copy = env->pass_by_copy;
  s_tuple src;
  s_tag value = {.type = TAG_UW, .data.td_uw = 42};
  s_tag var = {0};
  CHECK(tag_init_ptuple(&nested, 2));
  CHECK(tuple_init_2(&src, &nested, &value) == &src);
  tag_clean(&nested);
  CHECK(tag_init_pvar(&var, &g_sym_Tag));
  env->pass_by_copy = true;
  hold_mutexes();
  CHECK(tag_init_copy(&failed_tag, &var) == &failed_tag);
  CHECK(failed_tag.data.td_pvar == var.data.td_pvar);
  tag_clean(&failed_tag);
  failed_tag = (s_tag) {0};
  CHECK(! tag_init_copy(&failed_tag, src.tag));
  CHECK(failed_tag.type == TAG_VOID);
  tag_clean(&failed_tag);
  mutex_pool_put(g_held_mutex + --g_held_count);
  CHECK(! tuple_init_copy(&failed, &src));
  CHECK(! failed.mutex);
  CHECK((g_held_mutex[g_held_count] = mutex_pool_get()) != NULL);
  g_held_count++;
  CHECK(! mutex_pool_get());
  release_mutexes();
  env->pass_by_copy = pass_by_copy;
  tag_clean(&var);
  tuple_clean(&src);
}

void lock_pool_owners_test (void)
{
  test_tuples();
  test_vars();
  test_calls();
  test_structs();
  test_tables();
  test_facts();
  test_cursors();
  test_identity_locks();
  test_copy_exhaustion();
}

#endif
