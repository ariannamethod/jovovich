#ifndef JOVOVICH_BATCH_H
#define JOVOVICH_BATCH_H
#include "review.h"
#define JOV_BATCH_MAX_FILES 64
#define JOV_BATCH_MAX_BYTES (16u*1024u*1024u)
typedef struct {
    const char *file,*id;
    jov_source source;
    const char *visual; /* Digest of the exact, Git-verified comparison receipt. */
    const char *html; /* Digest of the captured head-file state, when present. */
} jov_batch_item;
/* Domain-separated digest of ordered paths, context IDs and source records. */
int jov_batch_digest_rules(const jov_batch_item *items,int count,const jov_fact *const *facts,char out[65]);
int jov_batch_digest_fact(const jov_batch_item *items, int count, const jov_fact *fact, char out[65]);
int jov_batch_digest(const jov_batch_item *items,int count,char out[65]);
#endif
