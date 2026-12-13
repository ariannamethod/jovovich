#ifndef JOVOVICH_RULE_PAIR_H
#define JOVOVICH_RULE_PAIR_H
#include "facts.h"
#include "git_context.h"
#include "report_json.h"
#include <limits.h>

/* A pair ID covers the ordered Git/AML receipts as well as the model context.
 * Equal quotes at different locations can have the same prompt. */
static inline int pair_id(const jov_rule_pair *pair, const char *context, char id[70]) {
    char *buf=NULL;
    size_t size=0;
    FILE *f=open_memstream(&buf,&size);
    if (!f) return 1;
    int bad=jov_pair_json(f,pair) || fputc('\n',f)==EOF || fputs(context,f)==EOF;
    if (fclose(f)) bad=1;
    memcpy(id,"pair-",5);
    if (!bad) bad=hash_bytes(buf,size,id+5);
    free(buf);
    return bad;
}

typedef struct {
    jov_rule_pair pair;
    char *fields[2][7];
    jov_fact *facts[2];
} decoded_pair;

static inline void pair_release(decoded_pair *d) {
    for (int i=0;i<2;i++) {
        for (int k=0;k<7;k++) free(d->fields[i][k]);
        jov_fact_free(d->facts[i]);
    }
}

/* report_json_row checked syntax and duplicate keys. Require exactly the
 * supported fields so that no extra citation disappears at serialization. */
static inline int pair_fields(const char *object, int count) {
    if (!object || *object!='{') return 0;
    int bad=0;
    for (const char *k=nj_first(object,&bad); k && !bad; ) {
        const char *v=nj_value(k,&bad);
        if (bad || !count--) return 0;
        k=nj_next(v,'}',&bad);
    }
    return !bad && count==0;
}

static inline int pair_decode(const char *src, decoded_pair *d) {
    const char *keys[]={"base_commit","head_commit","rules_path","rules_blob","rules_sha256","diff_sha256"};
    if (!pair_fields(src,6) || !nj_is(nj_get(src,"schema"),"jovovich.rule-pair/1")) return 1;
    for (int i=0;i<2;i++) {
        const char *c=nj_get(src,i ? "second" : "first"), *s=nj_get(c,"source");
        char **a=d->fields[i];
        long long first,last;
        if (!pair_fields(c,nj_get(c,"fact") ? 3 : 2) || !pair_fields(s,9) ||
            !nj_is(nj_get(s,"kind"),"git") ||
            nj_int(nj_get(s,"rule_first_line"),&first) || nj_int(nj_get(s,"rule_last_line"),&last) ||
            first<1 || last<first || last>INT_MAX || jov_fact_decode(nj_get(c,"fact"),d->facts+i)) return 1;
        for (int k=0;k<6;k++) if (!(a[k]=nj_string(nj_get(s,keys[k])))) return 1;
        a[6]=nj_string(nj_get(c,"rule_excerpt"));
        char sha[65];
        if (!a[6] || hash_bytes(a[6],strlen(a[6]),sha) || strcmp(sha,a[4])) return 1;
        d->pair.items[i]=(jov_citation){{a[0],a[1],a[2],a[3],a[4],a[5],(int)first,(int)last},a[6],d->facts[i]};
    }
    return !jov_pair_valid(&d->pair) || !nj_is(nj_get(src,"base_commit"),d->fields[0][0]) ||
           !nj_is(nj_get(src,"head_commit"),d->fields[0][1]);
}

static inline int pair_matches(const jov_review *r) {
    char id[70], sha[65];
    const char *ctx=jov_git_context(r->file,r->rule_excerpt,r->change_excerpt);
    return ctx && !strcmp(ctx,r->context) && !pair_id(r->pair,ctx,id) && !strcmp(r->id,id) &&
           !hash_bytes(r->change_excerpt,strlen(r->change_excerpt),sha) &&
           !strcmp(sha,r->pair->items[0].source.diff_sha256);
}
#endif
