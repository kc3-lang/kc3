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
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include "../libkc3/kc3.h"
#include "httpd.h"

#if ! (defined(WIN32) || defined(WIN64))
static void httpd_signal (int s);
#endif
static void httpd_stop_clean (void);
static bool httpd_stop_init (void);

#if ! (defined(WIN32) || defined(WIN64))
static void httpd_signal (int s)
{
  daemon_stop_notify(s);
}
#endif

static void httpd_stop_clean (void)
{
#if ! (defined(WIN32) || defined(WIN64))
  signal(SIGINT, SIG_DFL);
  signal(SIGTERM, SIG_DFL);
#endif
  daemon_stop_clean();
}

static bool httpd_stop_init (void)
{
#if ! (defined(WIN32) || defined(WIN64))
  struct sigaction sa = {0};
#endif
  if (! daemon_stop_init())
    goto ko;
#if ! (defined(WIN32) || defined(WIN64))
  sa.sa_handler = httpd_signal;
  sigemptyset(&sa.sa_mask);
  sigaddset(&sa.sa_mask, SIGINT);
  sigaddset(&sa.sa_mask, SIGTERM);
  sa.sa_flags = SA_RESETHAND;
  if (sigaction(SIGINT, &sa, NULL) ||
      sigaction(SIGTERM, &sa, NULL))
    goto ko;
#endif
  return true;
 ko:
  err_write_1("httpd_stop_init: ");
  err_puts(strerror(errno));
  httpd_stop_clean();
  return false;
}

int main (int argc, char **argv)
{
  s_call call = {0};
  bool    daemonize = true;
  s_ident daemonize_ident;
  s_tag   daemonize_value = {0};
  const s_str dump_path = STR("kc3.dump");
  s32 e;
  s_env *env;
  char  err_buf[64] = {0};
  s64   err_fd = -1;
  s_str err_str = {0};
  s_str init = STR("./config/init.kc3");
  char  log_buf[64] = {0};
  s64   log_fd = -1;
  s_str log_str = {0};
  const s_sym *module = NULL;
  char *p;
  s32 r = 1;
  s32 skip = 0;
  time_t t;
  s_tag tmp = {0};
  const struct tm *utc = NULL;
  g_env_argv0_default = PROG;
  g_env_argv0_dir_default = PREFIX;
  if (! kc3_init(NULL, &argc, &argv))
    return 1;
  env = env_global();
  while (argc > 0 && argv[0] && argv[0][0] == '-') {
    skip = 1;
    p = argv[0] + 1;
    while (*p) {
      switch (*p) {
      case 'd':
        daemonize = false;
        break;
      case 'C':
        if (argc <= skip || ! argv[skip]) {
          err_puts("kc3_httpd: -C without an argument");
          assert(! "kc3_httpd: -C without an argument");
          kc3_clean(NULL);
          return 1;
        }
        if (chdir(argv[skip])) {
          e = errno;
          err_write_1("kc3_httpd: chdir: ");
          err_write_1(argv[skip]);
          err_write_1(": ");
          err_puts(strerror(e));
          assert(! "kc3_httpd: chdir");
          kc3_clean(NULL);
          return 1;
        }
        skip++;
        break;
      default:
        err_write_1("kc3_httpd: unknown flag: -");
        err_write_u8(*p);
        err_write_1("\n");
        assert(! "kc3_httpd: unknown flag");
        kc3_clean(NULL);
        return 1;
      }
      p++;
    }
    argc -= skip;
    argv += skip;
  }
  if (daemonize) {
    if ((t = time(NULL)) == -1) {
      kc3_clean(NULL);
      return 1;
    }
    if (! (utc = gmtime(&t))) {
      kc3_clean(NULL);
      return 1;
    }
    strftime(log_buf, sizeof(log_buf) - 1,
             "log/kc3_httpd_%Y-%m-%d_%H:%M:%S.log",
             utc);
    str_init_1(&log_str, NULL, log_buf);
    if (! file_open_w(&log_str, &log_fd)) {
      str_clean(&log_str);
      kc3_clean(NULL);
      return 1;
    }
    buf_file_close(env->out);
    if (dup2(log_fd, 1) < 0) {
      e = errno;
      err_write_1("kc3_httpd: dup2(log, stdout): ");
      err_puts(strerror(e));
      close(log_fd);
      str_clean(&log_str);
      kc3_clean(NULL);
      return 1;
    }
    if (close(log_fd) < 0) {
      e = errno;
      err_write_1("kc3_httpd: close(log): ");
      err_puts(strerror(e));
    }
    if (! buf_fd_open_w(env->out, 1)) {
      err_puts("kc3_httpd: buf_fd_open_w(stdout)");
      str_clean(&log_str);
      kc3_clean(NULL);
      return 1;
    }
    strftime(err_buf, sizeof(err_buf) - 1,
             "log/kc3_httpd_%Y-%m-%d_%H:%M:%S.error.log",
             utc);
    str_init_1(&err_str, NULL, err_buf);
    if (! file_open_w(&err_str, &err_fd)) {
      str_clean(&err_str);
      kc3_clean(NULL);
      return 1;
    }
    buf_file_close(env->err);
    if (dup2(err_fd, 2) < 0) {
      e = errno;
      err_write_1("kc3_httpd: dup2(log, stderr): ");
      err_puts(strerror(e));
      close(err_fd);
      str_clean(&err_str);
      kc3_clean(NULL);
      return 1;
    }
    if (close(err_fd) < 0) {
      e = errno;
      err_write_1("kc3_httpd: close(error log): ");
      err_puts(strerror(e));
    }
    if (! buf_fd_open_w(env->err, 2)) {
      err_puts("kc3_httpd: buf_fd_open_w(stderr)");
      str_clean(&err_str);
      kc3_clean(NULL);
      return 1;
    }
    buf_file_close(env->in);
    if (close(0) < 0) {
      e = errno;
      err_write_1("kc3_httpd: close(stdin): ");
      err_puts(strerror(e));
    }
  }
  ident_init(&daemonize_ident, &g_sym_KC3, sym_1("daemonize"));
  tag_init_bool(&daemonize_value, daemonize);
  env_def(env, &daemonize_ident, &daemonize_value);
  io_puts("KC3 HTTPd loading, please wait...");
#if ! (defined(WIN32) || defined(WIN64))
  if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
    err_puts("http_event_base_new: signal: SIGPIPE");
    assert(! "http_event_base_new: signal: SIGPIPE");
    kc3_clean(NULL);
    return 1;
  }
#endif
  module = sym_1("HTTPd");
  // TODO: env_module_is_loaded
  if (! file_access(&dump_path, &g_sym_r)) {
    if (! module_load(module)) {
      kc3_clean(NULL);
      return 1;
    }
    if (! call_init(&call)) {
      kc3_clean(NULL);
      return 1;
    }
    call.ident.module = module;
    call.ident.sym = sym_1("load_app");
    if (! eval_call(&call, &tmp)) {
      err_puts("kc3_httpd: eval_call");
      assert(! "kc3_httpd: eval_call");
      call_clean(&call);
      kc3_clean(NULL);
      return 1;
    }
    call_clean(&call);
    tag_clean(&tmp);
    if (! env_dump(env, &dump_path)) {
      err_puts("kc3_httpd: env_dump");
      assert(! "kc3_httpd: env_dump");
      kc3_clean(NULL);
      return 1;
    }
    kc3_clean(NULL);
    return 0;
  }
  if (file_access(&init, &g_sym_r)) {
    if (! env_load(env, &init, true)) {
      kc3_clean(NULL);
      return 1;
    }
  }
  securelevel(2);
  if (! httpd_stop_init()) {
    kc3_clean(NULL);
    return 1;
  }
  if (! call_init(&call))
    goto clean;
  call.ident.module = module;
  call.ident.sym = sym_1("main");
  // TODO: better argument parsing
  if (argc >= 2)
    call.arguments = list_new_str_1
      (NULL, argv[0], list_new_str_1
       (NULL, argv[1], NULL));
  else if (argc == 1)
    call.arguments = list_new_str_1(NULL, argv[0], NULL);
  else
    call.arguments = NULL;
  if (! eval_call(&call, &tmp)) {
    err_puts("kc3_httpd: eval_call");
    goto clean;
  }
  switch (tmp.type) {
  case TAG_U8:
    r = tmp.data.td_u8;
    break;
  default:
    err_write_1("invalid return type from main: ");
    err_inspect_tag(&tmp);
    err_write_1("\n");
  }
 clean:
  tag_clean(&tmp);
  call_clean(&call);
  httpd_stop_clean();
  kc3_clean(NULL);
  return r;
}
