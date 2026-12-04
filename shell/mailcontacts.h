/* mailcontacts: the address book behind the To/Cc suggestions. It learns from the people you write to (weight 3) and from the senders
 * of the mail you read (weight 1, automated senders skipped); stored in ~/.config/vista-shell/mail-contacts.txt as "score<TAB>address<TAB>name". */
#ifndef MAILCONTACTS_H
#define MAILCONTACTS_H
#include <stddef.h>

void mc_add(const char *header, int weight);                 /* learn the addresses of a From/To/Cc header value (kept in memory until mc_save) */
void mc_save(void);                                          /* merge what was learnt into the file */
void mc_record(const char *recipients);                      /* the people just written to: updates the file at once */
int  mc_find(const char *prefix, char out[][260], int max);  /* "Name <addr>" strings ranked for a prefix; the best-known contacts when it is empty */
int  mc_fresh(void);                                         /* 1 when the file was updated in the last 12 hours */
#endif
