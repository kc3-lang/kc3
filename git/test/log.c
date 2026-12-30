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
#include "../../libkc3/kc3.h"
#include <git2.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(test) do {                                               \
  if (! (test)) {                                                     \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);          \
    exit(1);                                                          \
  }                                                                   \
} while (0)

static uw g_commit_lookups;
static uw g_revwalk_steps;

static int count_commit_lookup (git_commit **dest, git_repository *repo,
                                 const git_oid *oid)
{
  g_commit_lookups++;
  return git_commit_lookup(dest, repo, oid);
}

static int count_revwalk_next (git_oid *oid, git_revwalk *walker)
{
  g_revwalk_steps++;
  return git_revwalk_next(oid, walker);
}

/* Instrument the production implementation to distinguish hits from
   recomputation without adding a public cache/testing API. */
#define git_commit_lookup count_commit_lookup
#define git_revwalk_next count_revwalk_next
#include "../log.c"
#undef git_commit_lookup
#undef git_revwalk_next

static git_oid make_tree (git_repository *repo, const char *content)
{
  git_oid blob_oid;
  git_oid subtree_oid;
  git_oid tree_oid;
  git_treebuilder *builder;
  CHECK(! git_blob_create_from_buffer(&blob_oid, repo, content,
                                      strlen(content)));
  CHECK(! git_treebuilder_new(&builder, repo, NULL));
  CHECK(! git_treebuilder_insert(NULL, builder, "nested.txt", &blob_oid,
                                 GIT_FILEMODE_BLOB));
  CHECK(! git_treebuilder_write(&subtree_oid, builder));
  git_treebuilder_free(builder);
  CHECK(! git_treebuilder_new(&builder, repo, NULL));
  CHECK(! git_treebuilder_insert(NULL, builder, "file.txt", &blob_oid,
                                 GIT_FILEMODE_BLOB));
  CHECK(! git_treebuilder_insert(NULL, builder, "dir", &subtree_oid,
                                 GIT_FILEMODE_TREE));
  CHECK(! git_treebuilder_write(&tree_oid, builder));
  git_treebuilder_free(builder);
  return tree_oid;
}

static git_oid make_commit (git_repository *repo, const git_oid *tree_id,
                            const char *message, const git_oid *a,
                            const git_oid *b)
{
  git_oid oid;
  git_commit *parents[2] = {NULL, NULL};
  git_signature *sig;
  git_tree *tree;
  CHECK(! git_tree_lookup(&tree, repo, tree_id));
  CHECK(! git_signature_new(&sig, "Cache Test", "cache@example.test",
                            1700000000 + (a != NULL) + (b != NULL), 0));
  if (a)
    CHECK(! git_commit_lookup(parents, repo, a));
  if (b)
    CHECK(! git_commit_lookup(parents + 1, repo, b));
  CHECK(! git_commit_create(&oid, repo, NULL, sig, sig, NULL, message,
                            tree, (a != NULL) + (b != NULL),
                            (const git_commit **) parents));
  git_commit_free(parents[0]);
  git_commit_free(parents[1]);
  git_signature_free(sig);
  git_tree_free(tree);
  return oid;
}

static void set_branch (git_repository *repo, const git_oid *oid)
{
  git_reference *ref;
  CHECK(! git_reference_create(&ref, repo, "refs/heads/main", oid, 1,
                               NULL));
  git_reference_free(ref);
}

static p_list query (git_repository *repo, const char *rev,
                    const char *path, s32 skip, s32 limit)
{
  s_str revision;
  s_str filename;
  s_tag skip_tag;
  s_tag limit_tag;
  p_list result = NULL;
  str_init_1(&revision, NULL, rev);
  str_init_1(&filename, NULL, path);
  tag_init_s32(&skip_tag, skip);
  tag_init_s32(&limit_tag, limit);
  g_commit_lookups = 0;
  g_revwalk_steps = 0;
  CHECK(kc3_git_log(&repo, &revision, &filename, &skip_tag, &limit_tag,
                    &result));
  return result;
}

static void check_oid (p_list result, const git_oid *oid)
{
  char hex[GIT_OID_HEXSZ + 1];
  s_tag *value;
  CHECK(result && result->tag.type == TAG_MAP);
  value = result->tag.data.td_map.value + 4;
  CHECK(value->type == TAG_STR);
  git_oid_tostr(hex, sizeof(hex), oid);
  CHECK(value->data.td_str.size == GIT_OID_HEXSZ);
  CHECK(! memcmp(value->data.td_str.ptr.p_pchar, hex, GIT_OID_HEXSZ));
}

static void check_cached (git_repository *repo, const char *rev,
                         const char *path, const git_oid *oid)
{
  p_list result = query(repo, rev, path, 0, 1);
  if (oid)
    check_oid(result, oid);
  else
    CHECK(! result);
  CHECK(! g_commit_lookups && ! g_revwalk_steps);
  list_delete_all(result);
}

static void check_queries (const char *directory, p_list *merge_result)
{
  char repo_path[PATH_MAX];
  char shallow_path[PATH_MAX];
  char hex[GIT_OID_HEXSZ + 1];
  git_repository *repo;
  git_oid tree;
  git_oid changed_tree;
  git_oid base;
  git_oid head;
  git_oid changed;
  git_oid merge;
  git_oid tag_oid;
  git_object *object;
  git_signature *sig;
  p_list result;
  p_list saved;
  u32 count;
  FILE *shallow;
  s_str revision;
  s_str path;
  s_tag zero;
  s_tag one;
  CHECK(snprintf(repo_path, sizeof(repo_path), "%s/repo.git", directory)
         > 0);
  CHECK(! git_repository_init(&repo, repo_path, 1));
  tree = make_tree(repo, "first\n");
  changed_tree = make_tree(repo, "second\n");
  base = make_commit(repo, &tree, "initial", NULL, NULL);
  head = make_commit(repo, &tree, "same tree, different commit", &base,
                      NULL);
  changed = make_commit(repo, &changed_tree, "changed", &head, NULL);
  merge = make_commit(repo, &changed_tree, "merge", &changed, &base);
  set_branch(repo, &head);
  result = query(repo, "main", "", 0, 1);
  check_oid(result, &head);
  CHECK(g_commit_lookups && ! g_revwalk_steps);
  /* Neither the miss result nor a hit result may alias the cache. */
  result->tag.data.td_map.value[1].data.td_str.free.p_pchar[0] = '!';
  list_delete_all(result);
  result = query(repo, "main", "", 0, 1);
  CHECK(! g_commit_lookups && ! g_revwalk_steps);
  CHECK(result->tag.data.td_map.value[1].data.td_str.ptr.p_pchar[0] == 's');
  result->tag.data.td_map.value[1].data.td_str.free.p_pchar[0] = '!';
  list_delete_all(result);
  result = query(repo, "main", "", 0, 1);
  CHECK(result->tag.data.td_map.value[1].data.td_str.ptr.p_pchar[0] == 's');
  list_delete_all(result);
  git_oid_tostr(hex, sizeof(hex), &head);
  check_cached(repo, hex, "", &head);

  result = query(repo, "main", "file.txt", 0, 1);
  check_oid(result, &base);
  CHECK(g_revwalk_steps);
  list_delete_all(result);
  check_cached(repo, hex, "file.txt", &base);
  result = query(repo, "main", "dir", 0, 1);
  check_oid(result, &base);
  list_delete_all(result);
  check_cached(repo, "main", "dir", &base);
  result = query(repo, "main", "absent", 0, 1);
  CHECK(! result && g_revwalk_steps);
  check_cached(repo, "main", "absent", NULL);

  /* Ref movement selects a new key even when file trees are identical. */
  set_branch(repo, &base);
  result = query(repo, "main", "", 0, 1);
  check_oid(result, &base);
  CHECK(g_commit_lookups);
  list_delete_all(result);
  set_branch(repo, &changed);
  result = query(repo, "main", "file.txt", 0, 1);
  check_oid(result, &changed);
  CHECK(g_revwalk_steps);
  list_delete_all(result);
  set_branch(repo, &head);
  check_cached(repo, "main", "", &head);
  check_cached(repo, "main", "file.txt", &base);

  /* Other pagination shapes retain their existing semantics. */
  result = query(repo, "main", "", 0, 2);
  check_oid(result, &head);
  check_oid(list_next(result), &base);
  CHECK(g_revwalk_steps);
  list_delete_all(result);
  result = query(repo, "main", "", 1, 1);
  check_oid(result, &base);
  list_delete_all(result);
  CHECK(! query(repo, hex, "", 1, 1));
  result = query(repo, hex, "", 0, 2);
  check_oid(result, &head);
  CHECK(! list_next(result));
  list_delete_all(result);
  CHECK(! query(repo, "main", "file.txt", 0, 0));

  set_branch(repo, &merge);
  saved = query(repo, "main", "", 0, 1);
  result = query(repo, "main", "", 0, 1);
  CHECK(! g_commit_lookups && ! g_revwalk_steps);
  CHECK(! compare_tag(&saved->tag, &result->tag));
  CHECK(result->tag.data.td_map.value[3].data.td_plist);
  result->tag.data.td_map.value[3].data.td_plist->tag.data.td_str.
    free.p_pchar[0] = '!';
  list_delete_all(result);
  result = query(repo, "main", "", 0, 1);
  CHECK(! compare_tag(&saved->tag, &result->tag));
  list_delete_all(result);
  *merge_result = saved;

  /* Named annotated tags share keys; full tag-object hashes retain the
     existing root-query error, even with a cached peeled commit. */
  CHECK(! git_object_lookup(&object, repo, &merge, GIT_OBJECT_COMMIT));
  CHECK(! git_signature_new(&sig, "Cache Test", "cache@example.test",
                            1700000000, 0));
  CHECK(! git_tag_create(&tag_oid, repo, "v1", object, sig, "tag", 0));
  git_object_free(object);
  git_signature_free(sig);
  check_cached(repo, "v1", "", &merge);
  git_oid_tostr(hex, sizeof(hex), &tag_oid);
  str_init_1(&revision, NULL, hex);
  str_init_1(&path, NULL, "");
  tag_init_s32(&zero, 0);
  tag_init_s32(&one, 1);
  result = NULL;
  count = g_log_result_cache_count;
  CHECK(! kc3_git_log(&repo, &revision, &path, &zero, &one, &result));
  str_init_1(&revision, NULL, "not-a-revision");
  CHECK(! kc3_git_log(&repo, &revision, &path, &zero, &one, &result));
  CHECK(g_log_result_cache_count == count);

  /* Cached values survive repository close/reopen, but shallow queries
     bypass the cache, including already cached revision/path keys. */
  git_repository_free(repo);
  CHECK(! git_repository_open_bare(&repo, repo_path));
  check_cached(repo, "main", "", &merge);
  set_branch(repo, &head);
  CHECK(snprintf(shallow_path, sizeof(shallow_path), "%s/shallow",
                  repo_path) > 0);
  CHECK((shallow = fopen(shallow_path, "w")));
  git_oid_tostr(hex, sizeof(hex), &head);
  CHECK(fprintf(shallow, "%s\n", hex) > 0);
  CHECK(! fclose(shallow));
  git_repository_free(repo);
  CHECK(! git_repository_open_bare(&repo, repo_path));
  CHECK(git_repository_is_shallow(repo));
  result = query(repo, "main", "file.txt", 0, 1);
  CHECK(g_revwalk_steps);
  list_delete_all(result);
  result = query(repo, "main", "file.txt", 0, 1);
  CHECK(g_revwalk_steps && g_log_result_cache_count == count);
  list_delete_all(result);
  git_repository_free(repo);

  /* Identical history in a different repository must get its own key. */
  CHECK(snprintf(repo_path, sizeof(repo_path), "%s/other.git", directory)
         > 0);
  CHECK(! git_repository_init(&repo, repo_path, 1));
  tree = make_tree(repo, "first\n");
  base = make_commit(repo, &tree, "initial", NULL, NULL);
  head = make_commit(repo, &tree, "same tree, different commit", &base,
                      NULL);
  set_branch(repo, &head);
  result = query(repo, "main", "", 0, 1);
  check_oid(result, &head);
  CHECK(g_commit_lookups);
  list_delete_all(result);
  git_repository_free(repo);
}

static void * cache_worker (void *arg)
{
  p_list source = arg;
  p_list result;
  git_oid oid = {0};
  uw i;
  for (i = 0; i < 256; i++) {
    oid.id[0] = i % 8;
    log_result_cache_put("test", 1, 2, &oid, "", 0, source);
    CHECK(log_result_cache_get("test", 1, 2, &oid, "", 0, &result));
    CHECK(! compare_tag(&source->tag, &result->tag));
    result->tag.data.td_map.value[1].data.td_str.free.p_pchar[0] = '!';
    list_delete_all(result);
  }
  return NULL;
}

static void check_capacity (p_list source)
{
  git_oid oid = {0};
  git_oid first = {0};
  git_oid second = {0};
  p_list held;
  p_list result;
  u32 i;
  pthread_t threads[4];
  log_result_cache_clean();
  for (i = 0; i < 4; i++)
    CHECK(! pthread_create(threads + i, NULL, cache_worker, source));
  for (i = 0; i < 4; i++)
    CHECK(! pthread_join(threads[i], NULL));
  CHECK(g_log_result_cache_count == 8);
  log_result_cache_clean();
  i = 1;
  memcpy(second.id, &i, sizeof(i));
  log_result_cache_put("test", 1, 2, &first, "", 0, source);
  log_result_cache_put("test", 1, 2, &second, "", 0, source);
  CHECK(log_result_cache_get("test", 1, 2, &second, "", 0, &held));
  /* Fill the real 1M-slot table using cheap negative results. */
  for (i = 2; i < LOG_RESULT_CACHE_MAX; i++) {
    memcpy(oid.id, &i, sizeof(i));
    log_result_cache_put("test", 1, 2, &oid, "", 0, NULL);
  }
  CHECK(g_log_result_cache_count == LOG_RESULT_CACHE_MAX);
  CHECK(log_result_cache_get("test", 1, 2, &first, "", 0, &result));
  list_delete_all(result);
  memcpy(oid.id, &i, sizeof(i));
  log_result_cache_put("test", 1, 2, &oid, "", 0, NULL);
  CHECK(! log_result_cache_get("test", 1, 2, &second, "", 0, &result));
  CHECK(log_result_cache_get("test", 1, 2, &first, "", 0, &result));
  list_delete_all(result);
  CHECK(log_result_cache_get("test", 1, 2, &oid, "", 0, &result));
  CHECK(! result);
  CHECK(! compare_tag(&held->tag, &source->tag));
  log_result_cache_clean();
  CHECK(! g_log_result_cache_count && ! g_log_result_cache_lru_first &&
         ! g_log_result_cache_lru_last);
  CHECK(! compare_tag(&held->tag, &source->tag));
  list_delete_all(held);
}

int main (int argc, char **argv)
{
  const char *directory;
  p_list source;
  CHECK(argc == 2);
  directory = argv[1];
  g_env_argv0_default = "git_log_test";
  CHECK(kc3_init(NULL, NULL, NULL));
  CHECK(git_libgit2_init() > 0);
  check_queries(directory, &source);
  check_capacity(source);
  list_delete_all(source);
  kc3_git_log_cache_clean();
  CHECK(! git_libgit2_shutdown());
  kc3_clean(NULL);
  puts("Git.log cache: queries, ownership, concurrency and 1M-entry LRU OK");
  return 0;
}
