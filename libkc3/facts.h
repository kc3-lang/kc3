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
#ifndef LIBKC3_FACTS_H
#define LIBKC3_FACTS_H

#include "types.h"

#define FACTS_EXT ".facts"

#define facts_count(f) ((f)->facts.count)

/* Stack allocation compatible functions */
void      facts_clean (s_facts *facts);
s_facts * facts_init (s_facts *facts);

/* Constructors */
s_facts * facts_new (void);
s_facts * facts_new_ref (s_facts *src);

/* Destructor */
void     facts_delete (s_facts *facts);

/* Modifiers */
s_facts_connection * facts_accept (s_facts *facts, s64 server_fd,
                                   p_tls server_tls);
s_facts_acceptor *   facts_acceptor_loop (s_facts *facts, s64 server,
                                          p_tls tls);
void                 facts_acceptor_loop_join
(s_facts_acceptor *acceptor);
s_fact *             facts_add_fact (s_facts *facts, s_fact *fact);
s_fact *             facts_add_fact_id (s_facts *facts, s_fact *fact);
s_fact *             facts_add_fact_local (s_facts *facts,
                                           s_fact *fact);
s_fact *             facts_add_tags (s_facts *facts, s_tag *subject,
                                     s_tag *predicate, s_tag *object);
s_facts *            facts_broadcast_add (s_facts *facts,
                                          const s_fact *fact);
s_facts *            facts_broadcast_remove (s_facts *facts,
                                             const s_fact *fact);
void                 facts_close (s_facts *facts);
/* Update the on-disk path after the backing file was moved. */
bool                 facts_rename (s_facts *facts, const s_str *path);
s_facts_connection * facts_connect (s_facts *facts,
                                    const s_str *host,
                                    const s_str *service,
                                    p_tls_config config);
sw                   facts_load (s_facts *facts, s_buf *buf,
                                 const s_str *path);
sw                   facts_load_file (s_facts *facts,
                                      const s_str *path);
uw *                 facts_next_id (s_facts *facts, uw *dest);
sw                   facts_open_file (s_facts *facts,
                                      const s_str *path);
/* Open a database by full pathname, reusing an already opened database. */
p_facts *             facts_open_memoized (const s_str *path,
                                           p_facts *dest);
/* Register an already opened database in the pathname memoization table. */
bool                  facts_open_memoized_register (s_facts *facts,
                                                    const s_str *path);
sw                   facts_open_file_after_dump (s_facts *facts,
                                             const s_str *path);
sw                   facts_open_file_after_dump_create
(s_facts *facts, const s_str *path);
s_tag *              facts_ref_tag (s_facts *facts, s_tag *tag);
bool *               facts_remove_fact (s_facts *facts,
                                        const s_fact *fact,
                                        bool *dest);
bool *               facts_remove_fact_id (s_facts *facts,
                                           const s_fact *fact,
                                           bool *dest);
bool *               facts_remove_fact_local (s_facts *facts,
                                              const s_fact *fact,
                                              bool *dest);
bool *               facts_remove_fact_tags (s_facts *facts,
                                             s_tag *subject,
                                             s_tag *predicate,
                                             s_tag *object,
                                             bool *dest);
s_facts *            facts_remove_all (s_facts *facts);
s_fact *             facts_replace_fact (s_facts *facts, s_fact *fact);
s_fact *             facts_replace_tags (s_facts *facts, s_tag *subject,
                                         s_tag *predicate,
                                         s_tag *object);
sw                   facts_save_binary_file (s_facts *facts,
                                             const s_str *path);
sw                   facts_save_file (s_facts *facts,
                                      const s_str *path);
s_facts *            facts_set_priority (s_facts *facts, u8 priority);
s_facts *            facts_set_secret (s_facts *facts,
                                       const s_str *secret);
s_facts *            facts_set_server_count (s_facts *facts,
                                             uw server_count);
bool                 facts_unref_tag (s_facts *facts, s_tag *tag);

/* Observers */
sw        facts_dump (s_facts *facts, s_buf *buf);
sw        facts_dump_binary (s_facts *facts, s_buf *buf);
sw        facts_dump_file (s_facts *facts, const s_str *path);
sw        facts_dump_binary_file (s_facts *facts,
                                  const s_str *path);
s_fact ** facts_find_fact (s_facts *facts, const s_fact *fact,
                           s_fact **dest);
s_fact ** facts_find_fact_by_tags (s_facts *facts,
                                   s_tag *subject,
                                   s_tag *predicate,
                                   s_tag *object,
                                   s_fact **dest);
s_facts_cursor * facts_index_sp_cursor (s_facts *facts,
                                        s_facts_cursor *cursor,
                                        s_tag *subject,
                                        s_tag *predicate);
bool             facts_index_sp_rebuild (s_facts *facts);
s_tag **  facts_find_tag (s_facts *facts, s_tag *tag,
                          s_tag **dest);
sw        facts_log_add (s_log *log, uw id, const s_fact *fact);
sw        facts_log_remove (s_log *log, uw id, const s_fact *fact);

/* Network. */
bool facts_send_to_master_add (s_facts *facts, const s_fact *fact);
bool facts_send_to_master_remove (s_facts *facts, const s_fact *fact);

#endif /* LIBKC3_FACTS_H */
