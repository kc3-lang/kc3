#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <unistd.h>
#include "kc3.h"
#include "probe.h"
#include "rwlock.h"
#include "socket_buf.h"

#if HAVE_PTHREAD

void lock_pool_objects_test (void);

static void test_buffers (void)
{
  s_buf buf = {0};
  s_buf copy = {0};
  const s_lock_pool_config config = {1, 2};
  char data[] = "word ";
  s_buf failed;
  s_buf moved;
  s_buf saved;
  s_rwlock stack_lock;
  s_str str = STR("copy");
  s_buf view = {0};
  CHECK(lock_pools_init(&config));
  CHECK(buf_init(&buf, false, sizeof(data), data) == &buf);
  CHECK(buf.rwlock && buf.rwlock_owned);
  CHECK(buf_init_str_copy(&copy, &str) == &copy);
  CHECK(copy.rwlock_owned && copy.rwlock != buf.rwlock);
  CHECK(rwlock_pool_get() == NULL);
  memset(&failed, 0xA5, sizeof(failed));
  memcpy(&saved, &failed, sizeof(saved));
  CHECK(buf_init_const(&failed, 4, "fail") == NULL);
  CHECK(buf_init_alloc(&failed, 8) == NULL);
  CHECK(! memcmp(&failed, &saved, sizeof(failed)));
  view = buf;
  view.rwlock_owned = false;
  buf_clean(&view);
  CHECK(! view.rwlock && ! view.rwlock_owned);
  CHECK(rwlock_pool_get() == NULL);
  CHECK(rwlock_init(&stack_lock) == &stack_lock);
  view.rwlock = &stack_lock;
  view.rwlock_owned = false;
  buf_clean(&view);
  CHECK(stack_lock.ready);
  CHECK(rwlock_w(&stack_lock) == &stack_lock);
  CHECK(rwlock_unlock_w(&stack_lock) == &stack_lock);
  rwlock_clean(&stack_lock);
  moved = buf;
  buf = (s_buf) {0};
  buf_clean(&buf);
  CHECK(rwlock_pool_get() == NULL);
  CHECK(buf_write_1(&moved, "ok") == 2);
  buf_clean(&moved);
  CHECK(! moved.rwlock && ! moved.rwlock_owned);
  buf_clean(&moved);
  buf_clean(&copy);
  CHECK(lock_pools_clean());
}

static void test_buffer_exhaustion (void)
{
  s_buf buf;
  const s_lock_pool_config config = {0, 1};
  const s_str end = STR(" ");
  s_str result = {0};
  CHECK(lock_pools_init(&config));
  CHECK(buf_init_1_const(&buf, "word ") == &buf);
  CHECK(buf_read_until_space_into_str(&buf, &result) == -1);
  CHECK(buf.rpos == 0 && ! buf.save && buf.rwlock->count == 0);
  CHECK(buf_read_until_str_into_str(&buf, &end, &result) == -1);
  CHECK(buf.rpos == 0 && ! buf.save && buf.rwlock->count == 0);
  CHECK(buf_read_word_into_str(&buf, &result) == -1);
  CHECK(buf.rpos == 0 && ! buf.save && buf.rwlock->count == 0);
  CHECK(pthread_rwlock_trywrlock(&buf.rwlock->rwlock) == 0);
  CHECK(pthread_rwlock_unlock(&buf.rwlock->rwlock) == 0);
  CHECK(! result.ptr.p_pvoid);
  buf_clean(&buf);
  CHECK(lock_pools_clean());
}

static void test_counters (void)
{
  const s_lock_pool_config config = {1, 1};
  s_counter counter;
  s_counter failed;
  s_tag result = {0};
  s_tag value = {.type = TAG_INTEGER};
  CHECK(lock_pools_init(&config));
  CHECK(integer_init_u64(&value.data.td_integer, 123));
  CHECK(counter_init(&counter, &value) == &counter);
  CHECK(counter.mutex && mutex_pool_get() == NULL);
  CHECK(counter_init(&failed, &value) == NULL);
  CHECK(! failed.mutex);
  CHECK(counter_get(&counter, &result) == &result);
  CHECK(compare_tag(&result, &value) == 0);
  tag_clean(&result);
  counter_clean(&counter);
  CHECK(! counter.mutex);
  CHECK(counter_new(&value));
  tag_clean(&value);
  kc3_clean(NULL);
  CHECK(mutex_pool_get() == NULL && rwlock_pool_get() == NULL);
}

static void test_sockets (void)
{
  struct sockaddr_in addr = {0};
  s_lock_pool_config config = {1, 0};
  char data[1024];
  s_env env = {0};
  s_buf err = {0};
  int fd[2];
  s_mutex *held = NULL;
  uw i;
  s_rwlock rwlock;
  s_socket_buf saved;
  s_socket_buf sb;
  addr.sin_family = AF_INET;
  addr.sin_port = htons(1);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  CHECK(rwlock_init(&rwlock) == &rwlock);
  err.ptr.p_pchar = data;
  err.size = sizeof(data);
  err.rwlock = &rwlock;
  err.rwlock_owned = false;
  env.err = &err;
  CHECK(env_global_set(&env));
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
  for (i = 0; i < 4; i++) {
    config.rwlock_capacity = i < 2 ? i : 2;
    CHECK(lock_pools_init(&config));
    if (i == 2)
      CHECK((held = mutex_pool_get()) != NULL);
    memset(&sb, 0xA5, sizeof(sb));
    memcpy(&saved, &sb, sizeof(saved));
    if (i < 3) {
      CHECK(! socket_buf_init(&sb, fd[0], (struct sockaddr *) &addr,
                               sizeof(addr)));
      CHECK(! memcmp(&sb, &saved, sizeof(sb)));
      CHECK(fcntl(fd[0], F_GETFD) >= 0);
    }
    else {
      CHECK(socket_buf_init(&sb, fd[0], (struct sockaddr *) &addr,
                             sizeof(addr)) == &sb);
      CHECK(sb.buf_rw.r->rwlock_owned && sb.buf_rw.w->rwlock_owned);
      CHECK(sb.buf_rw.r->rwlock != sb.buf_rw.w->rwlock);
      CHECK(! mutex_pool_get() && ! rwlock_pool_get());
      CHECK(socket_buf_can_close(&sb));
      CHECK(! socket_buf_can_close(&sb));
      socket_buf_close(&sb);
      CHECK(! sb.buf_rw.r && ! sb.buf_rw.w && sb.closed_mutex);
      socket_buf_clean(&sb);
      CHECK(! sb.closed_mutex);
      socket_buf_clean(&sb);
    }
    mutex_pool_put(&held);
    CHECK(lock_pools_clean());
  }
  CHECK(close(fd[1]) == 0);
  env.err = NULL;
  env_clean(&env);
  buf_clean(&err);
  rwlock_clean(&rwlock);
}

static void test_marshalling (void)
{
  s_lock_pool_config config = {1, 4};
  s_marshall m;
  s_marshall_read mr;
  uw result;
  s_str str = {0};
  CHECK(lock_pools_init(&config));
  CHECK(marshall_init(&m, 1024) == &m);
  CHECK(marshall_uw(&m, false, 123) == &m);
  CHECK(marshall_to_str(&m, &str) == &str);
  marshall_clean(&m);
  CHECK(lock_pools_clean());
  for (config.rwlock_capacity = 0; config.rwlock_capacity < 3;
       config.rwlock_capacity++) {
    CHECK(lock_pools_init(&config));
    CHECK(marshall_init(&m, 1024) == NULL);
    CHECK(lock_pools_clean());
  }
  config.rwlock_capacity = 1;
  CHECK(lock_pools_init(&config));
  CHECK(marshall_read_init_str(&mr, &str) == NULL);
  CHECK(! mr.buf && ! mr.heap);
  CHECK(lock_pools_clean());
  config.rwlock_capacity = 2;
  CHECK(lock_pools_init(&config));
  CHECK(marshall_read_init_str(&mr, &str) == &mr);
  CHECK(mr.buf->ptr.p_pvoid == mr.heap->ptr.p_pvoid);
  CHECK(mr.buf->rwlock != mr.heap->rwlock);
  CHECK(mr.buf->rwlock_owned && mr.heap->rwlock_owned);
  CHECK(marshall_read_uw(&mr, false, &result) == &mr && result == 123);
  marshall_read_clean(&mr);
  CHECK(lock_pools_clean());
  str_clean(&str);
}

void lock_pool_objects_test (void)
{
  test_buffers();
  test_buffer_exhaustion();
  test_counters();
  test_sockets();
  test_marshalling();
}

#endif
