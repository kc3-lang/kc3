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
#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <tls.h>
#include <unistd.h>
#include "alloc.h"
#include "assert.h"
#include "buf.h"
#include "buf_file.h"
#include "buf_inspect.h"
#include "buf_parse.h"
#include "compare.h"
#include "env.h"
#include "env_fork.h"
#include "fact.h"
#include "fact_action.h"
#include "facts.h"
#include "facts_connection.h"
#include "facts_cursor.h"
#include "facts_transaction.h"
#include "facts_with.h"
#include "file.h"
#include "hash.h"
#include "io.h"
#include "list.h"
#include "log.h"
#include "marshall.h"
#include "marshall_read.h"
#include "lock_pool.h"
#include "mutex.h"
#include "primehash.h"
#include "rwlock.h"
#include "securelevel.h"
#include "set__fact.h"
#include "set__tag.h"
#include "set_cursor__fact.h"
#include "skiplist__fact.h"
#include "skiplist_node__fact.h"
#include "str.h"
#include "sym.h"
#include "tag.h"

static void * facts_acceptor_loop_thread (void *arg);
static int    facts_compare_pfact_id_reverse (const void *a,
                                              const void *b);
static sw     facts_open_file_create (s_facts *facts,
                                      const s_str *path);
static sw     facts_open_log (s_facts *facts, s_buf *buf);
static bool * facts_remove_fact_internal (s_facts *facts,
                                          const s_fact *fact,
                                          const uw *event_id,
                                          bool *dest);

#define FACTS_OPEN_MEMOIZED_SIZE (1 << 20)
#define FACTS_OPEN_MEMOIZED_MASK (FACTS_OPEN_MEMOIZED_SIZE - 1)

typedef struct s_facts_opened {
  uw                     hash;
  s_str                  path;
  s_facts *              facts;
  struct s_facts_opened *next;
} s_facts_opened;

static s_facts_opened *g_facts_opened[FACTS_OPEN_MEMOIZED_SIZE];
static uw              g_facts_opened_count;
#if HAVE_PTHREAD
static pthread_mutex_t g_facts_opened_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

#define FACTS_INDEX_SP_INITIAL_SIZE 1024

static bool facts_index_sp_hash (const s_tag *subject,
                                 const s_tag *predicate, uw *dest)
{
  t_hash hash;
  assert(subject);
  assert(predicate);
  assert(dest);
  hash_init(&hash);
  if (! hash_update_tag(&hash, subject) ||
      ! hash_update_tag(&hash, predicate)) {
    hash_clean(&hash);
    return false;
  }
  *dest = hash_to_uw(&hash);
  hash_clean(&hash);
  return true;
}

static s_facts_index_sp_item ** facts_index_sp_find
(s_facts_index_sp *index, const s_tag *subject,
 const s_tag *predicate, uw hash)
{
  s_facts_index_sp_item **item;
  assert(index);
  assert(index->max);
  item = index->items + hash % index->max;
  while (*item &&
         ((*item)->hash != hash ||
          compare_tag((*item)->cursor_template.start.subject, subject) ||
          compare_tag((*item)->cursor_template.start.predicate, predicate)))
    item = &(*item)->next;
  return item;
}

static s_facts_index_sp * facts_index_sp_new (uw max)
{
  s_facts_index_sp *index;
  assert(max);
  if (max > UW_MAX / sizeof(s_facts_index_sp_item *))
    return NULL;
  if (! (index = alloc(sizeof(s_facts_index_sp))))
    return NULL;
  if (! (index->items = alloc(max *
                              sizeof(s_facts_index_sp_item *)))) {
    alloc_free(index);
    return NULL;
  }
  index->max = max;
  return index;
}

static void facts_index_sp_delete (s_facts_index_sp *index)
{
  s_facts_index_sp_item *item;
  s_facts_index_sp_item *next;
  uw i;
  if (! index)
    return;
  i = 0;
  while (i < index->max) {
    item = index->items[i];
    while (item) {
      next = item->next;
      alloc_free(item);
      item = next;
    }
    i++;
  }
  alloc_free(index->items);
  alloc_free(index);
}

static bool facts_index_sp_resize (s_facts_index_sp *index, uw max)
{
  uw bucket;
  uw i;
  s_facts_index_sp_item *item;
  s_facts_index_sp_item *next;
  s_facts_index_sp_item **items;
  assert(index);
  assert(max);
  if (max > UW_MAX / sizeof(s_facts_index_sp_item *))
    return false;
  if (! (items = alloc(max * sizeof(s_facts_index_sp_item *))))
    return false;
  i = 0;
  while (i < index->max) {
    item = index->items[i];
    while (item) {
      next = item->next;
      bucket = item->hash % max;
      item->next = items[bucket];
      items[bucket] = item;
      item = next;
    }
    i++;
  }
  alloc_free(index->items);
  index->items = items;
  index->max = max;
  return true;
}

static bool facts_index_sp_add (s_facts *facts,
                                s_skiplist_node__fact *node)
{
  uw hash;
  s_facts_index_sp_item **item;
  s_facts_index_sp_item *item_new;
  s_fact *fact;
  assert(facts);
  assert(facts->index_sp);
  assert(node);
  assert(node->fact);
  fact = node->fact;
  if (! facts_index_sp_hash(fact->subject, fact->predicate, &hash))
    return false;
  item = facts_index_sp_find(facts->index_sp, fact->subject,
                             fact->predicate, hash);
  if (*item) {
    if (compare_fact_spo(fact, (*item)->cursor_template.node->fact) < 0)
      (*item)->cursor_template.node = node;
    return true;
  }
  if (facts->index_sp->count >= facts->index_sp->max * 3 / 4) {
    if (facts->index_sp->max > UW_MAX / 2 ||
        ! facts_index_sp_resize(facts->index_sp,
                                facts->index_sp->max * 2))
      return false;
    item = facts_index_sp_find(facts->index_sp, fact->subject,
                               fact->predicate, hash);
  }
  if (! (item_new = alloc(sizeof(s_facts_index_sp_item))))
    return false;
  item_new->hash = hash;
  item_new->cursor_template.index = facts->index_spo;
  item_new->cursor_template.node = node;
  item_new->cursor_template.start.subject = fact->subject;
  item_new->cursor_template.start.predicate = fact->predicate;
  item_new->cursor_template.start.object = TAG_FIRST;
  item_new->cursor_template.end.subject = fact->subject;
  item_new->cursor_template.end.predicate = fact->predicate;
  item_new->cursor_template.end.object = TAG_LAST;
  item_new->next = *item;
  *item = item_new;
  facts->index_sp->count++;
  return true;
}

static bool facts_index_sp_remove (s_facts *facts, const s_fact *fact)
{
  uw hash;
  s_facts_index_sp_item **item;
  s_facts_index_sp_item *old;
  s_skiplist_node__fact *next;
  assert(facts);
  assert(facts->index_sp);
  assert(fact);
  if (! facts_index_sp_hash(fact->subject, fact->predicate, &hash))
    return false;
  item = facts_index_sp_find(facts->index_sp, fact->subject,
                             fact->predicate, hash);
  if (! *item)
    return false;
  if ((*item)->cursor_template.node->fact != fact)
    return true;
  next = SKIPLIST_NODE_NEXT__fact((*item)->cursor_template.node, 0);
  if (next &&
      ! compare_tag(next->fact->subject, fact->subject) &&
      ! compare_tag(next->fact->predicate, fact->predicate)) {
    (*item)->cursor_template.node = next;
    return true;
  }
  old = *item;
  *item = old->next;
  alloc_free(old);
  facts->index_sp->count--;
  return true;
}

bool facts_index_sp_rebuild (s_facts *facts)
{
  s_skiplist_node__fact *node;
  s_facts_index_sp *index;
  assert(facts);
  assert(facts->index_spo);
  if (! (index = facts_index_sp_new(FACTS_INDEX_SP_INITIAL_SIZE)))
    return false;
  facts_index_sp_delete(facts->index_sp);
  facts->index_sp = index;
  node = SKIPLIST_NODE_NEXT__fact(facts->index_spo->head, 0);
  while (node) {
    if (! facts_index_sp_add(facts, node)) {
      facts_index_sp_delete(facts->index_sp);
      facts->index_sp = NULL;
      return false;
    }
    node = SKIPLIST_NODE_NEXT__fact(node, 0);
  }
  return true;
}

s_facts_cursor * facts_index_sp_cursor (s_facts *facts,
                                        s_facts_cursor *cursor,
                                        s_tag *subject,
                                        s_tag *predicate)
{
  uw hash;
  s_facts_index_sp_item **item;
  assert(facts);
  assert(facts->index_sp);
  assert(cursor);
  assert(subject);
  assert(predicate);
  if (! facts_index_sp_hash(subject, predicate, &hash))
    return NULL;
  item = facts_index_sp_find(facts->index_sp, subject, predicate, hash);
  return facts_cursor_init_template(facts, cursor,
                                    *item ? &(*item)->cursor_template : NULL,
                                    facts->index_spo,
                                    subject, predicate);
}

static void facts_opened_lock (void)
{
#if HAVE_PTHREAD
  pthread_mutex_lock(&g_facts_opened_mutex);
#endif
}

static void facts_opened_unlock (void)
{
#if HAVE_PTHREAD
  pthread_mutex_unlock(&g_facts_opened_mutex);
#endif
}

static s_facts_opened * facts_opened_find (const s_str *path, uw hash)
{
  s_facts_opened *entry;
  entry = g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK];
  while (entry) {
    if (entry->hash == hash &&
        entry->path.size == path->size &&
        memcmp(entry->path.ptr.p_pvoid, path->ptr.p_pvoid,
               path->size) == 0)
      return entry;
    entry = entry->next;
  }
  return NULL;
}

static s_str * facts_full_path (const s_str *path, s_str *dest)
{
  char cwd[PATH_MAX];
  assert(path);
  assert(dest);
  if (path->size && path->ptr.p_pchar[0] == '/')
    return str_init_copy(dest, path);
  if (! getcwd(cwd, sizeof(cwd)))
    return NULL;
  return str_init_f(dest, "%s/%s", cwd, path->ptr.p_pchar);
}

static void facts_opened_remove (s_facts *facts)
{
  s_facts_opened **entry;
  s_facts *cached;
  uw i;
  assert(facts);
  if (! g_facts_opened_count)
    return;
  cached = NULL;
  facts_opened_lock();
  i = 0;
  while (i < FACTS_OPEN_MEMOIZED_SIZE && ! cached) {
    entry = &g_facts_opened[i];
    while (*entry) {
      if ((*entry)->facts == facts) {
        s_facts_opened *tmp = *entry;
        *entry = tmp->next;
        cached = tmp->facts;
        str_clean(&tmp->path);
        alloc_free(tmp);
        g_facts_opened_count--;
        break;
      }
      entry = &(*entry)->next;
    }
    i++;
  }
  facts_opened_unlock();
  if (cached)
    facts_delete(cached);
}

static void facts_opened_rename (s_facts *facts, const s_str *path)
{
  s_facts_opened **entry;
  s_str full_path = {0};
  uw hash;
  uw i;
  assert(facts);
  assert(path);
  if (! facts_full_path(path, &full_path))
    return;
  hash = primehash_uw_inline(&full_path, 0);
  facts_opened_lock();
  i = 0;
  while (i < FACTS_OPEN_MEMOIZED_SIZE) {
    entry = &g_facts_opened[i];
    while (*entry) {
      if ((*entry)->facts == facts) {
        s_facts_opened *tmp = *entry;
        *entry = tmp->next;
        tmp->hash = hash;
        str_clean(&tmp->path);
        tmp->path = full_path;
        full_path = (s_str) {0};
        tmp->next = g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK];
        g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK] = tmp;
        facts_opened_unlock();
        str_clean(&full_path);
        return;
      }
      entry = &(*entry)->next;
    }
    i++;
  }
  facts_opened_unlock();
  str_clean(&full_path);
}

s_facts_connection * facts_accept (s_facts *facts, s64 server_fd,
                                   p_tls server_tls)
{
  s64 client_fd;
  p_tls client_tls;
  assert(facts);
  assert(server_tls);
  client_fd = accept(server_fd, NULL, NULL);
  if (client_fd < 0) {
    if (! facts->shutting_down && errno != EINTR) {
      err_write_1("facts_accept: accept: ");
      err_puts(strerror(errno));
    }
    return NULL;
  }
  if (tls_accept_socket(server_tls, &client_tls, client_fd) < 0) {
    err_write_1("facts_accept: tls_accept_socket: ");
    err_puts(tls_error(server_tls));
    close(client_fd);
    return NULL;
  }
  return facts_connection_add(facts, client_fd, client_tls, true);
}

s_facts_acceptor * facts_acceptor_loop (s_facts *facts, s64 server,
                                         p_tls tls)
{
  s_facts_acceptor *acceptor;
  assert(facts);
  assert(tls);
  acceptor = alloc(sizeof(s_facts_acceptor));
  if (! acceptor)
    return NULL;
  acceptor->env = env_fork_new(env_global());
  if (! acceptor->env) {
    err_puts("facts_acceptor_loop: env_fork_new");
    alloc_free(acceptor);
    return NULL;
  }
  acceptor->facts = facts;
  acceptor->server = server;
  acceptor->tls = tls;
  acceptor->running = true;
  if (pthread_create(&acceptor->thread, NULL,
                     facts_acceptor_loop_thread, acceptor)) {
    err_puts("facts_acceptor_loop: pthread_create");
    env_fork_delete(acceptor->env);
    alloc_free(acceptor);
    return NULL;
  }
  return acceptor;
}

void facts_acceptor_loop_join (s_facts_acceptor *acceptor)
{
  struct sockaddr_storage addr;
  socklen_t addr_len;
  s64 fd;
  assert(acceptor);
  if (! acceptor->running)
    return;
  signal(SIGPIPE, SIG_IGN);
  acceptor->running = false;
  acceptor->facts->shutting_down = true;
  addr_len = sizeof(addr);
  if (acceptor->thread) {
    if (getsockname(acceptor->server, (struct sockaddr *) &addr,
                    &addr_len) == 0) {
      fd = socket(addr.ss_family, SOCK_STREAM, 0);
      if (fd >= 0) {
        connect(fd, (struct sockaddr *) &addr, addr_len);
        close(fd);
      }
    }
    pthread_join(acceptor->thread, NULL);
  }
  if (acceptor->server >= 0)
    close(acceptor->server);
}

static void * facts_acceptor_loop_thread (void *arg)
{
  s_facts_acceptor *acceptor;
  acceptor = arg;
  env_global_set(acceptor->env);
  while (acceptor->running) {
    if (! facts_accept(acceptor->facts, acceptor->server, acceptor->tls))
      break;
  }
  env_fork_delete(acceptor->env);
  acceptor->env = NULL;
  return NULL;
}

s_fact * facts_add_fact (s_facts *facts, s_fact *fact)
{
  assert(facts);
  assert(fact);
  if (securelevel(0) > 1 &&
      facts == env_global()->facts) {
    err_puts("facts_add_fact: cannot add fact to env facts with"
             " securelevel > 1");
    abort();
  }
  if (facts_connection_get_master(facts)) {
    if (! facts_send_to_master_add(facts, fact))
      return NULL;
    return fact;
  }
  return facts_add_fact_local(facts, fact);
}

s_fact * facts_add_fact_id (s_facts *facts, s_fact *fact)
{
  s_fact_action *action = NULL;
  s_fact tmp = {0};
  s_fact *f = NULL;
  s_set_item__fact *item;
  s_skiplist_node__fact *node_spo;
  assert(facts);
  assert(fact);
  if (fact->id == UW_MAX)
    return NULL;
#if HAVE_PTHREAD
  if (! rwlock_w(facts->rwlock))
    return NULL;
#endif
  if (facts->log && facts->log->failed &&
      (! facts->transaction || ! facts->transaction->rolling_back)) {
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.subject = facts_ref_tag(facts, fact->subject);
  if (! tmp.subject) {
    err_puts("facts_add_fact_id: facts_ref_tag subject");
    assert(! "facts_add_fact_id: facts_ref_tag subject");
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.predicate = facts_ref_tag(facts, fact->predicate);
  if (! tmp.predicate) {
    err_puts("facts_add_fact_id: facts_ref_tag predicate");
    assert(! "facts_add_fact_id: facts_ref_tag predicate");
    facts_unref_tag(facts, tmp.subject);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.object = facts_ref_tag(facts, fact->object);
  if (! tmp.object) {
    err_puts("facts_add_fact_id: facts_ref_tag object");
    assert(! "facts_add_fact_id: facts_ref_tag object");
    facts_unref_tag(facts, tmp.subject);
    facts_unref_tag(facts, tmp.predicate);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.id = 0;
  if ((item = set_get__fact(&facts->facts, &tmp))) {
    facts_unref_tag(facts, tmp.subject);
    facts_unref_tag(facts, tmp.predicate);
    facts_unref_tag(facts, tmp.object);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return &item->data;
  }
  tmp.id = fact->id;
  if (facts->transaction && ! facts->transaction->rolling_back &&
      ! (action = fact_action_new(facts, FACT_ACTION_ADD, &tmp,
                                  tmp.id, false)))
    goto ko;
  if (tmp.id >= facts->next_id)
    facts->next_id = tmp.id + 1;
  item = set_add__fact(&facts->facts, &tmp);
  if (! item) {
    err_puts("facts_add_fact_id: set_add__fact");
    assert(! "facts_add_fact_id: set_add__fact");
    goto ko;
  }
  f = &item->data;
  if (! skiplist_insert__fact(facts->index, f)) {
    err_puts("facts_add_fact_id: skiplist_insert__fact index");
    assert(! "facts_add_fact_id: skiplist_insert__fact index");
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! (node_spo = skiplist_insert__fact(facts->index_spo, f))) {
    err_puts("facts_add_fact_id: skiplist_insert__fact spo");
    assert(! "facts_add_fact_id: skiplist_insert__fact spo");
    skiplist_remove__fact(facts->index, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! skiplist_insert__fact(facts->index_pos, f)) {
    err_puts("facts_add_fact_id: skiplist_insert__fact pos");
    assert(! "facts_add_fact_id: skiplist_insert__fact pos");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! skiplist_insert__fact(facts->index_osp, f)) {
    err_puts("facts_add_fact_id: skiplist_insert__fact osp");
    assert(! "facts_add_fact_id: skiplist_insert__fact osp");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! facts_index_sp_add(facts, node_spo)) {
    err_puts("facts_add_fact_id: facts_index_sp_add");
    assert(! "facts_add_fact_id: facts_index_sp_add");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    skiplist_remove__fact(facts->index_osp, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! facts->transaction && facts->log &&
      facts_log_add(facts->log, tmp.id, &tmp) < 0) {
    err_puts("facts_add_fact_id: facts_log_add");
    facts_index_sp_remove(facts, f);
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    skiplist_remove__fact(facts->index_osp, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (action) {
    action->next = facts->transaction->log;
    facts->transaction->log = action;
  }
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return f;
 ko:
  fact_action_delete_all(action);
  facts_unref_tag(facts, tmp.subject);
  facts_unref_tag(facts, tmp.predicate);
  facts_unref_tag(facts, tmp.object);
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return NULL;
}

s_fact * facts_add_fact_local (s_facts *facts, s_fact *fact)
{
  s_fact_action *action = NULL;
  s_fact tmp = {0};
  s_fact *f = NULL;
  s_set_item__fact *item;
  s_skiplist_node__fact *node_spo;
  assert(facts);
  assert(fact);
#if HAVE_PTHREAD
  if (! rwlock_w(facts->rwlock))
    return NULL;
#endif
  if (facts->log && facts->log->failed &&
      (! facts->transaction || ! facts->transaction->rolling_back)) {
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.subject = facts_ref_tag(facts, fact->subject);
  if (! tmp.subject) {
    err_puts("facts_add_fact_local: facts_ref_tag subject");
    assert(! "facts_add_fact_local: facts_ref_tag subject");
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.predicate = facts_ref_tag(facts, fact->predicate);
  if (! tmp.predicate) {
    err_puts("facts_add_fact_local: facts_ref_tag predicate");
    assert(! "facts_add_fact_local: facts_ref_tag predicate");
    facts_unref_tag(facts, tmp.subject);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.object = facts_ref_tag(facts, fact->object);
  if (! tmp.object) {
    err_puts("facts_add_fact_local: facts_ref_tag object");
    assert(! "facts_add_fact_local: facts_ref_tag object");
    facts_unref_tag(facts, tmp.subject);
    facts_unref_tag(facts, tmp.predicate);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  tmp.id = 0;
  if ((item = set_get__fact(&facts->facts, &tmp))) {
    facts_unref_tag(facts, tmp.subject);
    facts_unref_tag(facts, tmp.predicate);
    facts_unref_tag(facts, tmp.object);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return &item->data;
  }
  if (! facts_next_id(facts, &tmp.id))
    goto ko;
  if (facts->transaction && ! facts->transaction->rolling_back &&
      ! (action = fact_action_new(facts, FACT_ACTION_ADD, &tmp,
                                  tmp.id, true)))
    goto ko;
  item = set_add__fact(&facts->facts, &tmp);
  if (! item) {
    err_puts("facts_add_fact_local: set_add__fact");
    assert(! "facts_add_fact_local: set_add__fact");
    goto ko;
  }
  f = &item->data;
  if (! skiplist_insert__fact(facts->index, f)) {
    err_puts("facts_add_fact_local: skiplist_insert__fact index");
    assert(! "facts_add_fact_local: skiplist_insert__fact index");
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! (node_spo = skiplist_insert__fact(facts->index_spo, f))) {
    err_puts("facts_add_fact_local: skiplist_insert__fact spo");
    assert(! "facts_add_fact_local: skiplist_insert__fact spo");
    skiplist_remove__fact(facts->index, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! skiplist_insert__fact(facts->index_pos, f)) {
    err_puts("facts_add_fact_local: skiplist_insert__fact pos");
    assert(! "facts_add_fact_local: skiplist_insert__fact pos");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! skiplist_insert__fact(facts->index_osp, f)) {
    err_puts("facts_add_fact_local: skiplist_insert__fact osp");
    assert(! "facts_add_fact_local: skiplist_insert__fact osp");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! facts_index_sp_add(facts, node_spo)) {
    err_puts("facts_add_fact_local: facts_index_sp_add");
    assert(! "facts_add_fact_local: facts_index_sp_add");
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    skiplist_remove__fact(facts->index_osp, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (! facts->transaction && facts->log &&
      facts_log_add(facts->log, tmp.id, &tmp) < 0) {
    err_puts("facts_add_fact_local: facts_log_add");
    facts_index_sp_remove(facts, f);
    skiplist_remove__fact(facts->index, f);
    skiplist_remove__fact(facts->index_spo, f);
    skiplist_remove__fact(facts->index_pos, f);
    skiplist_remove__fact(facts->index_osp, f);
    set_remove__fact(&facts->facts, f);
    goto ko;
  }
  if (action) {
    action->next = facts->transaction->log;
    facts->transaction->log = action;
  }
  if (! facts->transaction && facts->connections)
    facts_broadcast_add(facts, &tmp);
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return f;
 ko:
  fact_action_delete_all(action);
  facts_unref_tag(facts, tmp.subject);
  facts_unref_tag(facts, tmp.predicate);
  facts_unref_tag(facts, tmp.object);
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return NULL;
}

s_fact * facts_add_tags (s_facts *facts, s_tag *subject,
                         s_tag *predicate, s_tag *object)
{
  s_fact fact;
  if (securelevel(0) > 1 &&
      facts == env_global()->facts) {
    err_puts("facts_add_tags: cannot add tags to env facts with"
             " securelevel > 1");
    abort();
  }
  fact_init(&fact, subject, predicate, object);
  return facts_add_fact(facts, &fact);
}

s_facts * facts_broadcast_add (s_facts *facts, const s_fact *fact)
{
  s_facts_connection *conn;
  assert(facts);
  assert(fact);
  conn = facts->connections;
  while (conn) {
    if (conn->running && conn->is_master)
      facts_connection_send(conn, FACT_ACTION_ADD, fact);
    conn = conn->next;
  }
  return facts;
}

s_facts * facts_broadcast_remove (s_facts *facts, const s_fact *fact)
{
  s_facts_connection *conn;
  assert(facts);
  assert(fact);
  conn = facts->connections;
  while (conn) {
    if (conn->running && conn->is_master)
      facts_connection_send(conn, FACT_ACTION_REMOVE, fact);
    conn = conn->next;
  }
  return facts;
}

void facts_clean (s_facts *facts)
{
  s_facts_remove_log *log;
  s_facts_remove_log *next;
  str_zero(&facts->secret);
  if (facts->connections)
    facts_connections_close_all(facts);
  if (facts->log)
    facts_close(facts);
  facts_remove_all(facts);
  log = facts->remove_log;
  while (log) {
    next = log->next;
    fact_w_clean(&log->fact);
    alloc_free(log);
    log = next;
  }
  facts->remove_log = NULL;
  facts_index_sp_delete(facts->index_sp);
  skiplist_delete__fact(facts->index);
  skiplist_delete__fact(facts->index_osp);
  skiplist_delete__fact(facts->index_pos);
  skiplist_delete__fact(facts->index_spo);
  set_clean__fact(&facts->facts);
  set_clean__tag(&facts->tags);
  str_clean(&facts->secret);
#if HAVE_PTHREAD
  rwlock_pool_put(&facts->rwlock);
  mutex_pool_put(&facts->ref_count_mutex);
#endif
}

void facts_close (s_facts *facts)
{
  assert(facts->log);
  facts_opened_remove(facts);
  if (! facts->log)
    return;
  log_close(facts->log);
  log_delete(facts->log);
  facts->log = NULL;
}

bool facts_rename (s_facts *facts, const s_str *path)
{
  s_str after_dump_path = {0};
  s_str log_path = {0};
  assert(facts);
  assert(path);
  if (! facts->log)
    return false;
  if (! str_init_copy(&log_path, path))
    return false;
  if (facts->log->after_dump_path.size &&
      ! str_init_copy(&after_dump_path, path)) {
    str_clean(&log_path);
    return false;
  }
  str_clean(&facts->log->path);
  facts->log->path = log_path;
  if (after_dump_path.size) {
    str_clean(&facts->log->after_dump_path);
    facts->log->after_dump_path = after_dump_path;
  }
  facts_opened_rename(facts, path);
  return true;
}

s_facts_connection * facts_connect (s_facts *facts,
                                    const s_str *host,
                                    const s_str *service,
                                    p_tls_config config)
{
  struct addrinfo  hints = {0};
  struct addrinfo *res;
  struct addrinfo *res0;
  s64              sockfd;
  p_tls            tls;
  assert(facts);
  assert(host);
  assert(service);
  assert(config);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host->ptr.p_pchar, service->ptr.p_pchar, &hints, &res0)) {
    err_write_1("facts_connect: getaddrinfo: ");
    err_write_1(host->ptr.p_pchar);
    err_write_1(":");
    err_write_1(service->ptr.p_pchar);
    err_write_1(": ");
    err_puts(strerror(errno));
    return NULL;
  }
  sockfd = -1;
  res = res0;
  while (res) {
    sockfd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sockfd < 0) {
      res = res->ai_next;
      continue;
    }
    if (connect(sockfd, res->ai_addr, res->ai_addrlen) < 0) {
      close(sockfd);
      sockfd = -1;
      res = res->ai_next;
      continue;
    }
    break;
  }
  freeaddrinfo(res0);
  if (sockfd < 0) {
    err_write_1("facts_connect: connect: ");
    err_write_1(host->ptr.p_pchar);
    err_write_1(":");
    err_write_1(service->ptr.p_pchar);
    err_write_1(": ");
    err_puts(strerror(errno));
    return NULL;
  }
  tls = tls_client();
  if (! tls) {
    err_puts("facts_connect: tls_client");
    close(sockfd);
    return NULL;
  }
  if (tls_configure(tls, config) < 0) {
    err_write_1("facts_connect: tls_configure: ");
    err_puts(tls_error(tls));
    tls_free(tls);
    close(sockfd);
    return NULL;
  }
  if (tls_connect_socket(tls, sockfd, host->ptr.p_pchar) < 0) {
    err_write_1("facts_connect: tls_connect_socket: ");
    err_puts(tls_error(tls));
    tls_free(tls);
    close(sockfd);
    return NULL;
  }
  if (tls_handshake(tls) < 0) {
    err_write_1("facts_connect: tls_handshake: ");
    err_puts(tls_error(tls));
    tls_free(tls);
    close(sockfd);
    return NULL;
  }
  return facts_connection_add(facts, sockfd, tls, false);
}

int facts_compare_pfact_id_reverse (const void *a, const void *b)
{
  const s_fact *fa;
  const s_fact *fb;
  const s_fact * const *pfa;
  const s_fact * const *pfb;
  assert(a);
  assert(b);
  pfa = a;
  pfb = b;
  fa = *pfa;
  fb = *pfb;
  if (fa->id < fb->id)
    return 1;
  if (fa->id > fb->id)
    return -1;
  return 0;
}

void facts_delete (s_facts *facts)
{
  if (! facts) {
    err_puts("facts_delete: invalid argument");
    err_stacktrace();
    assert(! "facts_delete: invalid argument");
    return;
  }
  /* The memoization table owns its own reference. Keep its entry while
     releasing a caller reference; facts_opened_remove() releases the
     memoized reference when the entry is explicitly removed. */
#if HAVE_PTHREAD
  mutex_lock(facts->ref_count_mutex);
#endif
  if (facts->ref_count <= 0) {
    err_puts("facts_delete: invalid reference count");
    assert(! "facts_delete: invalid reference count");
    abort();
  }
  facts->ref_count--;
  if (false) {
    err_write_1("facts_delete: ");
    if (facts->log) {
      err_inspect_str(&facts->log->path);
      err_write_1(": ");
    }
    err_inspect_uw_decimal(facts->ref_count);
    err_write_1("\n");
  }
  if (facts->ref_count) {
#if HAVE_PTHREAD
    mutex_unlock(facts->ref_count_mutex);
#endif
    return;
  }
#if HAVE_PTHREAD
  mutex_unlock(facts->ref_count_mutex);
#endif
  facts_clean(facts);
  alloc_free(facts);
}

sw facts_dump (s_facts *facts, s_buf *buf)
{
  s_facts_cursor cursor;
  s_fact *fact;
  s_tag object = {0};
  s_tag predicate = {0};
  sw r;
  sw result = 0;
  s_tag subject = {0};
  assert(facts);
  assert(buf);
  tag_init_pvar(&subject, &g_sym_Tag);
  tag_init_pvar(&predicate, &g_sym_Tag);
  tag_init_pvar(&object, &g_sym_Tag);
  if ((r = buf_write_1(buf,
                       "%{module: KC3.Facts.Dump,\n"
                       "  version: 1}\n")) < 0)
    return r;
  result += r;
#if HAVE_PTHREAD
  rwlock_r(facts->rwlock);
#endif
  facts_with_0_id(facts, &cursor, subject.data.td_pvar, predicate.data.td_pvar,
                  object.data.td_pvar);
  if (! facts_cursor_next(&cursor, &fact))
    goto clean;
  while (fact) {
    if ((r = buf_inspect_uw_decimal(buf, fact->id)) < 0)
      goto clean;
    result += r;
    if ((r = buf_write_1(buf, " add ")) < 0)
      goto clean;
    result += r;
    if ((r = buf_inspect_fact(buf, fact)) < 0)
      goto clean;
    result += r;
    if ((r = buf_write_1(buf, "\n")) < 0)
      goto clean;
    result += r;
    if (! facts_cursor_next(&cursor, &fact))
      goto clean;
  }
  r = result;
 clean:
  facts_cursor_clean(&cursor);
  tag_clean(&subject);
  tag_clean(&predicate);
  tag_clean(&object);
#if HAVE_PTHREAD
  rwlock_unlock_r(facts->rwlock);
#endif
  return r;
}

sw facts_dump_file (s_facts *facts, const s_str *path)
{
  char b[BUF_SIZE];
  s_buf buf;
  s_env *env;
  FILE *fp;
  sw r = -1;
  assert(facts);
  assert(path);
  env = env_global();
  assert(env);
  if (env->trace) {
    err_write_1("facts_dump_file: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  fp = file_open(path, "wb");
  if (fp) {
    buf_init(&buf, false, sizeof(b), b);
    buf_file_open_w(&buf, fp);
    r = facts_dump(facts, &buf);
    buf_file_close(&buf);
    buf_clean(&buf);
    fclose(fp);
  }
  if (env->trace) {
    err_write_1("facts_dump_file: ");
    err_inspect_str(path);
    err_write_1(r >= 0 ? ": OK\n" : ": ERROR\n");
  }
  return r;
}

sw facts_dump_binary (s_facts *facts, s_buf *buf)
{
  s_facts_cursor cursor;
  s_fact *fact;
  s_marshall m = {0};
  s_tag object = {0};
  s_tag predicate = {0};
  sw r = 0;
  sw result = 0;
  s_tag subject = {0};
  assert(facts);
  assert(buf);
  tag_init_pvar(&subject, &g_sym_Tag);
  tag_init_pvar(&predicate, &g_sym_Tag);
  tag_init_pvar(&object, &g_sym_Tag);
  if (! marshall_init(&m, BUF_SIZE))
    return -1;
#if HAVE_PTHREAD
  rwlock_r(facts->rwlock);
#endif
  facts_with_0_id(facts, &cursor, subject.data.td_pvar, predicate.data.td_pvar,
                  object.data.td_pvar);
  if (! facts_cursor_next(&cursor, &fact))
    goto clean;
  while (fact) {
    marshall_uw(&m, false, fact->id);
    marshall_u8(&m, false, FACT_ACTION_ADD);
    marshall_fact(&m, false, fact);
    if ((r = marshall_to_buf(&m, buf)) < 0)
      goto clean;
    result += r;
    if (! facts_cursor_next(&cursor, &fact))
      goto clean;
  }
  r = result;
 clean:
  facts_cursor_clean(&cursor);
  tag_clean(&subject);
  tag_clean(&predicate);
  tag_clean(&object);
#if HAVE_PTHREAD
  rwlock_unlock_r(facts->rwlock);
#endif
  marshall_clean(&m);
  return r;
}

sw facts_dump_binary_file (s_facts *facts, const s_str *path)
{
  char b[BUF_SIZE];
  s_buf buf;
  s_env *env;
  FILE *fp;
  sw r = -1;
  assert(facts);
  assert(path);
  env = env_global();
  assert(env);
  if (env->trace) {
    err_write_1("facts_dump_binary_file: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  fp = file_open(path, "wb");
  if (fp) {
    buf_init(&buf, false, sizeof(b), b);
    buf_file_open_w(&buf, fp);
    r = facts_dump_binary(facts, &buf);
    buf_file_close(&buf);
    buf_clean(&buf);
    fclose(fp);
  }
  if (env->trace) {
    err_write_1("facts_dump_binary_file: ");
    err_inspect_str(path);
    err_write_1(r >= 0 ? ": OK\n" : ": ERROR\n");
  }
  return r;
}

s_fact ** facts_find_fact (s_facts *facts, const s_fact *fact,
                           s_fact **dest)
{
  s_fact f;
  s_set_item__fact *item;
  assert(facts);
  assert(fact);
#if HAVE_PTHREAD
  if (! rwlock_r(facts->rwlock))
    return NULL;
#endif
  if (! facts_find_tag(facts, fact->subject, &f.subject)) {
    err_puts("facts_find_fact: facts_find_tag subject");
    assert(! "facts_find_fact: facts_find_tag subject");
    goto clean;
  }
  if (! facts_find_tag(facts, fact->predicate, &f.predicate)) {
    err_puts("facts_find_fact: facts_find_tag predicate");
    assert(! "facts_find_fact: facts_find_tag predicate");
    goto clean;
  }
  if (! facts_find_tag(facts, fact->object, &f.object)) {
    err_puts("facts_find_fact: facts_find_tag object");
    assert(! "facts_find_fact: facts_find_tag object");
    goto clean;
  }
  f.id = 0;
  *dest = NULL;
  if (f.subject && f.predicate && f.object &&
      (item = set_get__fact(&facts->facts, &f)))
    *dest = &item->data;
#if HAVE_PTHREAD
  rwlock_unlock_r(facts->rwlock);
#endif
  return dest;
 clean:
#if HAVE_PTHREAD
  rwlock_unlock_r(facts->rwlock);
#endif
  return NULL;
}

s_fact ** facts_find_fact_by_tags (s_facts *facts, s_tag *subject,
                                   s_tag *predicate, s_tag *object,
                                   s_fact **dest)
{
  s_fact f = {subject, predicate, object, 0};
  return facts_find_fact(facts, &f, dest);
}

s_tag ** facts_find_tag (s_facts *facts, s_tag *tag, s_tag **dest)
{
  s_set_item__tag *item;
  assert(facts);
  assert(tag);
#if HAVE_PTHREAD
  if (! rwlock_r(facts->rwlock))
    return NULL;
#endif
  *dest = NULL;
  if ((item = set_get__tag(&facts->tags, tag)))
    *dest = &item->data;
#if HAVE_PTHREAD
  rwlock_unlock_r(facts->rwlock);
#endif
  return dest;
}

s_facts * facts_init (s_facts *facts)
{
  s_env *env;
  const u8 max_height = 20;
  const double spacing = 2.7;
  assert(facts);
  *facts = (s_facts) {0};
#if HAVE_PTHREAD
  if (! (facts->rwlock = rwlock_pool_get()) ||
      ! (facts->ref_count_mutex = mutex_pool_get()))
    goto ko;
#endif
  env = env_global()->identity_env;
#if HAVE_PTHREAD
  mutex_lock(env->next_facts_id_mutex);
#endif
  facts->id = env->next_facts_id++;
#if HAVE_PTHREAD
  mutex_unlock(env->next_facts_id_mutex);
#endif
  if (! set_init__tag(&facts->tags, 1024) ||
      ! set_init__fact(&facts->facts, 1024))
    goto ko;
  // id index
  facts->index = skiplist_new__fact(max_height, spacing);
  if (! facts->index)
    goto ko;
  facts->index->compare = compare_fact_id;
  // spo index
  facts->index_spo = skiplist_new__fact(max_height, spacing);
  if (! facts->index_spo)
    goto ko;
  facts->index_spo->compare = compare_fact_spo;
  // pos index
  facts->index_pos = skiplist_new__fact(max_height, spacing);
  if (! facts->index_pos)
    goto ko;
  facts->index_pos->compare = compare_fact_pos;
  // osp index
  facts->index_osp = skiplist_new__fact(max_height, spacing);
  if (! facts->index_osp)
    goto ko;
  facts->index_osp->compare = compare_fact_osp;
  // sp pattern index
  facts->index_sp = facts_index_sp_new(FACTS_INDEX_SP_INITIAL_SIZE);
  if (! facts->index_sp)
    goto ko;
  facts->next_id = 1;
  facts->ref_count = 1;
  return facts;
 ko:
  if (facts->index_sp)
    facts_index_sp_delete(facts->index_sp);
  if (facts->index)
    skiplist_delete__fact(facts->index);
  if (facts->index_spo)
    skiplist_delete__fact(facts->index_spo);
  if (facts->index_pos)
    skiplist_delete__fact(facts->index_pos);
  if (facts->index_osp)
    skiplist_delete__fact(facts->index_osp);
  set_clean__fact(&facts->facts);
  set_clean__tag(&facts->tags);
#if HAVE_PTHREAD
  rwlock_pool_put(&facts->rwlock);
  mutex_pool_put(&facts->ref_count_mutex);
#endif
  *facts = (s_facts) {0};
  return NULL;
}

sw facts_load (s_facts *facts, s_buf *buf, const s_str *path)
{
  s_fact   eval_fact;
  s_fact_w eval_fact_w;
  s_fact_w fact_w;
  uw id;
  sw r;
  bool replace;
  sw result = 0;
  assert(facts);
  assert(buf);
  if (env_global()->trace) {
    err_write_1("facts_load: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  if ((r = buf_read_1(buf,
                      "%{module: KC3.Facts.Dump,\n"
                      "  version: 1}\n")) <= 0) {
    err_write_1("facts_load: invalid or missing header: ");
    err_puts(path->ptr.p_pchar);
    assert(! "facts_load: invalid or missing header");
    return -1;
  }
  result += r;
#if HAVE_PTHREAD
  rwlock_w(facts->rwlock);
#endif
  while (1) {
    id = 0;
    if ((r = buf_parse_uw(buf, &id)) < 0)
      break;
    if (r) {
      result += r;
      if ((r = buf_read_1(buf, " ")) <= 0)
        break;
      result += r;
    }
    if ((r = buf_read_1(buf, "replace ")) < 0)
      break;
    if (r)
      replace = true;
    else {
      replace = false;
      if ((r = buf_read_1(buf, "add ")) <= 0)
        break;
    }
    result += r;
    if ((r = buf_parse_fact_w(buf, &fact_w)) <= 0) {
      err_write_1("facts_load: invalid fact line ");
      err_inspect_sw_decimal(buf->line);
      err_write_1(": ");
      err_puts(path->ptr.p_pchar);
      err_inspect_buf(buf);
      err_write_1("\n");
      assert(! "facts_load: invalid fact");
      goto ko;
    }
    result += r;
    if ((r = buf_read_1(buf, "\n")) <= 0) {
      fact_w_clean(&fact_w);
      err_write_1("facts_load: missing newline line ");
      err_inspect_sw_decimal(buf->line);
      err_write_1(": ");
      err_puts(path->ptr.p_pchar);
      err_inspect_buf(buf);
      assert(! "facts_load: missing newline");
      goto ko;
    }
    result += r;
    if (! fact_w_eval(&fact_w, &eval_fact_w)) {
      fact_w_clean(&fact_w);
      err_write_1("facts_load: failed to eval fact line ");
      err_inspect_sw_decimal(buf->line);
      err_write_1(": ");
      err_puts(path->ptr.p_pchar);
      err_inspect_buf(buf);
      assert(! "facts_load: invalid fact");
      goto ko;
    }
    if (! fact_init_fact_w(&eval_fact, &eval_fact_w)) {
      fact_w_clean(&eval_fact_w);
      fact_w_clean(&fact_w);
      err_write_1("facts_load: failed to eval fact line ");
      err_inspect_sw_decimal(buf->line);
      err_write_1(": ");
      err_puts(path->ptr.p_pchar);
      err_inspect_buf(buf);
      assert(! "facts_load: invalid fact");
      goto ko;
    }
    if (replace) {
      if (! facts_replace_fact(facts, &eval_fact)) {
	fact_w_clean(&eval_fact_w);
	fact_w_clean(&fact_w);
	err_write_1("facts_load: failed to replace fact line ");
	err_inspect_sw_decimal(buf->line);
	err_write_1(": ");
	err_puts(path->ptr.p_pchar);
	assert(! "facts_load: failed to replace fact");
	goto ko;
      }
    }
    else {
      if (! facts_add_fact(facts, &eval_fact)) {
	fact_w_clean(&eval_fact_w);
	fact_w_clean(&fact_w);
	err_write_1("facts_load: failed to add fact line ");
	err_inspect_sw_decimal(buf->line);
	err_write_1(": ");
	err_puts(path->ptr.p_pchar);
	assert(! "facts_load: failed to add fact");
	goto ko;
      }
    }
    fact_w_clean(&fact_w);
    fact_w_clean(&eval_fact_w);
  }
  if (env_global()->trace) {
    err_write_1("facts_load: ");
    err_inspect_str(path);
    err_write_1(": OK\n");
  }
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return result;
 ko:
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return -1;
}

sw facts_load_binary (s_facts *facts, const s_str *path)
{
  u8 action;
  s_env *env;
  s_fact fact;
  uw i;
  s_marshall_read mr = {0};
  sw result = -1;
  assert(facts);
  assert(path);
  env = env_global();
  assert(env);
  if (env->trace) {
    err_write_1("facts_load_binary: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  if (! marshall_read_init_file(&mr, path)) {
    err_puts("facts_load_binary: marshall_read_init_file");
    assert(! "facts_load_binary: marshall_read_init_file");
    goto ko;
  }
#if HAVE_PTHREAD
  rwlock_w(facts->rwlock);
#endif
  i = 0;
  while (1) {
    i++;
    if (! marshall_read_u8(&mr, false, &action))
      break;
    if (! marshall_read_fact(&mr, false, &fact)) {
      err_write_1("facts_load_binary: invalid fact #");
      err_inspect_uw_decimal(i);
      err_write_1(": ");
      err_inspect_str(path);
      err_write_1("\n");
      assert(! "facts_load_binary: invalid fact");
      goto ko_unlock;
    }
    switch (action) {
    case FACT_ACTION_REPLACE:
      if (! facts_replace_fact(facts, &fact)) {
	fact_clean_all(&fact);
	err_write_1("facts_load_binary: failed to replace fact #");
	err_inspect_uw_decimal(i);
	err_write_1(": ");
	err_inspect_str(path);
        err_write_1("\n");
	assert(! "facts_load_binary: failed to replace fact");
	goto ko_unlock;
      }
      break;
    case FACT_ACTION_ADD:
      if (! facts_add_fact(facts, &fact)) {
	fact_clean_all(&fact);
	err_write_1("facts_load_binary: failed to add fact #");
	err_inspect_sw_decimal(i);
	err_write_1(": ");
	err_inspect_str(path);
        err_write_1("\n");
	assert(! "facts_load_binary: failed to add fact");
	goto ko_unlock;
      }
      break;
    default:
      err_puts("facts_load_binary: invalid fact action");
      assert(! "facts_load_binary: invalid fact action");
      goto ko_unlock;
    }
  }
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  result = marshall_read_size(&mr);
  marshall_read_clean(&mr);
  if (env->trace) {
    err_write_1("facts_load_binary: ");
    err_inspect_str(path);
    err_write_1(": OK\n");
  }
  return result;
 ko_unlock:
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
 ko:
  marshall_read_clean(&mr);
  if (env->trace) {
    err_write_1("facts_load_binary: ");
    err_inspect_str(path);
    err_write_1(": ERROR\n");
  }
  return -1;
}

sw facts_load_file (s_facts *facts, const s_str *path)
{
  char b[BUF_SIZE];
  s_buf buf;
  FILE *fp;
  sw result;
  assert(facts);
  assert(path);
  fp = file_open(path, "rb");
  if (! fp)
    return -1;
  buf_init(&buf, false, sizeof(b), b);
  buf_file_open_r(&buf, fp);
  result = facts_load(facts, &buf, path);
  buf_file_close(&buf);
  buf_clean(&buf);
  fclose(fp);
  return result;
}

sw facts_log_add (s_log *log, uw id, const s_fact *fact)
{
  s_log_hook *hook;
  sw r = -1;
  sw result = 0;
  assert(log);
  assert(log->marshall);
  assert(fact);
  if (log->failed)
    return -1;
  if (log->after_dump_marshall) {
    if (! marshall_uw(log->after_dump_marshall, false, id) ||
        ! marshall_u8(log->after_dump_marshall, false, FACT_ACTION_ADD) ||
        ! marshall_fact(log->after_dump_marshall, false, fact))
      goto ko;
    if ((r = marshall_to_buf(log->after_dump_marshall, &log->after_dump_buf)) < 0)
      goto ko;
  }
  r = -1;
  if (! marshall_uw(log->marshall, false, id) ||
      ! marshall_u8(log->marshall, false, FACT_ACTION_ADD) ||
      ! marshall_fact(log->marshall, false, fact))
    goto ko;
  if ((r = marshall_to_buf(log->marshall, &log->buf)) < 0)
    goto ko;
  result += r;
  if (! marshall_reset_record(log->marshall)) {
    r = -1;
    goto ko;
  }
  if (log->after_dump_marshall &&
      ! marshall_reset_record(log->after_dump_marshall)) {
    r = -1;
    goto ko;
  }
  hook = log->hooks;
  while (hook) {
    hook->f(hook->context, FACT_ACTION_ADD, fact);
    hook = hook->next;
  }
  return result;
 ko:
  log->failed = true;
  err_puts("facts_log_add: error");
  return r;
}

sw facts_log_remove (s_log *log, uw id, const s_fact *fact)
{
  s_log_hook *hook;
  sw r = -1;
  sw result = 0;
  assert(log);
  assert(fact);
  assert(log->marshall);
  if (log->failed)
    return -1;
  if (log->after_dump_marshall) {
    if (! marshall_uw(log->after_dump_marshall, false, id) ||
        ! marshall_u8(log->after_dump_marshall, false, FACT_ACTION_REMOVE) ||
        ! marshall_fact(log->after_dump_marshall, false, fact))
      goto ko;
    if ((r = marshall_to_buf(log->after_dump_marshall, &log->after_dump_buf)) < 0)
      goto ko;
  }
  r = -1;
  if (! marshall_uw(log->marshall, false, id) ||
      ! marshall_u8(log->marshall, false, FACT_ACTION_REMOVE) ||
      ! marshall_fact(log->marshall, false, fact))
    goto ko;
  if ((r = marshall_to_buf(log->marshall, &log->buf)) < 0)
    goto ko;
  result += r;
  if (! marshall_reset_record(log->marshall)) {
    r = -1;
    goto ko;
  }
  if (log->after_dump_marshall &&
      ! marshall_reset_record(log->after_dump_marshall)) {
    r = -1;
    goto ko;
  }
  hook = log->hooks;
  while (hook) {
    hook->f(hook->context, FACT_ACTION_REMOVE, fact);
    hook = hook->next;
  }
  return result;
 ko:
  log->failed = true;
  err_puts("facts_log_remove: error");
  return r;
}

s_facts * facts_new (void)
{
  s_facts *facts;
  facts = alloc(sizeof(s_facts));
  if (! facts)
    return NULL;
  if (! facts_init(facts)) {
    alloc_free(facts);
    return NULL;
  }
  return facts;
}

s_facts * facts_new_ref (s_facts *src)
{
  assert(src);
#if HAVE_PTHREAD
  mutex_lock(src->ref_count_mutex);
#endif
  if (src->ref_count <= 0) {
    err_puts("facts_new_ref: invalid reference count");
    assert(! "facts_new_ref: invalid reference count");
    abort();
  }
  src->ref_count++;
  if (false) {
    err_write_1("facts_new_ref: ");
    if (src->log) {
      err_inspect_str(&src->log->path);
      err_write_1(": ");
    }
    err_inspect_uw_decimal(src->ref_count);
    err_write_1("\n");
  }
#if HAVE_PTHREAD
  mutex_unlock(src->ref_count_mutex);
#endif
  return src;
}

uw * facts_next_id (s_facts *facts, uw *dest)
{
  assert(facts);
  assert(dest);
  if (facts->next_id == UW_MAX) {
    err_puts("facts_next_id: id exhausted");
    assert(! "facts_next_id: id exhausted");
    return NULL;
  }
  *dest = facts->next_id++;
  return dest;
}

sw facts_open_buf (s_facts *facts, s_buf *buf, const s_str *path)
{
  sw r;
  sw result = 0;
  if ((r = facts_load(facts, buf, path)) <= 0)
    return r;
  result += r;
  if ((r = facts_open_log(facts, buf)) < 0)
    return r;
  result += r;
  return result;
}

sw facts_open_file (s_facts *facts, const s_str *path)
{
  u8 action;
  s_fact fact;
  u8 first_byte;
  FILE *fp;
  uw i;
  uw id;
  char in_buf[BUF_SIZE];
  s_buf in;
  s_marshall_read mr = {0};
  sw r;
  bool removed = false;
  sw result = 0;
  fp = fopen(path->ptr.p_pchar, "rb");
  if (! fp) {
    if (errno == ENOENT)
      return facts_open_file_create(facts, path);
    return -1;
  }
  if (fread(&first_byte, 1, 1, fp) != 1) {
    fclose(fp);
    return facts_open_file_create(facts, path);
  }
  fclose(fp);
  if (first_byte == '%') {
    fp = fopen(path->ptr.p_pchar, "rb");
    if (! fp)
      return -1;
    buf_init(&in, false, sizeof(in_buf), in_buf);
    buf_file_open_r(&in, fp);
    if ((r = facts_open_buf(facts, &in, path)) < 0) {
      buf_file_close(&in);
      buf_clean(&in);
      fclose(fp);
      return r;
    }
    result = r;
    buf_file_close(&in);
    buf_clean(&in);
    fclose(fp);
  }
  else {
    if (! marshall_read_init_file(&mr, path))
      return -1;
    i = 0;
    while (1) {
      while ((r = buf_peek_1(mr.buf, "KC3MARSH")) == 0) {
        if (buf_peek_1(mr.buf, "_KC3UW_") <= 0)
          goto end_binary;
        if (! marshall_read_uw(&mr, false, &id)) {
          err_write_1("facts_open_file: invalid id #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          marshall_read_clean(&mr);
          return -1;
        }
        if (! marshall_read_u8(&mr, false, &action)) {
          err_write_1("facts_open_file: invalid action #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          marshall_read_clean(&mr);
          return -1;
        }
        if (! marshall_read_fact(&mr, false, &fact)) {
          err_write_1("facts_open_file: invalid fact #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          marshall_read_clean(&mr);
          return -1;
        }
        switch (action) {
        case FACT_ACTION_ADD:
          if (! facts_add_fact_id(facts, &fact)) {
            err_write_1("facts_open_file: facts_add_fact #");
            err_inspect_uw_decimal(i);
            err_write_1(": ");
            err_inspect_str(path);
            err_write_1("\n");
            fact_clean_all(&fact);
            marshall_read_clean(&mr);
            return -1;
          }
          fact_clean_all(&fact);
          break;
        case FACT_ACTION_REMOVE:
          fact.id = id;
          if (! facts_remove_fact_id(facts, &fact, &removed)) {
            err_write_1("facts_open_file: facts_remove_fact #");
            err_inspect_uw_decimal(i);
            err_write_1(": ");
            err_inspect_str(path);
            err_write_1("\n");
            fact_clean_all(&fact);
            marshall_read_clean(&mr);
            return -1;
          }
          fact_clean_all(&fact);
          break;
        default:
          err_puts("facts_open_file: invalid fact action");
          marshall_read_clean(&mr);
          return -1;
        }
        i++;
        result++;
      }
      if (! marshall_read_chunk_file(&mr)) {
        err_write_1("facts_open_file: marshall_read_chunk_file: ");
        err_inspect_str(path);
        err_write_1("\n");
        marshall_read_clean(&mr);
        return -1;
      }
    }
  end_binary:
    marshall_read_clean(&mr);
  }
  if (facts_dump_binary_file(facts, path) < 0)
    return -1;
  fp = file_open(path, "ab");
  if (! fp)
    return -1;
  assert(! facts->log);
  if (! (facts->log = log_new())) {
    fclose(fp);
    return -1;
  }
  if (! log_open_binary(facts->log, fp, path)) {
    log_delete(facts->log);
    facts->log = NULL;
    fclose(fp);
    return -1;
  }
  return result;
}

p_facts * facts_open_memoized (const s_str *path, p_facts *dest)
{
  s_facts_opened *entry;
  s_facts *facts;
  s_str full_path = {0};
  uw hash;
  assert(path);
  assert(dest);
  if (! facts_full_path(path, &full_path))
    return NULL;
  hash = primehash_uw_inline(&full_path, 0);
  facts_opened_lock();
  entry = facts_opened_find(&full_path, hash);
  if (entry)
    facts = facts_new_ref(entry->facts);
  else
    facts = NULL;
  facts_opened_unlock();
  if (facts) {
    str_clean(&full_path);
    *dest = facts;
    return dest;
  }
  if (! (facts = facts_new()))
    goto error;
  if (facts_open_file(facts, &full_path) < 0) {
    facts_delete(facts);
    goto error;
  }
  facts_opened_lock();
  entry = facts_opened_find(&full_path, hash);
  if (entry) {
    s_facts *found = facts_new_ref(entry->facts);
    facts_opened_unlock();
    facts_delete(facts);
    str_clean(&full_path);
    if (! found)
      return NULL;
    *dest = found;
    return dest;
  }
  entry = alloc(sizeof(*entry));
  if (! entry || ! str_init_copy(&entry->path, &full_path)) {
    if (entry)
      alloc_free(entry);
    facts_opened_unlock();
    facts_delete(facts);
    goto error;
  }
  entry->hash = hash;
  entry->facts = facts_new_ref(facts);
  if (! entry->facts) {
    str_clean(&entry->path);
    alloc_free(entry);
    facts_opened_unlock();
    facts_delete(facts);
    goto error;
  }
  entry->next = g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK];
  g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK] = entry;
  g_facts_opened_count++;
  facts_opened_unlock();
  str_clean(&full_path);
  *dest = facts;
  return dest;
 error:
  str_clean(&full_path);
  return NULL;
}

bool facts_open_memoized_register (s_facts *facts, const s_str *path)
{
  s_facts_opened *entry;
  s_str full_path = {0};
  uw hash;
  assert(facts);
  assert(path);
  if (! facts_full_path(path, &full_path))
    return false;
  hash = primehash_uw_inline(&full_path, 0);
  facts_opened_lock();
  entry = facts_opened_find(&full_path, hash);
  if (entry) {
    bool result = (entry->facts == facts);
    facts_opened_unlock();
    str_clean(&full_path);
    return result;
  }
  entry = alloc(sizeof(*entry));
  if (! entry || ! str_init_copy(&entry->path, &full_path)) {
    if (entry)
      alloc_free(entry);
    facts_opened_unlock();
    str_clean(&full_path);
    return false;
  }
  entry->hash = hash;
  entry->facts = facts_new_ref(facts);
  if (! entry->facts) {
    str_clean(&entry->path);
    alloc_free(entry);
    facts_opened_unlock();
    str_clean(&full_path);
    return false;
  }
  entry->next = g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK];
  g_facts_opened[hash & FACTS_OPEN_MEMOIZED_MASK] = entry;
  g_facts_opened_count++;
  facts_opened_unlock();
  str_clean(&full_path);
  return true;
}

sw facts_open_file_after_dump (s_facts *facts, const s_str *path)
{
  u8 action;
  s_fact fact;
  u8 first_byte;
  FILE *fp;
  uw i;
  uw id;
  char in_buf[BUF_SIZE];
  s_buf in;
  s_log *log_save;
  s_marshall_read mr = {0};
  sw r;
  bool removed = false;
  sw result = 0;
  err_write_1("facts_open_file_after_dump: ");
  err_inspect_str(path);
  err_write_1("\n");
  fp = fopen(path->ptr.p_pchar, "rb");
  if (! fp) {
    if (errno == ENOENT)
      return facts_open_file_after_dump_create(facts, path);
    return -1;
  }
  if (fread(&first_byte, 1, 1, fp) != 1) {
    fclose(fp);
    return facts_open_file_after_dump_create(facts, path);
  }
  fclose(fp);
  log_save = facts->log;
  facts->log = NULL;
  if (first_byte == '%') {
    fp = fopen(path->ptr.p_pchar, "rb");
    if (! fp) {
      facts->log = log_save;
      return -1;
    }
    buf_init(&in, false, sizeof(in_buf), in_buf);
    buf_file_open_r(&in, fp);
    if ((r = facts_load(facts, &in, path)) <= 0) {
      buf_file_close(&in);
      buf_clean(&in);
      fclose(fp);
      facts->log = log_save;
      return r;
    }
    result = r;
    buf_file_close(&in);
    buf_clean(&in);
    fclose(fp);
  }
  else {
    err_write_1("facts_open_file_after_dump: binary format\n");
    if (! marshall_read_init_file(&mr, path)) {
      facts->log = log_save;
      return -1;
    }
    i = 0;
    while (1) {
      while ((r = buf_peek_1(mr.buf, "KC3MARSH")) == 0) {
        if (buf_peek_1(mr.buf, "_KC3UW_") <= 0)
          goto end_binary;
        if (! marshall_read_uw(&mr, false, &id)) {
          err_write_1("facts_open_file_after_dump: invalid id #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          assert(! "facts_open_file_after_dump: invalid id");
          marshall_read_clean(&mr);
          facts->log = log_save;
          return -1;
        }
        if (! marshall_read_u8(&mr, false, &action)) {
          err_write_1("facts_open_file_after_dump: invalid action #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          assert(! "facts_open_file_after_dump: invalid action");
          marshall_read_clean(&mr);
          facts->log = log_save;
          return -1;
        }
        if (! marshall_read_fact(&mr, false, &fact)) {
          err_write_1("facts_open_file_after_dump: invalid fact #");
          err_inspect_uw_decimal(i);
          err_write_1(": ");
          err_inspect_str(path);
          err_write_1("\n");
          assert(! "facts_open_file_after_dump: invalid fact");
          marshall_read_clean(&mr);
          facts->log = log_save;
          return -1;
        }
        if (false) {
          err_write_1("facts_open_file_after_dump: #");
          err_inspect_uw_decimal(i);
          err_write_1(" id=");
          err_inspect_uw_decimal(id);
          err_write_1(" action=");
          err_inspect_u8_decimal(action);
          err_write_1(" ");
          err_inspect_fact(&fact);
          err_write_1("\n");
        }
        switch (action) {
        case FACT_ACTION_ADD:
          if (! facts_add_fact_id(facts, &fact)) {
            err_write_1("facts_open_file_after_dump: facts_add_fact #");
            err_inspect_uw_decimal(i);
            err_write_1(": ");
            err_inspect_str(path);
            err_write_1("\n");
            assert(! "facts_open_file_after_dump: facts_add_fact");
            fact_clean_all(&fact);
            marshall_read_clean(&mr);
            facts->log = log_save;
            return -1;
          }
          fact_clean_all(&fact);
          break;
        case FACT_ACTION_REMOVE:
          fact.id = id;
          if (! facts_remove_fact_id(facts, &fact, &removed)) {
            err_write_1("facts_open_file_after_dump: facts_remove_fact #");
            err_inspect_uw_decimal(i);
            err_write_1(": ");
            err_inspect_str(path);
            err_write_1("\n");
            assert(! "facts_open_file_after_dump: facts_remove_fact");
            fact_clean_all(&fact);
            marshall_read_clean(&mr);
            facts->log = log_save;
            return -1;
          }
          fact_clean_all(&fact);
          break;
        default:
          err_puts("facts_open_file_after_dump: invalid fact action");
          marshall_read_clean(&mr);
          facts->log = log_save;
          return -1;
        }
        i++;
      }
      if (r > 0) {
        if (false)
          err_write_1("facts_open_file_after_dump: next chunk\n");
        result += marshall_read_size(&mr);
        if (! marshall_read_chunk_file(&mr)) {
          err_write_1("facts_open_file_after_dump: marshall_read_chunk_file: ");
          err_inspect_str(path);
          err_write_1("\n");
          assert(! "facts_open_file_after_dump: marshall_read_chunk_file");
          marshall_read_clean(&mr);
          facts->log = log_save;
          return -1;
        }
        continue;
      }
      break;
    }
  end_binary:
    err_write_1("facts_open_file_after_dump: replayed ");
    err_inspect_uw_decimal(i);
    err_write_1(" facts\n");
    marshall_read_clean(&mr);
  }
  facts->log = log_save;
  fp = file_open(path, "ab");
  if (! fp)
    return -1;
  bool log_created = false;
  if (! facts->log) {
    if (! (facts->log = log_new())) {
      err_puts("facts_open_file_after_dump: log_new");
      assert(! "facts_open_file_after_dump: log_new");
      fclose(fp);
      return -1;
    }
    log_created = true;
  }
  if (! log_open_after_dump(facts->log, fp, path)) {
    err_puts("facts_open_file_after_dump: log_open_after_dump");
    assert(! "facts_open_file_after_dump: log_open_after_dump");
    if (log_created) {
      log_delete(facts->log);
      facts->log = NULL;
    }
    fclose(fp);
    return -1;
  }
  return result;
}

sw facts_open_file_after_dump_create (s_facts *facts, const s_str *path)
{
  FILE *fp;
  fp = file_open(path, "wb");
  if (! fp)
    return -1;
  if (! facts->log &&
      ! (facts->log = log_new())) {
    fclose(fp);
    return -1;
  }
  if (! log_open_after_dump(facts->log, fp, path)) {
    fclose(fp);
    return -1;
  }
  return 0;
}

sw facts_open_file_create (s_facts *facts, const s_str *path)
{
  FILE *fp;
  sw r;
  sw result = 0;
  if ((r = facts_dump_binary_file(facts, path)) < 0)
    return r;
  result += r;
  fp = file_open(path, "ab");
  if (! fp)
    return -1;
  if (! (facts->log = log_new()))
  {
    fclose(fp);
    return -1;
  }
  if (! log_open_binary(facts->log, fp, path)) {
    log_delete(facts->log);
    facts->log = NULL;
    fclose(fp);
    return -1;
  }
  return result;
}

// TODO: if (binary) {
sw facts_open_log (s_facts *facts, s_buf *buf)
{
  bool b;
  s_fact_w fact_w;
  s_fact fact;
  uw id;
  sw r;
  sw result = 0;
  assert(facts);
  assert(buf);
  while (1) {
    id = 0;
    if ((r = buf_parse_uw(buf, &id)) < 0)
      break;
    if (r) {
      result += r;
      if ((r = buf_read_1(buf, " ")) <= 0)
        break;
      result += r;
    }
    if ((r = buf_read_1(buf, "add ")) < 0)
      break;
    if (r) {
      result += r;
      if ((r = buf_parse_fact_w(buf, &fact_w)) <= 0)
        break;
      result += r;
      if (! fact_init_fact_w(&fact, &fact_w))
        return -1;
      if (! facts_add_fact(facts, &fact))
        return -1;
      if (id >= facts->next_id)
        facts->next_id = id + 1;
      goto ok;
    }
    if ((r = buf_read_1(buf, "remove ")) <= 0)
      break;
    result += r;
    if ((r = buf_parse_fact_w(buf, &fact_w)) <= 0)
      break;
    result += r;
    if (! fact_init_fact_w(&fact, &fact_w))
      return -1;
    if (! facts_remove_fact(facts, &fact, &b))
      return -1;
    if (id >= facts->next_id)
      facts->next_id = id + 1;
  ok:
    fact_w_clean(&fact_w);
    if ((r = buf_read_1(buf, "\n")) <= 0)
      break;
    result += r;
  }
  return result;
}

s_tag * facts_ref_tag (s_facts *facts, s_tag *tag)
{
  s_set_item__tag *item;
  assert(facts);
  assert(tag);
  item = set_add__tag(&facts->tags, tag);
  if (! item) {
    err_write_1("facts_ref_tag: set_add__tag: ");
    err_inspect_tag(tag);
    err_write_1("\n");
    assert(! "facts_ref_tag: set_add__tag");
    return NULL;
  }
  item->usage++;
  return &item->data;
}

s_facts * facts_set_priority (s_facts *facts, u8 priority)
{
  assert(facts);
  facts->priority = priority;
  return facts;
}

s_facts * facts_set_server_count (s_facts *facts, uw server_count)
{
  assert(facts);
  facts->server_count = server_count;
  return facts;
}

s_facts * facts_set_secret (s_facts *facts, const s_str *secret)
{
  assert(facts);
  assert(secret);
  str_zero(&facts->secret);
  str_clean(&facts->secret);
  if (! str_init_copy(&facts->secret, secret))
    return NULL;
  return facts;
}

s_facts * facts_remove_all (s_facts *facts)
{
  bool b;
  uw count;
  s_set_cursor__fact cursor;
  s_fact **f;
  uw i;
  uw j;
  s_set_item__fact *item;
  assert(facts);
  if (! env_cleaning(false) &&
      securelevel(0) > 1 &&
      facts == env_global()->facts) {
    err_puts("facts_remove_all: cannot remove all facts from env facts"
             " with securelevel > 1 unless cleaning global env");
    abort();
  }
  count = facts->facts.count;
  if (! count)
    return facts;
  f = alloc(count * sizeof(s_fact *));
  if (! f)
    return NULL;
  // TODO: FIXME
  i = 0;
  set_cursor_init__fact(&facts->facts, &cursor);
  while (i < count &&
         (item = set_cursor_next__fact(&cursor))) {
    f[i] = &item->data;
    i++;
  }
  qsort(f, i, sizeof(s_fact *), facts_compare_pfact_id_reverse);
  j = 0;
  while (j < i) {
    if (! facts_remove_fact(facts, f[j], &b) ||
        ! b) {
      alloc_free(f);
      return NULL;
    }
    j++;
  }
  alloc_free(f);
  return facts;
}

bool * facts_remove_fact (s_facts *facts, const s_fact *fact,
                          bool *dest)
{
  assert(facts);
  assert(fact);
  if (! env_cleaning(false) &&
      securelevel(0) > 1 &&
      facts == env_global()->facts) {
    err_puts("facts_remove_fact: cannot remove fact from env facts with"
             " securelevel > 1 unless cleaning global env");
    abort();
  }
  if (facts_connection_get_master(facts)) {
    if (! facts_send_to_master_remove(facts, fact))
      return NULL;
    *dest = true;
    return dest;
  }
  return facts_remove_fact_local(facts, fact, dest);
}

bool * facts_remove_fact_id (s_facts *facts, const s_fact *fact,
                             bool *dest)
{
  return facts_remove_fact_internal(facts, fact, &fact->id, dest);
}

bool * facts_remove_fact_local (s_facts *facts, const s_fact *fact,
                                bool *dest)
{
  return facts_remove_fact_internal(facts, fact, NULL, dest);
}

static bool * facts_remove_fact_internal (s_facts *facts,
                                         const s_fact *fact,
                                         const uw *event_id,
                                         bool *dest)
{
  s_fact_action *action = NULL;
  s_fact f;
  s_fact *found;
  uw id = 0;
  s_facts_remove_log *log_entry = NULL;
  assert(facts);
  assert(fact);
#if HAVE_PTHREAD
  if (! rwlock_w(facts->rwlock))
    return NULL;
#endif
  if (event_id && (*event_id == UW_MAX || facts->transaction))
    goto ko;
  if (facts->log && facts->log->failed &&
      (! facts->transaction || ! facts->transaction->rolling_back))
    goto ko;
  if (! facts_find_fact(facts, fact, &found)) {
    err_puts("facts_remove_fact_local: facts_find_fact");
    assert(! "facts_remove_fact_local: facts_find_fact");
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    return NULL;
  }
  if ((found || event_id) &&
      (! facts->transaction || ! facts->transaction->rolling_back)) {
    if (event_id)
      id = *event_id;
    else if ((facts->transaction || facts->log || facts->server_count) &&
             ! facts_next_id(facts, &id))
      goto ko;
    if (facts->transaction) {
      if (! (action = fact_action_new(facts, FACT_ACTION_REMOVE, found,
                                      id, facts->server_count != 0)))
        goto ko;
    }
    else {
      if (facts->server_count) {
        if (! (log_entry = alloc(sizeof(s_facts_remove_log))))
          goto ko;
        f = found ? *found : *fact;
        if (! fact_w_init_fact(&log_entry->fact, &f)) {
          alloc_free(log_entry);
          log_entry = NULL;
          goto ko;
        }
        log_entry->id = id;
      }
      if (facts->log &&
          facts_log_remove(facts->log, id, found ? found : fact) < 0)
        goto ko;
      if (log_entry) {
        log_entry->next = facts->remove_log;
        facts->remove_log = log_entry;
        log_entry = NULL;
      }
      if (facts->server_count) {
        f = found ? *found : *fact;
        f.id = id;
        facts_broadcast_remove(facts, &f);
      }
    }
  }
  if (found) {
    if (false) {
      err_write_1("facts_remove_fact_local: ");
      err_inspect_fact(found);
      err_write_1("\n");
    }
    if (! skiplist_remove__fact(facts->index, found)) {
      err_puts("facts_remove_fact_local: skiplist_remove index");
      assert(! "facts_remove_fact_local: skiplist_remove index");
      goto ko;
    }
    if (false) {
      if (found->object->type == TAG_PVAR) {
        err_write_1("facts_remove_fact_local: pvar refcount before spo: ");
        err_inspect_sw(found->object->data.td_pvar->ref_count);
        err_write_1("\n");
      }
    }
    if (! facts_index_sp_remove(facts, found)) {
      err_puts("facts_remove_fact_local: facts_index_sp_remove");
      assert(! "facts_remove_fact_local: facts_index_sp_remove");
      goto ko;
    }
    if (! skiplist_remove__fact(facts->index_spo, found)) {
      err_puts("facts_remove_fact_local: skiplist_remove index_spo");
      assert(! "facts_remove_fact_local: skiplist_remove index_spo");
      goto ko;
    }
    if (! skiplist_remove__fact(facts->index_pos, found)) {
      err_puts("facts_remove_fact_local: skiplist_remove index_pos");
      err_write_1("  fact: ");
      err_inspect_fact(found);
      err_write_1("\n");
      assert(! "facts_remove_fact_local: skiplist_remove index_pos");
      goto ko;
    }
    if (! skiplist_remove__fact(facts->index_osp, found)) {
      err_puts("facts_remove_fact_local: skiplist_remove index_osp");
      assert(! "facts_remove_fact_local: skiplist_remove index_osp");
      goto ko;
    }
    f = *found;
    set_remove__fact(&facts->facts, found);
    facts_unref_tag(facts, f.subject);
    facts_unref_tag(facts, f.predicate);
    facts_unref_tag(facts, f.object);
    if (action) {
      action->next = facts->transaction->log;
      facts->transaction->log = action;
    }
    *dest = true;
  }
  else
    *dest = false;
  if (event_id && id >= facts->next_id)
    facts->next_id = id + 1;
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return dest;
 ko:
  if (log_entry) {
    fact_w_clean(&log_entry->fact);
    alloc_free(log_entry);
  }
  fact_action_delete_all(action);
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return NULL;
}

bool * facts_remove_fact_tags (s_facts *facts, s_tag *subject,
                               s_tag *predicate,
                               s_tag *object,
                               bool *dest)
{
  s_fact fact;
  s_facts_cursor cursor;
  s_fact *found;
  s_list *list = NULL;
  s_facts_transaction transaction;
  bool unbound;
  bool has_wildcard = false;
  bool b;
  assert(facts);
  assert(subject);
  assert(predicate);
  assert(object);
  if (! env_cleaning(false) &&
      securelevel(0) > 1 &&
      facts == env_global()->facts) {
    err_puts("facts_remove_fact_tags: cannot remove tags from env facts"
             " with securelevel > 1");
    abort();
  }
  if (! tag_is_unbound_var(subject, &unbound))
    return NULL;
  if (unbound)
    has_wildcard = true;
  if (! tag_is_unbound_var(predicate, &unbound))
    return NULL;
  if (unbound)
    has_wildcard = true;
  if (! tag_is_unbound_var(object, &unbound))
    return NULL;
  if (unbound)
    has_wildcard = true;
  if (! has_wildcard) {
    fact.subject = subject;
    fact.predicate = predicate;
    fact.object = object;
    return facts_remove_fact(facts, &fact, dest);
  }
#if HAVE_PTHREAD
  if (! rwlock_w(facts->rwlock))
    return NULL;
#endif
  if (! facts_with_tags(facts, &cursor, subject, predicate, object))
    goto error_unlock;
  if (! facts_cursor_next(&cursor, &found)) {
    facts_cursor_clean(&cursor);
    goto error_unlock;
  }
  while (found) {
    list = list_new(list);
    list->tag.type = TAG_FACT;
    list->tag.data.td_fact = *found;
    if (! facts_cursor_next(&cursor, &found)) {
      facts_cursor_clean(&cursor);
      list_delete_all(list);
      goto error_unlock;
    }
  }
  facts_cursor_clean(&cursor);
  if (! facts_transaction_start(facts, &transaction)) {
    list_delete_all(list);
    goto error_unlock;
  }
  while (list) {
    if (! facts_remove_fact(facts, &list->tag.data.td_fact, &b)) {
      list_delete_all(list);
      facts_transaction_rollback(facts, &transaction);
      goto error_unlock;
    }
    list = list_delete(list);
  }
  if (! facts_transaction_end(facts, &transaction))
    goto error_unlock;
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  *dest = true;
  return dest;
 error_unlock:
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  err_puts("facts_remove_fact_tags: cursor path failed");
  return NULL;
}

s_fact * facts_replace_fact (s_facts *facts, s_fact *fact)
{
  assert(facts);
  assert(fact);
  return facts_replace_tags(facts, fact->subject, fact->predicate,
                            fact->object);
}

s_fact * facts_replace_tags (s_facts *facts, s_tag *subject,
                             s_tag *predicate,
                             s_tag *object)
{
  bool b;
  s_facts_cursor cursor;
  s_fact *fact;
  s_list *list = NULL;
  s_facts_transaction transaction;
  s_tag pvar = {0};
  assert(facts);
  assert(subject);
  assert(predicate);
  assert(object);
  tag_init_pvar(&pvar, &g_sym_Tag);
#if HAVE_PTHREAD
  if (! rwlock_w(facts->rwlock)) {
    tag_clean(&pvar);
    return NULL;
  }
#endif
  if (! facts_with_tags(facts, &cursor, subject,
                        predicate, &pvar)) {
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    err_puts("facts_replace_tags: facts_with_tags");
    assert(! "facts_replace_tags: facts_with_tags");
    goto clean;
  }
  if (! facts_cursor_next(&cursor, &fact)) {
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    err_puts("facts_replace_tags: facts_cursor_next 1");
    assert(! "facts_replace_tags: facts_cursor_next 1");
    facts_cursor_clean(&cursor);
    goto clean;
  }
  while (fact) {
    list = list_new(list);
    list->tag.type = TAG_FACT;
    list->tag.data.td_fact = *fact;
    if (! facts_cursor_next(&cursor, &fact)) {
#if HAVE_PTHREAD
      rwlock_unlock_w(facts->rwlock);
#endif
      err_puts("facts_replace_tags: facts_cursor_next 2");
      assert(! "facts_replace_tags: facts_cursor_next 2");
      facts_cursor_clean(&cursor);
      list_delete_all(list);
      goto clean;
    }
  }
  facts_cursor_clean(&cursor);
  if (! facts_transaction_start(facts, &transaction)) {
    list_delete_all(list);
#if HAVE_PTHREAD
    rwlock_unlock_w(facts->rwlock);
#endif
    goto clean;
  }
  while (list) {
    if (! facts_remove_fact(facts, &list->tag.data.td_fact, &b)) {
      err_puts("facts_replace_tags: facts_remove_fact");
      assert(! "facts_replace_tags: facts_remove_fact");
      goto rollback;
    }
    if (! b) {
      err_puts("facts_replace_tags: facts_remove_fact:"
               " fact not found");
      assert(!("facts_replace_tags: facts_remove_fact:"
               " fact not found"));
      goto rollback;
    }
    list = list_delete(list);
  }
  fact = facts_add_tags(facts, subject, predicate, object);
  if (! fact)
    goto rollback;
  tag_clean(&pvar);
  if (! facts_transaction_end(facts, &transaction))
    fact = NULL;
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
  return fact;
 rollback:
  facts_transaction_rollback(facts, &transaction);
  list_delete_all(list);
#if HAVE_PTHREAD
  rwlock_unlock_w(facts->rwlock);
#endif
 clean:
  tag_clean(&pvar);
  return NULL;
}

sw facts_save_file (s_facts *facts, const s_str *path)
{
  char b[BUF_SIZE];
  s_buf buf;
  FILE *fp;
  sw r;
  sw result = 0;
  assert(facts);
  assert(path);
  if (env_global()->trace) {
    err_write_1("facts_save_file: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  if (! (fp = file_open(path, "wb"))) {
    r = -1;
    goto ko;
  }
  buf_init(&buf, false, sizeof(b), b);
  buf_file_open_w(&buf, fp);
  if ((r = facts_dump(facts, &buf)) < 0)
    goto clean;
  result += r;
  buf_flush(&buf);
  buf_file_close(&buf);
  buf_clean(&buf);
  if (! facts->log &&
      ! (facts->log = log_new()))
    goto clean;
  if (! log_open(facts->log, fp, path))
    goto clean;
  if (env_global()->trace) {
    err_write_1("facts_save_file: ");
    err_inspect_str(path);
    err_puts(": OK");
  }
  return result;
 clean:
  fclose(fp);
 ko:
  if (env_global()->trace) {
    err_write_1("facts_save_file: ");
    err_inspect_str(path);
    err_puts(": ERROR");
  }
  return r;
}

sw facts_save_binary_file (s_facts *facts, const s_str *path)
{
  FILE *fp;
  sw r;
  sw result = 0;
  assert(facts);
  assert(path);
  if (env_global()->trace) {
    err_write_1("facts_save_binary_file: ");
    err_inspect_str(path);
    err_write_1("\n");
  }
  if ((r = facts_dump_binary_file(facts, path)) < 0)
    goto ko;
  result += r;
  if (! (fp = file_open(path, "ab")))
    goto ko;
  if (! facts->log &&
      ! (facts->log = log_new()))
    goto clean;
  if (! log_open_binary(facts->log, fp, path))
    goto clean;
  if (env_global()->trace) {
    err_write_1("facts_save_binary_file: ");
    err_inspect_str(path);
    err_puts(": OK");
  }
  return result;
 clean:
  fclose(fp);
 ko:
  if (env_global()->trace) {
    err_write_1("facts_save_binary_file: ");
    err_inspect_str(path);
    err_puts(": ERROR");
  }
  return r;
}

bool facts_send_to_master_add (s_facts *facts, const s_fact *fact)
{
  s_facts_connection *master;
  assert(facts);
  assert(fact);
  master = facts_connection_get_master(facts);
  if (! master)
    return false;
  marshall_u8(&master->marshall, false, FACT_ACTION_ADD);
  marshall_fact(&master->marshall, false, fact);
  marshall_to_buf(&master->marshall, master->buf_rw.w);
  marshall_reset_ht(&master->marshall);
  return true;
}

bool facts_send_to_master_remove (s_facts *facts, const s_fact *fact)
{
  s_facts_connection *master;
  assert(facts);
  assert(fact);
  master = facts_connection_get_master(facts);
  if (! master)
    return false;
  marshall_u8(&master->marshall, false, FACT_ACTION_REMOVE);
  marshall_fact(&master->marshall, false, fact);
  marshall_to_buf(&master->marshall, master->buf_rw.w);
  marshall_reset_ht(&master->marshall);
  return true;
}

bool facts_unref_tag (s_facts *facts, s_tag *tag)
{
  s_set_item__tag *item;
  assert(facts);
  assert(tag);
  item = set_get__tag(&facts->tags, tag);
  if (item) {
    item->usage--;
    if (! item->usage)
      set_remove_item__tag(&facts->tags, item);
    return true;
  }
  return false;
}
